#include "pch.h"
#include "Utility/Public/StaticMeshBVH.h"

// ======= FStaticMeshBVH =======
void FStaticMeshBVH::Clear()
{
	Nodes.clear();
	TriRefs.clear();
	TriBounds.clear();
	Vtx = nullptr;
	Idx = nullptr;
	NumTris = 0;
}

FAABB FStaticMeshBVH::ComputeTriBounds(int32 TriIdx) const
{
	auto fetch = [&](int32 tri, int v)->FVector {
		if (Idx)
		{
			const int32 i = (*Idx)[tri * 3 + v];
			return (*Vtx)[i].Position;
		}
		else
		{
			return (*Vtx)[tri * 3 + v].Position;
		}
		};

	const FVector a = fetch(TriIdx, 0);
	const FVector b = fetch(TriIdx, 1);
	const FVector c = fetch(TriIdx, 2);

	FVector mn(std::min({ a.X, b.X, c.X }), std::min({ a.Y, b.Y, c.Y }), std::min({ a.Z, b.Z, c.Z }));
	FVector mx(std::max({ a.X, b.X, c.X }), std::max({ a.Y, b.Y, c.Y }), std::max({ a.Z, b.Z, c.Z }));
	return FAABB(mn, mx);
}

int32 FStaticMeshBVH::BuildRecursive(int32* TriIndexPtr, int32 Count)
{
	const int32 NodeIdx = static_cast<int32>(Nodes.size());
	Nodes.emplace_back();

	// 현재 범위 Bounds
	FVector mn(std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity());
	FVector mx(-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity());

	for (int32 i = 0; i < Count; ++i)
	{
		const FAABB& tb = TriBounds[TriIndexPtr[i]];
		mn.X = std::min(mn.X, tb.Min.X); mn.Y = std::min(mn.Y, tb.Min.Y); mn.Z = std::min(mn.Z, tb.Min.Z);
		mx.X = std::max(mx.X, tb.Max.X); mx.Y = std::max(mx.Y, tb.Max.Y); mx.Z = std::max(mx.Z, tb.Max.Z);
	}

	// leaf 조건
	constexpr int32 LeafMax = 4;
	if (Count <= LeafMax)
	{
		FNode& n = Nodes[NodeIdx];
		n.Bounds = FAABB(mn, mx);
		n.Start = static_cast<int32>(TriIndexPtr - reinterpret_cast<int32*>(TriRefs.data()));
		n.Count = Count;
		return NodeIdx;
	}

	// 가장 긴 축 + centroid median split
	const FVector ext = mx - mn;
	int axis = 0;
	if (ext.Y > ext.X) axis = 1;
	if ((axis == 0 ? ext.Z : ext.Z) > (axis == 0 ? ext.X : (axis == 1 ? ext.Y : ext.Z))) axis = 2;

	auto centroidAxis = [&](int32 tri)->float {
		const FAABB& tb = TriBounds[tri];
		const float c0 = (tb.Min.X + tb.Max.X) * 0.5f;
		const float c1 = (tb.Min.Y + tb.Max.Y) * 0.5f;
		const float c2 = (tb.Min.Z + tb.Max.Z) * 0.5f;
		return axis == 0 ? c0 : (axis == 1 ? c1 : c2);
		};

	int32 mid = 0;
	for (int32 i = 0; i < Count; ++i)
	{
		if (centroidAxis(TriIndexPtr[i]) < (axis == 0 ? (mn.X + mx.X) * 0.5f : axis == 1 ? (mn.Y + mx.Y) * 0.5f : (mn.Z + mx.Z) * 0.5f))
			std::swap(TriIndexPtr[i], TriIndexPtr[mid++]);
	}
	if (mid == 0 || mid == Count) mid = Count / 2;

	const int32 L = BuildRecursive(TriIndexPtr, mid);
	const int32 R = BuildRecursive(TriIndexPtr + mid, Count - mid);

	FNode& n = Nodes[NodeIdx];
	n.Left = L;
	n.Right = R;
	n.Bounds = FAABB(mn, mx);
	return NodeIdx;
}

void FStaticMeshBVH::Build(const TArray<FNormalVertex>& Vertices, const TArray<uint32>* Indices)
{
	Clear();
	Vtx = &Vertices;
	Idx = Indices;

	if (Idx && (Idx->size() % 3 == 0)) NumTris = static_cast<int32>(Idx->size() / 3);
	else if (!Idx && (Vertices.size() % 3 == 0)) NumTris = static_cast<int32>(Vertices.size() / 3);
	else { NumTris = 0; return; }

	TriBounds.resize(NumTris);
	for (int32 t = 0; t < NumTris; ++t) TriBounds[t] = ComputeTriBounds(t);

	TriRefs.resize(NumTris);
	for (int32 t = 0; t < NumTris; ++t) TriRefs[t] = { t };

	Nodes.reserve(NumTris * 2);
	// 파티션 인덱스 버퍼(연속 메모리 필요)
	TArray<int32> Temp; Temp.resize(NumTris);
	for (int32 t = 0; t < NumTris; ++t) Temp[t] = t;

	// TriRefs 배열을 인덱싱하는 대신 오프셋 계산을 위해 reinterpret_cast 사용(동일 메모리 레이아웃 전제)
	BuildRecursive(Temp.data(), NumTris);

	// leaf 구간의 Start는 TriRefs 기준 오프셋이므로 맞춰줌
	int32 offset = 0;
	for (auto& n : Nodes)
	{
		if (n.IsLeaf())
		{
			n.Start = offset;
			offset += n.Count;
		}
	}

	// Temp의 순서에 맞춰 TriRefs 재배열
	TArray<FTriRef> NewRefs; NewRefs.resize(NumTris);
	int32 idx = 0;
	for (int32 i = 0; i < NumTris; ++i) NewRefs[idx++] = { Temp[i] };
	TriRefs.swap(NewRefs);
}

bool FStaticMeshBVH::RayIntersectsAABB(const FRayCached& Ray, const FAABB& Box, float& OutTMin, float& OutTMax)
{
	float tmin = 0.f, tmax = std::numeric_limits<float>::max();
	const float bmin[3] = { Box.Min.X, Box.Min.Y, Box.Min.Z };
	const float bmax[3] = { Box.Max.X, Box.Max.Y, Box.Max.Z };
	for (int i = 0; i < 3; ++i)
	{
		float t0 = (bmin[i] - Ray.Origin[i]) * Ray.InvDir[i];
		float t1 = (bmax[i] - Ray.Origin[i]) * Ray.InvDir[i];
		if (t0 > t1) std::swap(t0, t1);
		tmin = std::max(tmin, t0);
		tmax = std::min(tmax, t1);
		if (tmax < tmin) return false;
	}
	OutTMin = tmin; OutTMax = tmax; return true;
}

void FStaticMeshBVH::TraverseFrontToBack(const FRay& ModelRay, float CutoffT,
	const std::function<void(int32)>& VisitTriangle) const
{
	if (Nodes.empty()) return;

	const FRayCached RC = CacheRay(ModelRay);

	struct FEntry { int32 Index; float TMin; };
	FEntry stack[256];
	int sp = 0;

	float rootTMin = 0, rootTMax = 0;
	if (!RayIntersectsAABB(RC, Nodes[0].Bounds, rootTMin, rootTMax)) return;
	stack[sp++] = { 0, rootTMin };

	const float cutoff = CutoffT > 0.f ? CutoffT : std::numeric_limits<float>::infinity();

	while (sp > 0)
	{
		const FEntry e = stack[--sp];
		if (e.TMin > cutoff) continue;

		const FNode& n = Nodes[e.Index];
		if (n.IsLeaf())
		{
			for (int32 i = 0; i < n.Count; ++i)
			{
				const int32 tri = TriRefs[n.Start + i].Index;
				VisitTriangle(tri);
			}
		}
		else
		{
			float lT0 = 0, lT1 = 0, rT0 = 0, rT1 = 0;
			const bool hitL = (n.Left >= 0) && RayIntersectsAABB(RC, Nodes[n.Left].Bounds, lT0, lT1) && lT0 <= cutoff;
			const bool hitR = (n.Right >= 0) && RayIntersectsAABB(RC, Nodes[n.Right].Bounds, rT0, rT1) && rT0 <= cutoff;

			if (hitL && hitR)
			{
				if (lT0 < rT0) { stack[sp++] = { n.Right, rT0 }; stack[sp++] = { n.Left, lT0 }; }
				else { stack[sp++] = { n.Left, lT0 };  stack[sp++] = { n.Right, rT0 }; }
			}
			else if (hitL) stack[sp++] = { n.Left, lT0 };
			else if (hitR) stack[sp++] = { n.Right, rT0 };
		}
	}
}

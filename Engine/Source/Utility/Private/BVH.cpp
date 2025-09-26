#include "pch.h"
#include "Utility/Public/BVH.h"

void FBVH::Clear()
{
	Nodes.clear();
	Primitives.clear();
	Indices.clear();
	PrimBounds.clear();
}

void FBVH::Build(const TArray<UPrimitiveComponent*>& InPrimitives)
{
	Clear();
	if (InPrimitives.empty())
	{
		return;
	}

	// 입력 복사
	Primitives.assign(InPrimitives.begin(), InPrimitives.end());
	Indices.resize(Primitives.size());
	PrimBounds.resize(Primitives.size());

	for (size_t I = 0; I < Primitives.size(); ++I)
	{
		Indices[I] = static_cast<int64>(I);
		FVector MinW{}, MaxW{};
		Primitives[I]->GetWorldAABB(MinW, MaxW);
		PrimBounds[I] = FAABB(MinW, MaxW);
	}

	Nodes.reserve(Primitives.size() * 2);
	BuildRecursive(Indices.data(), static_cast<int64>(Primitives.size()));
}

int64 FBVH::BuildRecursive(int64* IndexPtr, int64 Count)
{
	// 미리 노드 슬롯 확보
	const int64 NodeIndex = static_cast<int64>(Nodes.size());
	Nodes.emplace_back();

	// 바운딩 박스 결합
	FVector BMin(std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity());
	FVector BMax(-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity());

	for (int64 I = 0; I < Count; ++I)
	{
		const FAABB& Aabb = PrimBounds[IndexPtr[I]];
		BMin.X = std::min(BMin.X, Aabb.Min.X); BMin.Y = std::min(BMin.Y, Aabb.Min.Y); BMin.Z = std::min(BMin.Z, Aabb.Min.Z);
		BMax.X = std::max(BMax.X, Aabb.Max.X); BMax.Y = std::max(BMax.Y, Aabb.Max.Y); BMax.Z = std::max(BMax.Z, Aabb.Max.Z);
	}

	// 리프 조건 (소수 item)
	if (Count <= 4)
	{
		Nodes[NodeIndex].Bounds = FAABB(BMin, BMax);

		// 현재 작업 슬라이스의 시작 오프셋(원본 Indices 기준)
		Nodes[NodeIndex].Start = static_cast<int64>(IndexPtr - Indices.data());
		Nodes[NodeIndex].Count = Count;
		Nodes[NodeIndex].Left = -1;
		Nodes[NodeIndex].Right = -1;
		return NodeIndex;
	}

	// 가장 넓은 축 선택
	FVector Extent = BMax - BMin;
	int64 Axis = 0;
	if (Extent.Y > Extent.X) Axis = 1;
	if (Extent.Z > ((Axis == 0) ? Extent.X : Extent.Y)) Axis = 2;

	// 선택 축의 중심 기준 median split
	const float Mid = ((Axis == 0 ? (BMin.X + BMax.X)
		: (Axis == 1 ? (BMin.Y + BMax.Y)
			: (BMin.Z + BMax.Z)))) * 0.5f;

	auto GetCenter = [&](int64 Idx)->float {
		const FAABB& Aabb = PrimBounds[Idx];
		if (Axis == 0) return (Aabb.Min.X + Aabb.Max.X) * 0.5f;
		if (Axis == 1) return (Aabb.Min.Y + Aabb.Max.Y) * 0.5f;
		return (Aabb.Min.Z + Aabb.Max.Z) * 0.5f;
		};

	int64 LeftCount = 0;
	for (int64 I = 0; I < Count; ++I)
	{
		if (GetCenter(IndexPtr[I]) < Mid)
		{
			std::swap(IndexPtr[I], IndexPtr[LeftCount]);
			++LeftCount;
		}
	}

	// 분할이 편향되면 균등 분할
	if (LeftCount == 0 || LeftCount == Count) LeftCount = Count / 2;

	const int64 LeftChild = BuildRecursive(IndexPtr, LeftCount);
	const int64 RightChild = BuildRecursive(IndexPtr + LeftCount, Count - LeftCount);

	Nodes[NodeIndex].Bounds = FAABB(BMin, BMax);
	Nodes[NodeIndex].Left = LeftChild;
	Nodes[NodeIndex].Right = RightChild;
	Nodes[NodeIndex].Start = 0;
	Nodes[NodeIndex].Count = 0;

	return NodeIndex;
}

bool FBVH::RayIntersectsAABB(const FRay& Ray, const FAABB& Box) const
{
	// Slab method
	float TMin = 0.f, TMax = std::numeric_limits<float>::max();

	const float Origin[3] = { Ray.Origin.X, Ray.Origin.Y, Ray.Origin.Z };
	const float Dir[3] = { Ray.Direction.X, Ray.Direction.Y, Ray.Direction.Z };
	const float BMin[3] = { Box.Min.X, Box.Min.Y, Box.Min.Z };
	const float BMax[3] = { Box.Max.X, Box.Max.Y, Box.Max.Z };

	for (int64 I = 0; I < 3; ++I)
	{
		const float D = Dir[I];
		const float InvD = (fabsf(D) > 1e-8f) ? 1.0f / D : std::numeric_limits<float>::infinity();
		float T0 = (BMin[I] - Origin[I]) * InvD;
		float T1 = (BMax[I] - Origin[I]) * InvD;
		if (T0 > T1) std::swap(T0, T1);
		TMin = std::max(TMin, T0);
		TMax = std::min(TMax, T1);
		if (TMax < TMin) return false;
	}
	return true;
}

void FBVH::QueryRay(const FRay& Ray, TArray<UPrimitiveComponent*>& OutCandidates) const
{
	OutCandidates.clear();
	if (Nodes.empty()) return;

	// 스택 기반 트래버설
	int64 Stack[128];
	int64 Sp = 0;
	Stack[Sp++] = 0; // root

	while (Sp > 0)
	{
		const int64 NodeIdx = Stack[--Sp];
		const FNode& NodeRef = Nodes[NodeIdx];
		if (!RayIntersectsAABB(Ray, NodeRef.Bounds)) continue;

		if (NodeRef.IsLeaf())
		{
			const int64 Start = NodeRef.Start;
			const int64 Count = NodeRef.Count;

			// 안전 가드 (디버그 빌드)
			assert((Start >= 0) &&
				   (Start + Count <= static_cast<int64>(Indices.size())));

			for (int64 I = 0; I < Count; ++I)
			{
				const int64 PrimIdx = Indices[Start + I];
				OutCandidates.push_back(Primitives[PrimIdx]);
			}
		}
		else
		{
			if (NodeRef.Left >= 0) Stack[Sp++] = NodeRef.Left;
			if (NodeRef.Right >= 0) Stack[Sp++] = NodeRef.Right;
		}
	}
}

void FBVH::Refit()
{
	if (Primitives.empty() || Nodes.empty())
	{
		return;
	}

	for (size_t I = 0; I < Primitives.size(); ++I)
	{
		FVector MinW{}, MaxW{};
		Primitives[I]->GetWorldAABB(MinW, MaxW);
		PrimBounds[I] = FAABB(MinW, MaxW);
	}

	RefitNode(0);
}

void FBVH::RefitNode(int64 NodeIndex)
{
	FNode& Node = Nodes[NodeIndex];
	if (Node.IsLeaf())
	{
		FVector BMin(std::numeric_limits<float>::infinity(),
			std::numeric_limits<float>::infinity(),
			std::numeric_limits<float>::infinity());
		FVector BMax(-std::numeric_limits<float>::infinity(),
			-std::numeric_limits<float>::infinity(),
			-std::numeric_limits<float>::infinity());
		for (int64 I = 0; I < Node.Count; ++I)
		{
			const int64 P = Indices[Node.Start + I];
			const FAABB& A = PrimBounds[P];
			BMin.X = std::min(BMin.X, A.Min.X); BMin.Y = std::min(BMin.Y, A.Min.Y); BMin.Z = std::min(BMin.Z, A.Min.Z);
			BMax.X = std::max(BMax.X, A.Max.X); BMax.Y = std::max(BMax.Y, A.Max.Y); BMax.Z = std::max(BMax.Z, A.Max.Z);
		}
		Node.Bounds = FAABB(BMin, BMax);
		return;
	}

	if (Node.Left >= 0)
	{
		RefitNode(Node.Left);
	}
	if (Node.Right >= 0)
	{
		RefitNode(Node.Right);
	}

	const FAABB& L = Nodes[Node.Left].Bounds;
	const FAABB& R = Nodes[Node.Right].Bounds;
	FVector BMin(std::min(L.Min.X, R.Min.X),
		std::min(L.Min.Y, R.Min.Y),
		std::min(L.Min.Z, R.Min.Z));
	FVector BMax(std::max(L.Max.X, R.Max.X),
		std::max(L.Max.Y, R.Max.Y),
		std::max(L.Max.Z, R.Max.Z));
	Node.Bounds = FAABB(BMin, BMax);
}

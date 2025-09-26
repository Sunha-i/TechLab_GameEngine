#include "pch.h"
#include "Utility/Public/BVH.h"
#include <limits>
#include <algorithm>

// FBVH: 매우 단순한 median split 기반 BVH
// - Build: 입력 프리미티브로 트리를 구성
// - Refit: 트리 토폴로지는 유지한 채 AABB만 갱신 (전체/Dirty 전파 지원)
// - QueryRay: Ray-AABB 테스트로 후보 프리미티브만 수집

void FBVH::Clear()
{
	// 내부 모든 캐시/배열 초기화
	Nodes.clear();
	Primitives.clear();
	Indices.clear();
	PrimBounds.clear();
	Parent.clear();
	PrimToLeaf.clear();
	PrimIndexMap.clear();
}

void FBVH::Build(const TArray<UPrimitiveComponent*>& InPrimitives)
{
	// 초기화 + 입력 보관
	Clear();
	if (InPrimitives.empty()) return;

	Primitives.assign(InPrimitives.begin(), InPrimitives.end());
	const size_t NumPrimitives = Primitives.size();

	// 인덱스/바운드/리프 매핑 준비
	Indices.resize(NumPrimitives);
	PrimBounds.resize(NumPrimitives);
	PrimToLeaf.assign(NumPrimitives, -1);

	// 포인터 → 인덱스 매핑 생성 + 초기 PrimBounds 설정
	PrimIndexMap.reserve(NumPrimitives);
	for (size_t I = 0; I < NumPrimitives; ++I)
	{
		Indices[I] = static_cast<int64>(I);
		PrimIndexMap[Primitives[I]] = static_cast<int64>(I);

		FVector MinW{}, MaxW{};
		Primitives[I]->GetWorldAABB(MinW, MaxW);
		PrimBounds[I] = FAABB(MinW, MaxW);
	}

	// 노드/부모 캐시 예약 후 재귀 빌드 시작
	Nodes.reserve(NumPrimitives * 2);
	Parent.reserve(NumPrimitives * 2);

	BuildRecursive(Indices.data(), static_cast<int64>(NumPrimitives));
}

int64 FBVH::BuildRecursive(int64* IndexPtr, int64 Count)
{
	// 새 노드 생성 (부모는 이후에 채움)
	const int64 NodeIndex = static_cast<int64>(Nodes.size());
	Nodes.emplace_back();
	Parent.push_back(-1);

	// 현재 서브셋의 AABB 결합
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

	// 리프 조건: 소수의 프리미티브 보유
	if (Count <= 4)
	{
		FNode& NodeRef = Nodes[NodeIndex];
		NodeRef.Bounds = FAABB(BMin, BMax);
		NodeRef.Start = static_cast<int64>(IndexPtr - Indices.data()); // 현재 슬라이스 시작 오프셋
		NodeRef.Count = Count;
		NodeRef.Left = -1;
		NodeRef.Right = -1;

		// 프리미티브 → 리프 매핑 기록
		for (int64 I = 0; I < Count; ++I)
		{
			const int64 PrimIdx = Indices[NodeRef.Start + I];
			PrimToLeaf[PrimIdx] = NodeIndex;
		}
		return NodeIndex;
	}

	// 내부 노드: 가장 긴 축 기준으로 분할
	const FVector Extent = BMax - BMin;
	int64 Axis = 0;
	if (Extent.Y > Extent.X) Axis = 1;
	if (Extent.Z > ((Axis == 0) ? Extent.X : Extent.Y)) Axis = 2;

	const float Mid = ((Axis == 0 ? (BMin.X + BMax.X)
		: (Axis == 1 ? (BMin.Y + BMax.Y) : (BMin.Z + BMax.Z)))) * 0.5f;

	auto GetCenter = [&](int64 Idx)->float {
		const FAABB& A = PrimBounds[Idx];
		return Axis == 0 ? (A.Min.X + A.Max.X) * 0.5f
			: Axis == 1 ? (A.Min.Y + A.Max.Y) * 0.5f
			: (A.Min.Z + A.Max.Z) * 0.5f;
		};

	// 파티션(편향 방지 보정 포함)
	int64 LeftCount = 0;
	for (int64 I = 0; I < Count; ++I)
		if (GetCenter(IndexPtr[I]) < Mid)
			std::swap(IndexPtr[I], IndexPtr[LeftCount++]);
	if (LeftCount == 0 || LeftCount == Count) LeftCount = Count / 2;

	// 자식 재귀 빌드
	const int64 LeftChild = BuildRecursive(IndexPtr, LeftCount);
	const int64 RightChild = BuildRecursive(IndexPtr + LeftCount, Count - LeftCount);

	// 부모-자식 연결 및 내부 노드 데이터 설정
	Parent[LeftChild] = NodeIndex;
	Parent[RightChild] = NodeIndex;

	FNode& NodeRef = Nodes[NodeIndex];
	NodeRef.Left = LeftChild;
	NodeRef.Right = RightChild;
	NodeRef.Start = 0;
	NodeRef.Count = 0;
	NodeRef.Bounds = FAABB(BMin, BMax);
	return NodeIndex;
}

bool FBVH::RayIntersectsAABB(const FRayCached& Cached, const FAABB& Box) const
{
	float TMin = 0.f, TMax = std::numeric_limits<float>::max();
	const float BMin[3] = { Box.Min.X, Box.Min.Y, Box.Min.Z };
	const float BMax[3] = { Box.Max.X, Box.Max.Y, Box.Max.Z };

	for (int I = 0; I < 3; ++I)
	{
		const float InvD = Cached.InvDir[I];
		float T0 = (BMin[I] - Cached.Origin[I]) * InvD;
		float T1 = (BMax[I] - Cached.Origin[I]) * InvD;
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

	FRayCached Cached{
		{ Ray.Origin.X, Ray.Origin.Y, Ray.Origin.Z },
		{ 0, 0, 0 }
	};
	Cached.InvDir[0] = (fabsf(Ray.Direction.X) > 1e-8f) ? 1.0f / Ray.Direction.X : std::numeric_limits<float>::infinity();
	Cached.InvDir[1] = (fabsf(Ray.Direction.Y) > 1e-8f) ? 1.0f / Ray.Direction.Y : std::numeric_limits<float>::infinity();
	Cached.InvDir[2] = (fabsf(Ray.Direction.Z) > 1e-8f) ? 1.0f / Ray.Direction.Z : std::numeric_limits<float>::infinity();

	int64 Stack[128];
	int64 StackPtr = 0;
	Stack[StackPtr++] = 0;

	while (StackPtr > 0)
	{
		const int64 NodeIdx = Stack[--StackPtr];
		const FNode& NodeRef = Nodes[NodeIdx];
		if (!RayIntersectsAABB(Cached, NodeRef.Bounds)) continue;

		if (NodeRef.IsLeaf())
		{
			for (int64 I = 0; I < NodeRef.Count; ++I)
			{
				const int64 PrimIdx = Indices[NodeRef.Start + I];
				OutCandidates.push_back(Primitives[PrimIdx]);
			}
		}
		else
		{
			if (NodeRef.Left >= 0) Stack[StackPtr++] = NodeRef.Left;
			if (NodeRef.Right >= 0) Stack[StackPtr++] = NodeRef.Right;
		}
	}
}

void FBVH::Refit()
{
	// 모든 프리미티브의 월드 AABB를 갱신하고 루트부터 보텀업으로 결합
	if (Primitives.empty() || Nodes.empty()) return;

	for (size_t I = 0; I < Primitives.size(); ++I)
	{
		FVector MinW{}, MaxW{};
		Primitives[I]->GetWorldAABB(MinW, MaxW);
		PrimBounds[I] = FAABB(MinW, MaxW);
	}
	RefitNode(0);
}

void FBVH::RefitDirtyByPrims(const TArray<UPrimitiveComponent*>& DirtyPrims)
{
	// 포인터 집합을 인덱스 집합으로 변환하여 부분 리핏
	if (DirtyPrims.empty() || Primitives.empty() || Nodes.empty()) return;

	TArray<int64> DirtyIndices;
	DirtyIndices.reserve(DirtyPrims.size());
	for (auto* Prim : DirtyPrims)
	{
		auto It = PrimIndexMap.find(Prim);
		if (It != PrimIndexMap.end())
			DirtyIndices.push_back(It->second);
	}
	if (!DirtyIndices.empty())
		RefitDirty(DirtyIndices);
}

void FBVH::RefitDirty(const TArray<int64>& DirtyPrimIndices)
{
	// Dirty 프리미티브만 바운드 갱신 후, 해당 리프와 조상만 재계산
	if (DirtyPrimIndices.empty() || Primitives.empty() || Nodes.empty()) return;

	// 1) Dirty 프리미티브의 PrimBounds 갱신
	for (int64 PrimIdx : DirtyPrimIndices)
	{
		if (PrimIdx < 0 || PrimIdx >= static_cast<int64>(Primitives.size())) continue;
		FVector MinW{}, MaxW{};
		Primitives[PrimIdx]->GetWorldAABB(MinW, MaxW);
		PrimBounds[PrimIdx] = FAABB(MinW, MaxW);
	}

	// 2) 해당 리프 노드 집합 계산(중복 제거)
	TArray<int64> DirtyLeaves;
	DirtyLeaves.reserve(DirtyPrimIndices.size());
	for (int64 PrimIdx : DirtyPrimIndices)
	{
		if (PrimIdx < 0 || PrimIdx >= static_cast<int64>(PrimToLeaf.size())) continue;
		const int64 LeafIdx = PrimToLeaf[PrimIdx];
		if (LeafIdx >= 0) DirtyLeaves.push_back(LeafIdx);
	}
	std::sort(DirtyLeaves.begin(), DirtyLeaves.end());
	DirtyLeaves.erase(std::unique(DirtyLeaves.begin(), DirtyLeaves.end()), DirtyLeaves.end());

	// 3) 리프 바운드 재계산
	for (int64 LeafIdx : DirtyLeaves)
	{
		RefitLeafBounds(LeafIdx);
	}

	// 4) 리프들의 모든 조상 바운드 전파(중복 제거)
	TArray<int64> DirtyNodes;
	for (int64 LeafIdx : DirtyLeaves)
	{
		int64 N = Parent[LeafIdx];
		while (N >= 0)
		{
			DirtyNodes.push_back(N);
			N = Parent[N];
		}
	}
	std::sort(DirtyNodes.begin(), DirtyNodes.end());
	DirtyNodes.erase(std::unique(DirtyNodes.begin(), DirtyNodes.end()), DirtyNodes.end());

	for (int64 NodeIdx : DirtyNodes)
		RefitInternalBounds(NodeIdx);
}

void FBVH::RefitLeafBounds(int64 LeafNodeIndex)
{
	// 단일 리프 노드의 Bounds를 그 리프가 보유한 프리미티브로부터 재계산
	if (LeafNodeIndex < 0 || LeafNodeIndex >= static_cast<int64>(Nodes.size())) return;
	FNode& NodeRef = Nodes[LeafNodeIndex];
	if (!NodeRef.IsLeaf()) return;

	FVector BMin(std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity());
	FVector BMax(-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity());
	for (int64 I = 0; I < NodeRef.Count; ++I)
	{
		const int64 PrimIdx = Indices[NodeRef.Start + I];
		const FAABB& A = PrimBounds[PrimIdx];
		BMin.X = std::min(BMin.X, A.Min.X); BMin.Y = std::min(BMin.Y, A.Min.Y); BMin.Z = std::min(BMin.Z, A.Min.Z);
		BMax.X = std::max(BMax.X, A.Max.X); BMax.Y = std::max(BMax.Y, A.Max.Y); BMax.Z = std::max(BMax.Z, A.Max.Z);
	}
	NodeRef.Bounds = FAABB(BMin, BMax);
}

void FBVH::RefitInternalBounds(int64 NodeIndex)
{
	// 내부 노드의 Bounds를 두 자식의 합집합으로 갱신
	if (NodeIndex < 0 || NodeIndex >= static_cast<int64>(Nodes.size())) return;
	FNode& NodeRef = Nodes[NodeIndex];
	if (NodeRef.IsLeaf()) return;

	const FAABB& L = Nodes[NodeRef.Left].Bounds;
	const FAABB& R = Nodes[NodeRef.Right].Bounds;

	FVector BMin(std::min(L.Min.X, R.Min.X),
		std::min(L.Min.Y, R.Min.Y),
		std::min(L.Min.Z, R.Min.Z));
	FVector BMax(std::max(L.Max.X, R.Max.X),
		std::max(L.Max.Y, R.Max.Y),
		std::max(L.Max.Z, R.Max.Z));
	NodeRef.Bounds = FAABB(BMin, BMax);
}

void FBVH::RefitNode(int64 NodeIndex)
{
	// 전체 보텀업 리핏(재귀)
	FNode& NodeRef = Nodes[NodeIndex];
	if (NodeRef.IsLeaf())
	{
		RefitLeafBounds(NodeIndex);
		return;
	}
	if (NodeRef.Left >= 0) RefitNode(NodeRef.Left);
	if (NodeRef.Right >= 0) RefitNode(NodeRef.Right);
	RefitInternalBounds(NodeIndex);
}

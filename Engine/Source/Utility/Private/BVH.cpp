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

// - InOutBestDist: 초기에는 +inf, 정밀 히트가 갱신하면 더 작은 값으로 업데이트됨
// - PreciseTest: (Primitive, inOutHitDist) -> true/false, true이면 inOutHitDist에 거리 기록
// - 반환: 히트 유무
bool FBVH::TraverseFrontToBackFirstHit(const FRay& Ray, float& InOutBestDist, UPrimitiveComponent*& OutHit, const std::function<bool(UPrimitiveComponent*, float&)>& PreciseTest) const
{
	OutHit = nullptr;
	if (Nodes.empty()) return false;

	FRayCached Cached{
		{ Ray.Origin.X, Ray.Origin.Y, Ray.Origin.Z },
		{ 0, 0, 0 }
	};
	Cached.InvDir[0] = (fabsf(Ray.Direction.X) > 1e-8f) ? 1.0f / Ray.Direction.X : std::numeric_limits<float>::infinity();
	Cached.InvDir[1] = (fabsf(Ray.Direction.Y) > 1e-8f) ? 1.0f / Ray.Direction.Y : std::numeric_limits<float>::infinity();
	Cached.InvDir[2] = (fabsf(Ray.Direction.Z) > 1e-8f) ? 1.0f / Ray.Direction.Z : std::numeric_limits<float>::infinity();

	// 노드 스택: (Index, tmin)
	struct FEntry { int64 Index; float TMin; };
	TArray<FEntry> Stack;
	Stack.reserve(128);

	float RootTMin, RootTMax;
	if (!RayIntersectsAABB(Cached, Nodes[0].Bounds, RootTMin, RootTMax))
	{
		return false;
	}

	Stack.push_back({ 0, RootTMin });

	while (!Stack.empty())
	{
		// LIFO: tmin이 작은 쪽을 뒤에 push해 다음에 먼저 팝되도록 함
		FEntry Entry = Stack.back();
		Stack.pop_back();

		// 현재 bestDist보다 뒤에서 시작하면 가지치기
		if (Entry.TMin > InOutBestDist) continue;

		const FNode& N = Nodes[Entry.Index];
		if (N.IsLeaf())
		{
			// 리프 내 프리미티브 검사
			for (int64 i = 0; i < N.Count; ++i)
			{
				const int64 PrimIdx = Indices[N.Start + i];

				// 프림 AABB의 tmin으로 한 번 더 거르기
				float PrimTMin, PrimTMax;
				if (!RayIntersectsAABB(Cached, PrimBounds[PrimIdx], PrimTMin, PrimTMax))
					continue;
				if (PrimTMin > InOutBestDist) // 이미 더 멀면 스킵
					continue;

				UPrimitiveComponent* Prim = Primitives[PrimIdx];

				float HitDist = InOutBestDist; // 현재 best로 초기화
				if (PreciseTest(Prim, HitDist))
				{
					if (HitDist < InOutBestDist)
					{
						InOutBestDist = HitDist;
						OutHit = Prim;
					}
				}
			}
		}
		else
		{
			// 두 자식의 tmin 계산
			float LTMin = 0.f, LTMax = 0.f;
			float RTMin = 0.f, RTMax = 0.f;
			const bool bHitL = (N.Left >= 0) && RayIntersectsAABB(Cached, Nodes[N.Left].Bounds, LTMin, LTMax);
			const bool bHitR = (N.Right >= 0) && RayIntersectsAABB(Cached, Nodes[N.Right].Bounds, RTMin, RTMax);

			if (bHitL && LTMin <= InOutBestDist)
			{
				if (bHitR && RTMin <= InOutBestDist)
				{
					// 먼 쪽을 먼저 push → 가까운 쪽이 다음 루프에서 먼저 팝됨
					if (LTMin < RTMin)
					{
						Stack.push_back({ N.Right, RTMin });
						Stack.push_back({ N.Left,  LTMin });
					}
					else
					{
						Stack.push_back({ N.Left,  LTMin });
						Stack.push_back({ N.Right, RTMin });
					}
				}
				else
				{
					Stack.push_back({ N.Left, LTMin });
				}
			}
			else if (bHitR && RTMin <= InOutBestDist)
			{
				Stack.push_back({ N.Right, RTMin });
			}
		}
	}

	return OutHit != nullptr;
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

static inline void ExpandMinMax(FVector& MIn, FVector& Mx, const FAABB& A)
{
	MIn.X = std::min(MIn.X, A.Min.X); MIn.Y = std::min(MIn.Y, A.Min.Y); MIn.Z = std::min(MIn.Z, A.Min.Z);
	Mx.X = std::max(Mx.X, A.Max.X); Mx.Y = std::max(Mx.Y, A.Max.Y); Mx.Z = std::max(Mx.Z, A.Max.Z);
}

float FBVH::SurfaceArea(const FAABB& B)
{
	const FVector E = B.Max - B.Min;
	const float Ex = std::max(0.f, E.X);
	const float Ey = std::max(0.f, E.Y);
	const float Ez = std::max(0.f, E.Z);
	return 2.0f * (Ex * Ey + Ey * Ez + Ez * Ex);
}

int64 FBVH::BuildRecursive(int64* IndexPtr, int64 Count)
{
	// 새 노드 생성
	const int64 NodeIndex = static_cast<int64>(Nodes.size());
	Nodes.emplace_back();
	Parent.push_back(-1);

	// 현재 서브셋의 Bounds 계산
	FVector BMin(std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity());
	FVector BMax(-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity());
	for (int64 I = 0; I < Count; ++I)
	{
		const FAABB& Aabb = PrimBounds[IndexPtr[I]];
		ExpandMinMax(BMin, BMax, Aabb);
	}

	// 리프 조건
	constexpr int32 LeafMax = 4; // 필요시 튜닝(2~8)
	if (Count <= LeafMax)
	{
		FNode& NodeRef = Nodes[NodeIndex];
		NodeRef.Bounds = FAABB(BMin, BMax);
		NodeRef.Start = static_cast<int64>(IndexPtr - Indices.data());
		NodeRef.Count = Count;
		NodeRef.Left = -1;
		NodeRef.Right = -1;

		for (int64 I = 0; I < Count; ++I)
		{
			const int64 P = Indices[NodeRef.Start + I];
			PrimToLeaf[P] = NodeIndex;
		}
		return NodeIndex;
	}

	// 1) centroid AABB 계산
	FVector CMin(std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::infinity());
	FVector CMax(-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity());
	for (int64 I = 0; I < Count; ++I)
	{
		const FAABB& A = PrimBounds[IndexPtr[I]];
		const FVector C{ (A.Min.X + A.Max.X) * 0.5f,
						 (A.Min.Y + A.Max.Y) * 0.5f,
						 (A.Min.Z + A.Max.Z) * 0.5f };
		CMin.X = std::min(CMin.X, C.X); CMin.Y = std::min(CMin.Y, C.Y); CMin.Z = std::min(CMin.Z, C.Z);
		CMax.X = std::max(CMax.X, C.X); CMax.Y = std::max(CMax.Y, C.Y); CMax.Z = std::max(CMax.Z, C.Z);
	}

	const FVector CExt = CMax - CMin;
	const bool bDegenerate =
		(CExt.X <= 1e-6f) && (CExt.Y <= 1e-6f) && (CExt.Z <= 1e-6f);

	// 2) Binned SAH
	constexpr int32 BinCount = 32; // 필요시 12~32로 튜닝
	int64 BestAxis = -1;
	int32 BestSplitBin = -1;
	float BestCost = std::numeric_limits<float>::infinity();

	// 부모 표면적(정규화에 쓰일 수 있으나 비교엔 필요 없음)
	FAABB ParentBox(BMin, BMax);
	const float ParentSA = std::max(1e-12f, SurfaceArea(ParentBox));

	auto TryAxis = [&](int Axis)
		{
			// 축의 extent가 0이면 무의미
			const float Ext =
				(Axis == 0 ? CExt.X : (Axis == 1 ? CExt.Y : CExt.Z));
			if (Ext <= 1e-6f) return;

			// bin 누적
			int32 Counts[BinCount] = { 0 };
			FVector BinMin[BinCount];
			FVector BinMax[BinCount];
			for (int32 b = 0; b < BinCount; ++b)
			{
				BinMin[b] = FVector(std::numeric_limits<float>::infinity(),
					std::numeric_limits<float>::infinity(),
					std::numeric_limits<float>::infinity());
				BinMax[b] = FVector(-std::numeric_limits<float>::infinity(),
					-std::numeric_limits<float>::infinity(),
					-std::numeric_limits<float>::infinity());
			}

			const float InvExt = 1.0f / Ext;
			for (int64 I = 0; I < Count; ++I)
			{
				const int64 PrimIdx = IndexPtr[I];
				const FAABB& A = PrimBounds[PrimIdx];
				const FVector C{ (A.Min.X + A.Max.X) * 0.5f,
								 (A.Min.Y + A.Max.Y) * 0.5f,
								 (A.Min.Z + A.Max.Z) * 0.5f };
				const float CAxis = (Axis == 0 ? C.X : (Axis == 1 ? C.Y : C.Z));
				int32 BinId = static_cast<int32>(((CAxis - (Axis == 0 ? CMin.X : (Axis == 1 ? CMin.Y : CMin.Z))) * InvExt) * BinCount);
				if (BinId < 0) BinId = 0;
				if (BinId >= BinCount) BinId = BinCount - 1;

				++Counts[BinId];
				const FAABB& PB = PrimBounds[PrimIdx];
				BinMin[BinId].X = std::min(BinMin[BinId].X, PB.Min.X);
				BinMin[BinId].Y = std::min(BinMin[BinId].Y, PB.Min.Y);
				BinMin[BinId].Z = std::min(BinMin[BinId].Z, PB.Min.Z);
				BinMax[BinId].X = std::max(BinMax[BinId].X, PB.Max.X);
				BinMax[BinId].Y = std::max(BinMax[BinId].Y, PB.Max.Y);
				BinMax[BinId].Z = std::max(BinMax[BinId].Z, PB.Max.Z);
			}

			// prefix/suffix로 각 split 비용 계산
			int32 LeftCount[BinCount] = { 0 };
			FAABB LeftBox[BinCount] = {
				FAABB(FVector(std::numeric_limits<float>::infinity(),
							  std::numeric_limits<float>::infinity(),
							  std::numeric_limits<float>::infinity()),
					  FVector(-std::numeric_limits<float>::infinity(),
							  -std::numeric_limits<float>::infinity(),
							  -std::numeric_limits<float>::infinity()))
			};
			for (int32 b = 0; b < BinCount; ++b)
			{
				if (b == 0)
				{
					LeftCount[b] = Counts[b];
					LeftBox[b] = FAABB(BinMin[b], BinMax[b]);
				}
				else
				{
					LeftCount[b] = LeftCount[b - 1] + Counts[b];
					FVector LMn = LeftBox[b - 1].Min;
					FVector LMx = LeftBox[b - 1].Max;
					FAABB Add(BinMin[b], BinMax[b]);
					ExpandMinMax(LMn, LMx, Add);
					LeftBox[b] = FAABB(LMn, LMx);
				}
			}

			int32 RightCount[BinCount] = { 0 };
			FAABB RightBox[BinCount] = {
				FAABB(FVector(std::numeric_limits<float>::infinity(),
							  std::numeric_limits<float>::infinity(),
							  std::numeric_limits<float>::infinity()),
					  FVector(-std::numeric_limits<float>::infinity(),
							  -std::numeric_limits<float>::infinity(),
							  -std::numeric_limits<float>::infinity()))
			};
			for (int32 b = BinCount - 1; b >= 0; --b)
			{
				if (b == BinCount - 1)
				{
					RightCount[b] = Counts[b];
					RightBox[b] = FAABB(BinMin[b], BinMax[b]);
				}
				else
				{
					RightCount[b] = RightCount[b + 1] + Counts[b];
					FVector RMn = RightBox[b + 1].Min;
					FVector RMx = RightBox[b + 1].Max;
					FAABB Add(BinMin[b], BinMax[b]);
					ExpandMinMax(RMn, RMx, Add);
					RightBox[b] = FAABB(RMn, RMx);
				}
			}

			// split은 bin 경계 사이(0..BinCount-2)에서 평가
			for (int32 s = 0; s < BinCount - 1; ++s)
			{
				const int32 NL = LeftCount[s];
				const int32 NR = RightCount[s + 1];
				if (NL == 0 || NR == 0) continue;

				const float SAL = SurfaceArea(LeftBox[s]);
				const float SAR = SurfaceArea(RightBox[s + 1]);

				// 정규화하지 않아도 상대 비교 가능
				const float Cost = SAL * NL + SAR * NR;

				if (Cost < BestCost)
				{
					BestCost = Cost;
					BestAxis = Axis;
					BestSplitBin = s;
				}
			}
		};

	if (!bDegenerate)
	{
		TryAxis(0);
		TryAxis(1);
		TryAxis(2);
	}

	// 3) 분할 불가/이득 없음 → leaf 또는 fallback
	if (BestAxis < 0 || BestSplitBin < 0)
	{
		// Fallback: 가장 긴 축 기준 median split
		const FVector Ext = BMax - BMin;
		int64 Axis = 0;
		if (Ext.Y > Ext.X) Axis = 1;
		if (Ext.Z > ((Axis == 0) ? Ext.X : Ext.Y)) Axis = 2;

		const float Mid = ((Axis == 0 ? (BMin.X + BMax.X)
			: (Axis == 1 ? (BMin.Y + BMax.Y) : (BMin.Z + BMax.Z)))) * 0.5f;

		auto GetCenter = [&](int64 Idx)->float {
			const FAABB& A = PrimBounds[Idx];
			return Axis == 0 ? (A.Min.X + A.Max.X) * 0.5f
				: Axis == 1 ? (A.Min.Y + A.Max.Y) * 0.5f
				: (A.Min.Z + A.Max.Z) * 0.5f;
			};

		int64 LeftCountMedian = 0;
		for (int64 I = 0; I < Count; ++I)
		{
			if (GetCenter(IndexPtr[I]) < Mid)
				std::swap(IndexPtr[I], IndexPtr[LeftCountMedian++]);
		}
		if (LeftCountMedian == 0 || LeftCountMedian == Count)
			LeftCountMedian = Count / 2;

		const int64 L = BuildRecursive(IndexPtr, LeftCountMedian);
		const int64 R = BuildRecursive(IndexPtr + LeftCountMedian, Count - LeftCountMedian);

		Parent[L] = NodeIndex;
		Parent[R] = NodeIndex;

		FNode& NodeRef = Nodes[NodeIndex];
		NodeRef.Left = L;
		NodeRef.Right = R;
		NodeRef.Start = 0;
		NodeRef.Count = 0;
		NodeRef.Bounds = FAABB(BMin, BMax);
		return NodeIndex;
	}

	// 4) SAH 선택 결과로 파티션 (bestAxis, bestSplitBin)
	const float AxisCMin = (BestAxis == 0 ? CMin.X : (BestAxis == 1 ? CMin.Y : CMin.Z));
	const float AxisExt = (BestAxis == 0 ? CExt.X : (BestAxis == 1 ? CExt.Y : CExt.Z));
	const float BinSize = AxisExt / static_cast<float>(BinCount);
	const float SplitPos = AxisCMin + BinSize * static_cast<float>(BestSplitBin + 1);

	auto GetCenterAxis = [&](int64 Idx)->float {
		const FAABB& A = PrimBounds[Idx];
		return BestAxis == 0 ? (A.Min.X + A.Max.X) * 0.5f
			: BestAxis == 1 ? (A.Min.Y + A.Max.Y) * 0.5f
			: (A.Min.Z + A.Max.Z) * 0.5f;
		};

	int64 LeftCount = 0;
	for (int64 I = 0; I < Count; ++I)
	{
		if (GetCenterAxis(IndexPtr[I]) < SplitPos)
			std::swap(IndexPtr[I], IndexPtr[LeftCount++]);
	}
	if (LeftCount == 0 || LeftCount == Count)
		LeftCount = Count / 2; // 안전 보정

	// 5) 재귀
	const int64 L = BuildRecursive(IndexPtr, LeftCount);
	const int64 R = BuildRecursive(IndexPtr + LeftCount, Count - LeftCount);

	Parent[L] = NodeIndex;
	Parent[R] = NodeIndex;

	FNode& NodeRef = Nodes[NodeIndex];
	NodeRef.Left = L;
	NodeRef.Right = R;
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

bool FBVH::RayIntersectsAABB(const FRayCached& Ray, const FAABB& Box, float& OutTMin, float& OutTMax) const
{
	float TMin = 0.f, TMax = std::numeric_limits<float>::max();

	const float BMin[3] = { Box.Min.X, Box.Min.Y, Box.Min.Z };
	const float BMax[3] = { Box.Max.X, Box.Max.Y, Box.Max.Z };

	for (int I = 0; I < 3; ++I)
	{
		const float InvD = Ray.InvDir[I];
		float T0 = (BMin[I] - Ray.Origin[I]) * InvD;
		float T1 = (BMax[I] - Ray.Origin[I]) * InvD;
		if (T0 > T1) std::swap(T0, T1);
		TMin = std::max(TMin, T0);
		TMax = std::min(TMax, T1);
		if (TMax < TMin)
		{
			return false;
		}
	}
	OutTMin = TMin;
	OutTMax = TMax;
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

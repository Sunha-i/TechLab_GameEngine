#pragma once
#include <vector>
#include "Global/Types.h"
#include "Physics/Public/AABB.h"
#include "Component/Public/PrimitiveComponent.h"

class FBVH
{
public:
	// 인풋: 씬의 Primitive 포인터 목록 (월드 AABB는 UPrimitiveComponent에서 가져옴)
	void Build(const TArray<UPrimitiveComponent*>& InPrimitives);

	// Ray와 교차 가능한 후보 프리미티브를 outCandidates에 추가 (교차 '가능성'만 필터)
	void QueryRay(const FRay& Ray, TArray<UPrimitiveComponent*>& OutCandidates) const;

	// 전체 리핏 (바텀업)
	void Refit();

	// Dirty-only 리핏 (프리미티브 인덱스 집합)
	void RefitDirty(const TArray<int64>& DirtyPrimIndices);

	// Dirty-only 리핏 (프리미티브 포인터 집합)
	void RefitDirtyByPrims(const TArray<UPrimitiveComponent*>& DirtyPrims);

	void Clear();

	// front-to-back 트래버설 중 조기 가지치기 + 리프에서 정밀 검사 수행
	bool TraverseFrontToBackFirstHit(const FRay& Ray, float& InOutBestDist, UPrimitiveComponent*& OutHit, const std::function<bool(UPrimitiveComponent*, float&)>& PreciseTest) const;

	size_t GetPrimitiveCount() const { return Primitives.size(); }

private:
	struct FNode
	{
		FAABB Bounds;
		int64 Left = -1;
		int64 Right = -1;
		int64 Start = 0;   // leaf: Primitives[start..start+count)
		int64 Count = 0;
		bool  IsLeaf() const { return Count > 0; }
	};

	// 내부 저장
	TArray<FNode> Nodes;
	TArray<UPrimitiveComponent*> Primitives; // leaf에 인덱스 저장을 위한 배열
	TArray<int64> Indices;                   // Primitives 인덱스
	TArray<FAABB> PrimBounds;                // 각 Primitive의 월드 AABB

	// Dirty-only 리핏 지원용 캐시
	TArray<int64> Parent;                    // 각 노드의 부모 인덱스 (루트는 -1)
	TArray<int64> PrimToLeaf;                // 각 프리미티브가 속한 leaf 노드 인덱스
	TMap<UPrimitiveComponent*, int64> PrimIndexMap; // 포인터→인덱스

	// SAH 보조: AABB 표면적
	static float SurfaceArea(const FAABB& B);

	int64 BuildRecursive(int64* IndexPtr, int64 Count);

	struct FRayCached
	{
		float Origin[3];
		float InvDir[3];
	};

	bool RayIntersectsAABB(const FRayCached& Ray, const FAABB& Box) const;

	// TMin/TMax까지 계산해 반환
	bool RayIntersectsAABB(const FRayCached& Ray, const FAABB& Box, float& OutTMin, float& OutTMax) const;

	// 바텀업 리핏
	void RefitNode(int64 NodeIndex);

	// 부분 리핏 보조
	void RefitLeafBounds(int64 LeafNodeIndex);
	void RefitInternalBounds(int64 NodeIndex);
};

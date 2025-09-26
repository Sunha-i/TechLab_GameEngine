#pragma once
#include <vector>
#include "Global/Types.h"
#include "Physics/Public/AABB.h"
#include "Component/Public/PrimitiveComponent.h"

// 매우 단순한 SAH 없이 median split 기반 BVH
class FBVH
{
public:
	// 인풋: 씬의 Primitive 포인터 목록 (월드 AABB는 UPrimitiveComponent에서 가져옴)
	void Build(const TArray<UPrimitiveComponent*>& InPrimitives);

	// Ray와 교차 가능한 후보 프리미티브를 outCandidates에 추가 (교차 '가능성'만 필터)
	void QueryRay(const FRay& Ray, TArray<UPrimitiveComponent*>& OutCandidates) const;

	// 개수 동일 시 바운딩만 갱신
	void Refit();

	void Clear();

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

	int64 BuildRecursive(int64* IndexPtr, int64 Count);
	bool RayIntersectsAABB(const FRay& Ray, const FAABB& Box) const;

	// 바텀업 리핏
	void RefitNode(int64 NodeIndex);
};

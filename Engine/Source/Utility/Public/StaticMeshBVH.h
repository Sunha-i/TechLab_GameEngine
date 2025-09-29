#pragma once
#include <functional>
#include "Physics/Public/AABB.h"

// 정적 메시의 Triangle BVH
class FStaticMeshBVH
{
public:
	// vertices: 모델 공간 정점, indices: null이면 0..N-1 삼각형 리스트(3개씩)
	void Build(const TArray<FNormalVertex>& Vertices, const TArray<uint32>* Indices);

	// front-to-back 순회. cutoffT는 모델T 컷(없으면 +inf). 방문 콜백은 (triIndex)->void
	void TraverseFrontToBack(const FRay& ModelRay, float CutoffT,
		const std::function<void(int32 /*TriIndex*/)>& VisitTriangle) const;

	bool IsBuilt() const { return !Nodes.empty(); }
	void Clear();

private:
	struct FTriRef { int32 Index; }; // 삼각형 인덱스(0..NumTris-1)

	struct FNode
	{
		FAABB Bounds;
		int32 Left = -1;
		int32 Right = -1;
		int32 Start = 0; // leaf: TriRefs[start..start+count)
		int32 Count = 0;
		bool IsLeaf() const { return Count > 0; }
	};

	TArray<FNode>   Nodes;
	TArray<FTriRef> TriRefs;        // 삼각형 인덱스 배열(빌드 중 파티션)
	TArray<FAABB>   TriBounds;      // 각 삼각형의 AABB
	const TArray<FNormalVertex>* Vtx = nullptr;
	const TArray<uint32>* Idx = nullptr;
	int32 NumTris = 0;

	// SAH 보조: AABB 표면적
	static float SurfaceArea(const FAABB& B);

	// 빌드 보조
	int32 BuildRecursive(int32* TriIndexPtr, int32 Count);
	FAABB ComputeTriBounds(int32 TriIdx) const;

	// 레이/AABB
	struct FRayCached { float Origin[3]; float InvDir[3]; };
	static bool RayIntersectsAABB(const FRayCached& Ray, const FAABB& Box, float& OutTMin, float& OutTMax);

	// 모델 공간 레이 캐싱
	static inline FRayCached CacheRay(const FRay& R)
	{
		FRayCached C{
			{ R.Origin.X, R.Origin.Y, R.Origin.Z },
			{ 0,0,0 }
		};
		C.InvDir[0] = (fabsf(R.Direction.X) > 1e-8f) ? 1.0f / R.Direction.X : std::numeric_limits<float>::infinity();
		C.InvDir[1] = (fabsf(R.Direction.Y) > 1e-8f) ? 1.0f / R.Direction.Y : std::numeric_limits<float>::infinity();
		C.InvDir[2] = (fabsf(R.Direction.Z) > 1e-8f) ? 1.0f / R.Direction.Z : std::numeric_limits<float>::infinity();
		return C;
	}
};

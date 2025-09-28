#pragma once
#include "Physics/Public/AABB.h"
#include "Global/Types.h"
#include "Component/Public/PrimitiveComponent.h"
#include "Render/Spatial/Public/Frustum.h"
#include <array>

class UPrimitiveComponent;

struct FOctree
{
private:
	struct FOctreeNode;
	// Position tracking for efficient updates/removals
	struct FObjectInfo
	{
		FOctreeNode* ContainingNode;
		FAABB LastKnownBounds;

		FObjectInfo() : ContainingNode(nullptr), LastKnownBounds() {}
		FObjectInfo(FOctreeNode* Node, const FAABB& Bounds)
			: ContainingNode(Node), LastKnownBounds(Bounds) {
		}
	};

	mutable TMap<UPrimitiveComponent*, FObjectInfo> ObjectLocationMap;
	struct FOctreeNode
	{
		FAABB Bounds;
		TArray<UPrimitiveComponent*> Objects;
		std::array<FOctreeNode*, 8> Children;  // 8개 자식 (고정 크기)
		bool bIsLeaf = true;

		static constexpr int MAX_OBJECTS_PER_NODE = 10;
		static constexpr int MAX_DEPTH = 32;  // Very high limit, effectively unlimited

		FOctreeNode(const FAABB& InBounds) : Bounds(InBounds) { Children.fill(nullptr); }
		~FOctreeNode();

		void Subdivide();
		void Insert(UPrimitiveComponent* Object, const FAABB& ObjectBounds, int Depth);
		FOctreeNode* InsertAndTrack(UPrimitiveComponent* Object, const FAABB& ObjectBounds, int Depth);
		void Query(const FAABB& QueryBounds, TArray<UPrimitiveComponent*>& Results) const;
		void QueryFrustum(const FFrustum& Frustum, TArray<UPrimitiveComponent*>& Results) const;
		void Clear();

		FAABB GetChildBounds(int ChildIndex) const;
		FAABB GetChildLooseBounds(int ChildIndex) const;  // 1.5x expanded bounds
		int GetBestChildIndex(const FAABB& ObjectBounds) const;
	};

	FOctreeNode* Root = nullptr;
	FAABB WorldBounds;

public:
	FOctree() = default;
	FOctree(const FAABB& InWorldBounds) : WorldBounds(InWorldBounds)
	{
		Root = new FOctreeNode(InWorldBounds);
	}
	~FOctree() { delete Root; }

	FOctree(const FOctree&) = delete;
	FOctree& operator=(const FOctree&) = delete;
	FOctree(FOctree&& Other) noexcept
		: ObjectLocationMap(std::move(Other.ObjectLocationMap)), Root(Other.Root), WorldBounds(Other.WorldBounds)
	{
		Other.Root = nullptr;
	}

	void Initialize(const FAABB& InWorldBounds);
	void Clear();

	bool Insert(UPrimitiveComponent* Object);
	bool Insert(UPrimitiveComponent* Object, const FAABB& ObjectBounds);

	void Remove(UPrimitiveComponent* Object);
	bool Update(UPrimitiveComponent* Object);

	TArray<UPrimitiveComponent*> Query(const FAABB& QueryBounds) const;
	TArray<UPrimitiveComponent*> QueryFrustum(const FFrustum& Frustum) const;

	// Statistics
	uint32 GetObjectCount() const;
	uint32 GetNodeCount() const;

	const FAABB& GetWorldBounds() const { return WorldBounds; }
	uint32 GetMaxNodeObjectCount() const;
	
private:
	// Helper Functions
	bool IsValidObject(UPrimitiveComponent* Object, const FAABB& ObjectBounds) const;
	uint32 CountObjects(FOctreeNode* Node) const;
	uint32 CountNodes(FOctreeNode* Node) const;
	uint32 GetMaxNodeObjectCount(FOctreeNode* Node) const;
};

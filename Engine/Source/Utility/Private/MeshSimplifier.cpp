#include "pch.h"
#include "Global/Types.h"
#include "Utility/Public/MeshSimplifier.h"
#include "Component/Mesh/Public/StaticMesh.h"

// Helper function to create a quadric matrix from a plane
FMatrix QuadricFromPlane(const FVector& p, const FVector& n)
{
    float A = n.X;
    float B = n.Y;
    float C = n.Z;
    float D = -n.Dot(p);

    return FMatrix(
        A * A, A * B, A * C, A * D,
        A * B, B * B, B * C, B * D,
        A * C, B * C, C * C, C * D,
        A * D, B * D, C * D, D * D
    );
}

FStaticMesh* UMeshSimplifier::Simplify(const FStaticMesh* InOriginalMesh, float InTargetRatio)
{
    if (!InOriginalMesh || InTargetRatio <= 0.0f || InTargetRatio >= 1.0f)
    {
        return nullptr;
    }

    // 1. Initialize internal data structures from FStaticMesh
    TArray<FSimplifyVertex> Vertices;
	TArray<FSimplifyFace> Faces;
    Vertices.reserve(InOriginalMesh->Vertices.size());
    Faces.reserve(InOriginalMesh->Indices.size() / 3);

    for (const auto& V : InOriginalMesh->Vertices)
    {
		Vertices.push_back({ V.Position, FMatrix() });
    }

    for (size_t i = 0; i < InOriginalMesh->Indices.size(); i += 3)
    {
        Faces.push_back({ (int)InOriginalMesh->Indices[i], (int)InOriginalMesh->Indices[i + 1], (int)InOriginalMesh->Indices[i + 2] });
    }

    // 2. Calculate initial quadrics for each vertex
    for (const auto& Face : Faces)
    {
        FVector P0 = Vertices[Face.V[0]].Position;
        FVector P1 = Vertices[Face.V[1]].Position;
        FVector P2 = Vertices[Face.V[2]].Position;

        FVector Normal = (P1 - P0).Cross(P2 - P0);
        Normal.Normalize();

        FMatrix FaceQuadric = QuadricFromPlane(P0, Normal);

        Vertices[Face.V[0]].Quadric += FaceQuadric;
        Vertices[Face.V[1]].Quadric += FaceQuadric;
        Vertices[Face.V[2]].Quadric += FaceQuadric;
    }

    // 3. Identify all unique edges and calculate collapse cost for each
	TPriorityQueue<FCollapseCandidate, TArray<FCollapseCandidate>, std::greater<FCollapseCandidate>> EdgeQueue;
    std::map<std::pair<int, int>, bool> EdgeProcessed;

    for (size_t i = 0; i < Faces.size(); ++i)
    {
        auto& Face = Faces[i];
        for (int j = 0; j < 3; ++j)
        {
            int V1Idx = Face.V[j];
            int V2Idx = Face.V[(j + 1) % 3];
            if (V1Idx > V2Idx) std::swap(V1Idx, V2Idx);

            if (EdgeProcessed.find({V1Idx, V2Idx}) == EdgeProcessed.end())
            {
                EdgeProcessed[{V1Idx, V2Idx}] = true;

                FMatrix Q = Vertices[V1Idx].Quadric + Vertices[V2Idx].Quadric;

                FVector P1 = Vertices[V1Idx].Position;
                FVector P2 = Vertices[V2Idx].Position;
                FVector Pmid = (P1 + P2) * 0.5f;

                auto CalculateError = [&](const FVector& p, const FMatrix& quadric) -> float {
                    FVector4 P4(p.X, p.Y, p.Z, 1.0f);
                    FVector4 Qp = FMatrix::VectorMultiply(P4, quadric);
                    return P4.Dot3(Qp);
                };

                float Cost1 = CalculateError(P1, Q);
                float Cost2 = CalculateError(P2, Q);
                float CostMid = CalculateError(Pmid, Q);

                FCollapseCandidate Candidate;
                Candidate.V1 = V1Idx;
                Candidate.V2 = V2Idx;

                if (Cost1 <= Cost2 && Cost1 <= CostMid)
                {
                    Candidate.Cost = Cost1;
                    Candidate.OptimalPosition = P1;
                }
                else if (Cost2 <= CostMid)
                {
                    Candidate.Cost = Cost2;
                    Candidate.OptimalPosition = P2;
                }
                else
                {
                    Candidate.Cost = CostMid;
                    Candidate.OptimalPosition = Pmid;
                }
                EdgeQueue.push(Candidate);
            }
        }
    }

    // 4. Iteratively collapse edges
    int TargetFaceCount = static_cast<int>(Faces.size() * InTargetRatio);
    int ActiveFaces = Faces.size();

    while (ActiveFaces > TargetFaceCount && !EdgeQueue.empty())
    {
        FCollapseCandidate C = EdgeQueue.top();
        EdgeQueue.pop();

        if (!Vertices[C.V1].bIsActive || !Vertices[C.V2].bIsActive)
        {
            continue; // Stale candidate
        }

        // Collapse V2 into V1
        FSimplifyVertex& V1 = Vertices[C.V1];
        FSimplifyVertex& V2 = Vertices[C.V2];

        V1.Position = C.OptimalPosition;
        V1.Quadric = V1.Quadric + V2.Quadric;
        V2.bIsActive = false;

        // Update faces that referenced V2 to now reference V1
        TArray<int> FacesToUpdate;
        for (size_t i = 0; i < Faces.size(); ++i)
		{
            if (Faces[i].bIsActive && (Faces[i].V[0] == C.V2 || Faces[i].V[1] == C.V2 || Faces[i].V[2] == C.V2))
			{
                for (int j = 0; j < 3; ++j)
				{
                    if (Faces[i].V[j] == C.V2)
					{
                        Faces[i].V[j] = C.V1;
                    }
                }
            }
        }

        // Remove degenerate faces and update costs
        for (size_t i = 0; i < Faces.size(); ++i)
        {
            if (Faces[i].bIsActive)
            {
                int V0Idx = Faces[i].V[0];
                int V1Idx = Faces[i].V[1];
                int V2Idx = Faces[i].V[2];

                if (V0Idx == V1Idx || V1Idx == V2Idx || V0Idx == V2Idx)
                {
                    Faces[i].bIsActive = false;
                    ActiveFaces--;
                }
            }
        }
    }

    // 5. Finalize mesh
    FStaticMesh* SimplifiedMesh = new FStaticMesh();
    TMap<int, int> OldToNewIndices;
    int NewIdx = 0;

    for (size_t i = 0; i < Vertices.size(); ++i)
    {
        if (Vertices[i].bIsActive)
        {
            FNormalVertex v;
            v.Position = Vertices[i].Position;
            SimplifiedMesh->Vertices.push_back(v);
            OldToNewIndices[i] = NewIdx++;
        }
    }

    for (const auto& Face : Faces)
    {
        if (Face.bIsActive)
        {
            SimplifiedMesh->Indices.push_back(OldToNewIndices[Face.V[0]]);
            SimplifiedMesh->Indices.push_back(OldToNewIndices[Face.V[1]]);
            SimplifiedMesh->Indices.push_back(OldToNewIndices[Face.V[2]]);
        }
    }

    // Invalidate old sections and create a new one for the simplified mesh
    SimplifiedMesh->Sections.clear();
    if (SimplifiedMesh->Indices.size() > 0)
    {
        FMeshSection NewSection;
        NewSection.MaterialSlot = 0; // Default to the first material
        NewSection.StartIndex = 0;
        NewSection.IndexCount = SimplifiedMesh->Indices.size();
        SimplifiedMesh->Sections.push_back(NewSection);
    }

    return SimplifiedMesh;

    // For now, return null until implementation is complete
    return nullptr;
}

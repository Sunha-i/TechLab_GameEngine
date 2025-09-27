#include "pch.h"
#include "Render/Spatial/Public/Frustum.h"

void FFrustum::ConstructFromViewProjectionMatrix(const FMatrix& ViewProjMatrix)
{
	// Extract planes from combined matrix
	// Common form: (row 3 ± row X)
	// Note: OpenGL uses -1~1 clip space, DirectX uses 0~1.

	// Left plane: W + X
	Planes[Left].Normal.X = ViewProjMatrix.Data[0][3] + ViewProjMatrix.Data[0][0];
	Planes[Left].Normal.Y = ViewProjMatrix.Data[1][3] + ViewProjMatrix.Data[1][0];
	Planes[Left].Normal.Z = ViewProjMatrix.Data[2][3] + ViewProjMatrix.Data[2][0];
	Planes[Left].Distance = ViewProjMatrix.Data[3][3] + ViewProjMatrix.Data[3][0];
	Planes[Left].Normalize();

	// Right plane: W - X
	Planes[Right].Normal.X = ViewProjMatrix.Data[0][3] - ViewProjMatrix.Data[0][0];
	Planes[Right].Normal.Y = ViewProjMatrix.Data[1][3] - ViewProjMatrix.Data[1][0];
	Planes[Right].Normal.Z = ViewProjMatrix.Data[2][3] - ViewProjMatrix.Data[2][0];
	Planes[Right].Distance = ViewProjMatrix.Data[3][3] - ViewProjMatrix.Data[3][0];
	Planes[Right].Normalize();

	// Bottom plane: W + Y
	Planes[Bottom].Normal.X = ViewProjMatrix.Data[0][3] + ViewProjMatrix.Data[0][1];
	Planes[Bottom].Normal.Y = ViewProjMatrix.Data[1][3] + ViewProjMatrix.Data[1][1];
	Planes[Bottom].Normal.Z = ViewProjMatrix.Data[2][3] + ViewProjMatrix.Data[2][1];
	Planes[Bottom].Distance = ViewProjMatrix.Data[3][3] + ViewProjMatrix.Data[3][1];
	Planes[Bottom].Normalize();

	// Top plane: W - Y
	Planes[Top].Normal.X = ViewProjMatrix.Data[0][3] - ViewProjMatrix.Data[0][1];
	Planes[Top].Normal.Y = ViewProjMatrix.Data[1][3] - ViewProjMatrix.Data[1][1];
	Planes[Top].Normal.Z = ViewProjMatrix.Data[2][3] - ViewProjMatrix.Data[2][1];
	Planes[Top].Distance = ViewProjMatrix.Data[3][3] - ViewProjMatrix.Data[3][1];
	Planes[Top].Normalize();

	// Near plane: Z (DirectX 0~1 Range)
	Planes[Near].Normal.X = ViewProjMatrix.Data[0][2];
	Planes[Near].Normal.Y = ViewProjMatrix.Data[1][2];
	Planes[Near].Normal.Z = ViewProjMatrix.Data[2][2];
	Planes[Near].Distance = ViewProjMatrix.Data[3][2];
	Planes[Near].Normalize();

	// Far plane: W - Z
	Planes[Far].Normal.X = ViewProjMatrix.Data[0][3] - ViewProjMatrix.Data[0][2];
	Planes[Far].Normal.Y = ViewProjMatrix.Data[1][3] - ViewProjMatrix.Data[1][2];
	Planes[Far].Normal.Z = ViewProjMatrix.Data[2][3] - ViewProjMatrix.Data[2][2];
	Planes[Far].Distance = ViewProjMatrix.Data[3][3] - ViewProjMatrix.Data[3][2];
	Planes[Far].Normalize();
}

/* AABB test against frustum */
bool FFrustum::IsBoxInFrustum(const FAABB& Box) const
{
	for (int i = 0; i < PlaneCount; ++i)
	{
		const FPlane& Plane = Planes[i];

		// pick most "positive" corner relative to plane normal
		FVector ClosestPoint;
		ClosestPoint.X = (Plane.Normal.X > 0.0f) ? Box.Max.X : Box.Min.X;
		ClosestPoint.Y = (Plane.Normal.Y > 0.0f) ? Box.Max.Y : Box.Min.Y;
		ClosestPoint.Z = (Plane.Normal.Z > 0.0f) ? Box.Max.Z : Box.Min.Z;

		if (Plane.GetDistanceToPoint(ClosestPoint) < -FRUSTUM_EPSILON)
			return false;	// culled
	}
	return true;
}

/* point test */
bool FFrustum::IsPointInFrustum(const FVector& Point) const
{
	for (int i = 0; i < PlaneCount; ++i)
	{
		if (Planes[i].GetDistanceToPoint(Point) < 0.0f)
			return false;
	}
	return true;
}

/* sphere test */
bool FFrustum::IsSphereInFrustum(const FVector& Center, float Radius) const
{
	for (int i = 0; i < PlaneCount; ++i)
	{
		if (Planes[i].GetDistanceToPoint(Center) < -Radius)
			return false;
	}
	return true;
}

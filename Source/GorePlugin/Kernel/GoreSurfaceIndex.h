#pragma once

#include <GorePlugin/Kernel/GoreTypes.h>

#include <Foundation/Math/BoundingBox.h>

/// \brief Answers "how far is the skin" and "is this point inside the body" for a triangle mesh.
///
/// Inside is decided by the winding number, so small gaps and open edges in a mesh do no harm. The triangles are kept in
/// two levels of clusters; a far cluster counts as one small patch.
class PL_GOREPLUGIN_DLL plGoreSurfaceIndex
{
public:
  void Build(plArrayPtr<const plVec3> positions, plArrayPtr<const plUInt32> indices, float fSize);

  bool IsEmpty() const { return m_Triangles.IsEmpty(); }

  /// 1 inside a closed mesh, 0 outside. More than 1 where closed parts overlap.
  float GetWinding(const plVec3& vPosition) const;

  PL_ALWAYS_INLINE bool IsInside(const plVec3& vPosition) const { return GetWinding(vPosition) > 0.5f; }

  /// Distance to the nearest triangle, at most fMaxDistance.
  float GetDistance(const plVec3& vPosition, float fMaxDistance) const;

  /// Appends every source triangle whose box touches the given one.
  void FindTriangles(const plBoundingBox& box, plDynamicArray<plUInt32>& out_triangles) const;

  struct Hit
  {
    float m_fDistance = 0.0f;
    plUInt32 m_uiTriangle = plInvalidIndex;
    plVec3 m_vPosition = plVec3::MakeZero();
    plVec3 m_vNormal = plVec3::MakeZero();
  };

  /// First triangle along a ray, from either side.
  bool Raycast(const plVec3& vOrigin, const plVec3& vDirection, float fMaxDistance, Hit& out_hit) const;

  plUInt64 GetHeapMemoryUsage() const;

private:
  struct Triangle
  {
    PL_DECLARE_POD_TYPE();

    plVec3 m_vCorner[3];
    plUInt32 m_uiSource;
  };

  struct Cluster
  {
    PL_DECLARE_POD_TYPE();

    plVec3 m_vCenter;
    float m_fRadius;
    plVec3 m_vAreaNormal; ///< sum of the triangles' area-weighted normals
    plUInt32 m_uiFirst;   ///< triangles of a leaf, leaves of a group
    plUInt32 m_uiCount;
  };

  Cluster MakeCluster(plUInt32 uiFirstTriangle, plUInt32 uiTriangleCount) const;

  plDynamicArray<Triangle> m_Triangles; ///< in leaf order
  plDynamicArray<Cluster> m_Leaves;     ///< in group order
  plDynamicArray<Cluster> m_Groups;
};

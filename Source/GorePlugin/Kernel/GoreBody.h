#pragma once

#include <GorePlugin/Kernel/GoreAnatomy.h>
#include <GorePlugin/Kernel/GoreSurfaceIndex.h>

#include <Foundation/Containers/HashTable.h>
#include <Foundation/Threading/Mutex.h>

/// \brief One mesh of a character, prepared for cutting. Shared by every character that uses the mesh.
///
/// Built once on a worker thread. Everything is in the mesh's bind pose and only read afterwards, except for the limb
/// slices, which are made on first use.
class PL_GOREPLUGIN_DLL plGoreBody : public plRefCounted
{
public:
  /// The mesh as the cutter needs it.
  struct Source
  {
    plDynamicArray<plVec3> m_Positions;
    plDynamicArray<plVec3> m_Normals;
    plDynamicArray<plUInt16> m_Bones; ///< four per vertex
    plDynamicArray<float> m_Weights;  ///< four per vertex
    plDynamicArray<plUInt32> m_Indices;
    plDynamicArray<plUInt16> m_SubMeshes;     ///< one per triangle
    plDynamicArray<plUInt16> m_BoneToJoint;   ///< index into the anatomy's joints, 0xFFFF for none
    plDynamicArray<plVec3> m_JointPositions;  ///< one per joint of the anatomy

    /// One per sub-mesh, or empty. Triangles of such a sub-mesh are kept or dropped, never split, because something else
    /// moves their vertices, for example a cloth simulation.
    plDynamicArray<bool> m_WholeSubMeshes;
  };

  void Build(Source&& source, const plSharedPtr<const plGoreAnatomy>& pAnatomy);

  const Source& GetSource() const { return m_Source; }
  const plGoreAnatomy& GetAnatomy() const { return *m_pAnatomy; }
  const plGoreSurfaceIndex& GetSurface() const { return m_Surface; }
  const plBoundingBox& GetBounds() const { return m_Bounds; }

  plUInt32 GetTriangleCount() const { return m_Source.m_Indices.GetCount() / 3; }

  /// False for triangles that are only kept or dropped, see Source::m_WholeSubMeshes.
  bool CanSplit(plUInt32 uiTriangle) const
  {
    const plUInt32 uiSubMesh = m_Source.m_SubMeshes[uiTriangle];
    return uiSubMesh >= m_Source.m_WholeSubMeshes.GetCount() || !m_Source.m_WholeSubMeshes[uiSubMesh];
  }

  /// Size relative to a 1.8 m human.
  float GetScale() const { return m_fScale; }

  /// True when the mesh's triangles face the other way round. The source triangles here always have the normal of a
  /// counter-clockwise triangle outside; output for this mesh has to be flipped back.
  bool IsWindingFlipped() const { return m_bWindingFlipped; }

  /// Vertices at the same position share one number.
  plUInt32 GetWeldId(plUInt32 uiVertex) const { return m_WeldIds[uiVertex]; }
  plUInt32 GetWeldCount() const { return m_uiWeldCount; }

  plGoreVertex MakeVertex(plUInt32 uiSourceVertex) const;

  /// Bones seen inside holes: the skeleton, a skull and ribs that follow the chest.
  plArrayPtr<const plGoreInnerBone> GetInnerBones() const { return m_InnerBones; }

  plVec3 GetLimbStart(plUInt32 uiLimb) const { return m_Source.m_JointPositions[m_pAnatomy->GetLimbs()[uiLimb].m_uiJoint]; }
  plVec3 GetLimbEnd(plUInt32 uiLimb) const { return m_Source.m_JointPositions[m_pAnatomy->GetLimbs()[uiLimb].m_uiEndJoint]; }

  /// How cleanly this mesh can be cut through a limb.
  struct CutPlace
  {
    float m_fPosition = 0.5f; ///< along the limb, 0..1
    float m_fScore = 1000.0f; ///< the lower the cleaner; below 100 is one closed outline
    float m_fRadius = 0.0f;   ///< mean radius of the innermost outline
    bool m_bCovered = false;  ///< the mesh has skin around this limb
  };

  const CutPlace& GetCutPlace(plUInt32 uiLimb) const { return m_CutPlaces[uiLimb]; }

  /// Sample points across a limb that lie inside the body.
  struct Slice
  {
    plVec3 m_vNormal = plVec3::MakeZero();
    float m_fPosition = 0.0f;
    plDynamicArray<plVec3> m_Points;
  };

  /// Eight slices along the limb, made on first use.
  plArrayPtr<const Slice> GetSlices(plUInt32 uiLimb) const;

  /// A slice in any plane. Returns false when the plane misses the limb.
  bool MakeSlice(plUInt32 uiLimb, float fPosition, const plVec3& vNormal, Slice& out_slice) const;

  /// Sample points across the head at its middle.
  const Slice& GetHeadSlice() const { return m_HeadSlice; }

  plUInt64 GetHeapMemoryUsage() const;

private:
  void FixWinding();
  void WeldVertices();
  void FindInnerBones();
  void AddRibs();
  void FindCutPlaces();
  void FloodSlice(const plVec3& vCenter, const plVec3& vNormal, plInt32 iReach, plDynamicArray<plVec3>& out_points) const;
  float CastInside(const plVec3& vOrigin, const plVec3& vDirection, float fMaxDistance) const;

  Source m_Source;
  plSharedPtr<const plGoreAnatomy> m_pAnatomy;
  plGoreSurfaceIndex m_Surface;
  plBoundingBox m_Bounds;
  float m_fScale = 1.0f;
  bool m_bWindingFlipped = false;

  plDynamicArray<plUInt32> m_WeldIds;
  plUInt32 m_uiWeldCount = 0;

  plDynamicArray<plGoreInnerBone> m_InnerBones;
  plDynamicArray<CutPlace> m_CutPlaces;
  Slice m_HeadSlice;

  struct LimbSlices
  {
    bool m_bBuilt = false;
    plDynamicArray<Slice> m_Slices;
  };

  mutable plMutex m_SliceMutex;
  mutable plDynamicArray<LimbSlices> m_LimbSlices;
};

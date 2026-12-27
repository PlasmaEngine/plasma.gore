#pragma once

#include <GorePlugin/Kernel/GoreBody.h>
#include <GorePlugin/Kernel/GoreField.h>

/// \brief Holes that touch each other, solved together. Independent of limb cuts, so it stays valid when a limb comes off.
class PL_GOREPLUGIN_DLL plGoreHoleGroup : public plRefCounted
{
public:
  plHybridArray<plUInt32, 8> m_ShapeIds; ///< sorted
  plDynamicArray<plGoreVertex> m_Vertices;
  plDynamicArray<plGoreTriangle> m_Skin;  ///< replaces the removed triangles. m_fValue of its vertices runs from 0 at the hole to 1 at the end of the soaked band.
  plDynamicArray<plGoreTriangle> m_Flesh; ///< hole walls and bones
  plDynamicArray<plUInt32> m_Removed;     ///< source triangles this group replaces, sorted

  /// Points of the skin's edge that found no wall close by. Zero for a closed hole.
  plUInt32 m_uiOpenRimPoints = 0;
  plUInt32 m_uiRimPoints = 0;
};

using plGoreHoleGroupPtr = plSharedPtr<const plGoreHoleGroup>;

/// \brief Cuts holes into a mesh and builds what is seen inside them.
///
/// Always starts from the untouched mesh, so the order of the hits does not matter and nothing wears out.
class PL_GOREPLUGIN_DLL plGoreHoleSolver
{
public:
  /// Width of the soaked band around a hole.
  static constexpr float s_fBand = 0.02f;

  /// Wall cells of one group: a small hole beside a huge one then costs no more than the huge one.
  static constexpr float s_fCellBudget = 2400.0f;

  /// Solves every group that is not in \a known yet. \a inout_groups holds the known groups on input and the current ones on output.
  static void Solve(const plGoreBody& body, plArrayPtr<const plGoreShape> shapes, plDynamicArray<plGoreHoleGroupPtr>& inout_groups);

  /// Share of a limb that the holes leave at its thinnest place.
  struct Remaining
  {
    plUInt32 m_uiLimb = plInvalidIndex;
    float m_fPosition = 0.5f;
    plVec3 m_vNormal = plVec3::MakeZero(); ///< the plane it would break along
    float m_fShare = 1.0f;
  };

  /// The weakest limb. ignoredLimbs is a bit per limb.
  static Remaining FindWeakestLimb(const plGoreBody& body, plArrayPtr<const plGoreShape> shapes, plUInt64 uiIgnoredLimbs);

  /// Share of the head that is left.
  static float GetRemainingHead(const plGoreBody& body, plArrayPtr<const plGoreShape> shapes);

private:
  static plSharedPtr<plGoreHoleGroup> SolveGroup(const plGoreBody& body, plArrayPtr<const plGoreShape> shapes);
};

#pragma once

#include <GorePlugin/Kernel/GoreBody.h>

/// \brief Where a mesh is cut off: positive beyond the plane in everything that hangs on the joint, negative elsewhere.
///
/// Skin weights decide what belongs to the limb, so a cut through an arm never touches the hip the arm hangs next to.
class PL_GOREPLUGIN_DLL plGoreCutField
{
public:
  /// \param bTorn adds the ragged edge
  void Build(const plGoreBody& body, const plGoreCut& cut, bool bTorn);

  /// False when nothing of the mesh hangs on the joint.
  bool IsTouching() const { return m_bTouching; }

  float GetSourceValue(plUInt32 uiSourceVertex) const { return m_Values[uiSourceVertex]; }
  float Evaluate(const plGoreVertex& vertex) const;

private:
  float Combine(const plVec3& vPosition, float fWeight) const;

  plGoreCut m_Cut;
  float m_fScale = 1.0f;
  bool m_bTorn = false;
  bool m_bTouching = false;
  plDynamicArray<bool> m_BoneBelow;
  plDynamicArray<float> m_Values;
};

/// \brief The lines along which a cut crosses a mesh, joined to outlines around the limb.
class PL_GOREPLUGIN_DLL plGoreOutline
{
public:
  static constexpr plUInt32 Directions = 48;

  struct Ring
  {
    plDynamicArray<plUInt32> m_Loop; ///< point indices in order, counter-clockwise around the axis. Empty when the line is broken.
    plVec2 m_vCenter = plVec2::MakeZero();
    float m_fMeanRadius = 0.0f;
    float m_fCoverage = 0.0f; ///< how much of the way around the limb has skin, 0..1

    /// The outline seen from its centre, in equal angular steps. Gaps are filled from both sides.
    float m_Radius[Directions];
    float m_Height[Directions];
    plUInt32 m_Point[Directions];
  };

  void Build(const plGoreBody& body, const plGoreCut& cut, const plGoreCutField& field);

  bool IsEmpty() const { return m_Rings.IsEmpty(); }

  plUInt32 GetClosedCount() const { return m_uiClosed; }
  plUInt32 GetBrokenCount() const { return m_uiBroken; }

  /// Rings that go around the limb, widest first.
  plArrayPtr<const Ring> GetRings() const { return m_Rings; }

  /// The ring that gets the flesh: the innermost one that is not much smaller than the widest.
  const Ring* GetFleshRing() const { return m_uiFleshRing < m_Rings.GetCount() ? &m_Rings[m_uiFleshRing] : nullptr; }

  plArrayPtr<const plGoreVertex> GetPoints() const { return m_Points; }

  const plVec3& GetU() const { return m_vU; }
  const plVec3& GetV() const { return m_vV; }

private:
  bool MeasureRing(plArrayPtr<const plUInt32> segments, const plGoreCut& cut, Ring& out_ring) const;

  plVec3 m_vU, m_vV;
  plDynamicArray<plGoreVertex> m_Points;
  plDynamicArray<Ring> m_Rings;
  plUInt32 m_uiFleshRing = plInvalidIndex;
  plUInt32 m_uiClosed = 0;
  plUInt32 m_uiBroken = 0;
};

/// \brief Fills a stump: torn flesh that sinks toward the middle, with bone ends.
struct PL_GOREPLUGIN_DLL plGoreCapBuilder
{
  /// Appends the face of one side of a cut. The limb side faces the other way.
  static void Build(const plGoreCut& cut, const plGoreOutline& outline, float fScale, bool bLimbSide, plDynamicArray<plGoreVertex>& ref_vertices, plDynamicArray<plGoreTriangle>& ref_triangles);
};

#pragma once

#include <GorePlugin/Kernel/GoreBody.h>
#include <GorePlugin/Kernel/GoreMath.h>

/// \brief Splits triangles where a distance field crosses zero.
///
/// Two triangles that share an edge get the same new vertex on it, so a cut never opens a gap.
class PL_GOREPLUGIN_DLL plGoreSplitter
{
public:
  plGoreSplitter(const plGoreBody& body, plDynamicArray<plGoreVertex>& ref_vertices)
    : m_Body(body)
    , m_Vertices(ref_vertices)
  {
  }

  plGoreVertex GetVertex(plUInt32 uiIndex) const
  {
    return plGoreIndex::IsMade(uiIndex) ? m_Vertices[plGoreIndex::Raw(uiIndex)] : m_Body.MakeVertex(uiIndex);
  }

  /// The new vertex on an edge whose ends have field values of different sign.
  plUInt32 CutEdge(plUInt32 a, plUInt32 b, float fA, float fB);

  /// Calls emit(triangle, bPositive) for one to three triangles. values are the field at the three corners.
  /// onCut(from, to) is called with the two new vertices when the triangle was split; the positive side is on the left
  /// of from -> to when seen from outside.
  template <typename Emit, typename OnCut>
  void Split(const plGoreTriangle& triangle, const float (&values)[3], Emit&& emit, OnCut&& onCut)
  {
    const bool s[3] = {values[0] > 0.0f, values[1] > 0.0f, values[2] > 0.0f};
    const plUInt32 uiPositive = plUInt32(s[0]) + plUInt32(s[1]) + plUInt32(s[2]);

    if (uiPositive == 0 || uiPositive == 3)
    {
      emit(triangle, uiPositive == 3);
      return;
    }

    const bool bLoneSide = uiPositive == 1;
    const plUInt32 uiLone = s[0] == bLoneSide ? 0 : (s[1] == bLoneSide ? 1 : 2);
    const plUInt32 uiNext = (uiLone + 1) % 3, uiLast = (uiLone + 2) % 3;

    const plUInt32 a = triangle.m_uiIndex[uiLone], b = triangle.m_uiIndex[uiNext], c = triangle.m_uiIndex[uiLast];
    const plUInt32 ab = CutEdge(a, b, values[uiLone], values[uiNext]);
    const plUInt32 ac = CutEdge(a, c, values[uiLone], values[uiLast]);

    auto Send = [&](plUInt32 i0, plUInt32 i1, plUInt32 i2, bool bPositive)
    {
      plGoreTriangle part = triangle;
      part.m_uiIndex[0] = i0;
      part.m_uiIndex[1] = i1;
      part.m_uiIndex[2] = i2;
      emit(part, bPositive);
    };

    Send(a, ab, ac, bLoneSide);
    Send(ab, b, c, !bLoneSide);
    Send(ab, c, ac, !bLoneSide);

    if (bLoneSide)
      onCut(ab, ac);
    else
      onCut(ac, ab);
  }

private:
  const plGoreBody& m_Body;
  plDynamicArray<plGoreVertex>& m_Vertices;
  plHashTable<plUInt64, plUInt32> m_CutEdges;
};

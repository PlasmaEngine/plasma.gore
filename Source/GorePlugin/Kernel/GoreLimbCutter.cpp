#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Kernel/GoreLimbCutter.h>
#include <GorePlugin/Kernel/GoreMath.h>

namespace
{
  /// How far the skin weights of a limb count, in metres for a full weight.
  constexpr float s_fGoreWeightReach = 0.2f;

  constexpr float s_fGoreTear = 0.006f;

  /// Appends triangles of one stump face.
  struct GoreCapWriter
  {
    const plGoreCut& m_Cut;
    plVec3 m_vNormal;
    bool m_bLimbSide;
    plDynamicArray<plGoreVertex>& m_Vertices;
    plDynamicArray<plGoreTriangle>& m_Triangles;

    plUInt32 AddVertex(const plGoreVertex& like, const plVec3& vPosition, const plVec3& vNormal, float fValue)
    {
      plGoreVertex& v = m_Vertices.ExpandAndGetRef();
      v = like;
      v.m_vPosition = vPosition;
      v.m_vNormal = vNormal;
      v.m_vLocal = vPosition - m_Cut.m_vPoint;
      v.m_fValue = fValue;
      return plGoreIndex::Made(m_Vertices.GetCount() - 1);
    }

    void AddTriangle(plUInt32 a, plUInt32 b, plUInt32 c, plGoreSurface::Enum surface)
    {
      plGoreTriangle& t = m_Triangles.ExpandAndGetRef();
      t.m_uiIndex[0] = a;
      t.m_uiIndex[1] = m_bLimbSide ? c : b;
      t.m_uiIndex[2] = m_bLimbSide ? b : c;
      t.m_uiSourceTriangle = plInvalidIndex;
      t.m_uiSubMesh = plGoreTriangle::NoSubMesh;
      t.m_uiSurface = surface;
      t.m_uiPadding = 0;
    }

    /// Joins two rows of vertices that go around the axis counter-clockwise; the first one is the outer one.
    void Join(plArrayPtr<const plUInt32> outer, plArrayPtr<const plUInt32> inner, plGoreSurface::Enum surface)
    {
      const plUInt32 n = outer.GetCount();
      for (plUInt32 k = 0; k < n; ++k)
      {
        const plUInt32 j = (k + 1) % n;
        AddTriangle(outer[k], outer[j], inner[k], surface);
        AddTriangle(outer[j], inner[j], inner[k], surface);
      }
    }

    void RecomputeNormals(plUInt32 uiFirstVertex, plUInt32 uiFirstTriangle)
    {
      for (plUInt32 i = uiFirstVertex; i < m_Vertices.GetCount(); ++i)
        m_Vertices[i].m_vNormal.SetZero();

      for (plUInt32 t = uiFirstTriangle; t < m_Triangles.GetCount(); ++t)
      {
        const plUInt32* i = m_Triangles[t].m_uiIndex;
        const plVec3 a = m_Vertices[plGoreIndex::Raw(i[0])].m_vPosition, b = m_Vertices[plGoreIndex::Raw(i[1])].m_vPosition, c = m_Vertices[plGoreIndex::Raw(i[2])].m_vPosition;
        const plVec3 vNormal = (b - a).CrossRH(c - a);

        for (plUInt32 k = 0; k < 3; ++k)
          m_Vertices[plGoreIndex::Raw(i[k])].m_vNormal += vNormal;
      }

      for (plUInt32 i = uiFirstVertex; i < m_Vertices.GetCount(); ++i)
        m_Vertices[i].m_vNormal = plGoreMath::SafeNormalized(m_Vertices[i].m_vNormal, m_vNormal);
    }
  };
} // namespace

//////////////////////////////////////////////////////////////////////////

void plGoreCutField::Build(const plGoreBody& body, const plGoreCut& cut, bool bTorn)
{
  m_Cut = cut;
  m_fScale = body.GetScale();
  m_bTorn = bTorn;
  m_bTouching = false;

  const plGoreBody::Source& source = body.GetSource();

  m_BoneBelow.SetCount(source.m_BoneToJoint.GetCount());
  for (plUInt32 i = 0; i < m_BoneBelow.GetCount(); ++i)
  {
    const plUInt16 uiJoint = source.m_BoneToJoint[i];
    m_BoneBelow[i] = uiJoint != 0xFFFF && body.GetAnatomy().IsBelow(uiJoint, cut.m_uiJoint);
    m_bTouching |= m_BoneBelow[i];
  }

  const plUInt32 uiVertices = source.m_Positions.GetCount();
  m_Values.SetCountUninitialized(uiVertices);

  if (!m_bTouching)
  {
    for (float& fValue : m_Values)
      fValue = -s_fGoreWeightReach * 0.5f;
    return;
  }

  // vertices at one position get one weight, so the cut does not open seams
  plDynamicArray<plVec2> welded;
  welded.SetCount(body.GetWeldCount(), plVec2::MakeZero());

  for (plUInt32 v = 0; v < uiVertices; ++v)
  {
    float fWeight = 0.0f;
    for (plUInt32 k = 0; k < 4; ++k)
    {
      if (source.m_Weights[v * 4 + k] > 0.0f && m_BoneBelow[source.m_Bones[v * 4 + k]])
        fWeight += source.m_Weights[v * 4 + k];
    }

    welded[body.GetWeldId(v)] += plVec2(fWeight, 1.0f);
  }

  for (plUInt32 v = 0; v < uiVertices; ++v)
  {
    const plVec2 vWeld = welded[body.GetWeldId(v)];
    m_Values[v] = Combine(source.m_Positions[v], vWeld.x / vWeld.y);
  }
}

float plGoreCutField::Combine(const plVec3& vPosition, float fWeight) const
{
  const float fByWeight = (fWeight - 0.5f) * s_fGoreWeightReach * m_fScale;
  if (fWeight <= 0.0f)
    return fByWeight;

  float fPlane = (vPosition - m_Cut.m_vPoint).Dot(m_Cut.m_vAxis);

  if (m_bTorn && plMath::Abs(fPlane) < 0.03f * m_fScale)
    fPlane += plGoreMath::TornEdge(vPosition + plVec3(m_Cut.m_fSeed), m_fScale) * s_fGoreTear * m_fScale;

  return plMath::Min(fPlane, fByWeight);
}

float plGoreCutField::Evaluate(const plGoreVertex& vertex) const
{
  float fWeight = 0.0f;
  for (plUInt32 k = 0; k < 4; ++k)
  {
    if (vertex.m_fBoneWeight[k] > 0.0f && m_BoneBelow[vertex.m_uiBone[k]])
      fWeight += vertex.m_fBoneWeight[k];
  }

  return Combine(vertex.m_vPosition, fWeight);
}

//////////////////////////////////////////////////////////////////////////

void plGoreOutline::Build(const plGoreBody& body, const plGoreCut& cut, const plGoreCutField& field)
{
  m_Points.Clear();
  m_Rings.Clear();
  m_uiFleshRing = plInvalidIndex;
  m_uiClosed = 0;
  m_uiBroken = 0;

  plGoreMath::MakeBasis(cut.m_vAxis, m_vU, m_vV);

  const plDynamicArray<plUInt32>& indices = body.GetSource().m_Indices;

  // every crossed edge is one point, seams included
  plHashTable<plUInt64, plUInt32> pointOfEdge;
  plDynamicArray<plUInt32> segments;

  auto GetPoint = [&](plUInt32 a, plUInt32 b)
  {
    bool bExisted = false;
    plUInt32& uiPoint = pointOfEdge.FindOrAdd(plGoreMath::EdgeKey(body.GetWeldId(a), body.GetWeldId(b)), &bExisted);

    if (!bExisted)
    {
      const float fA = field.GetSourceValue(a), fB = field.GetSourceValue(b);
      uiPoint = m_Points.GetCount();
      m_Points.PushBack(plGoreMath::Mix(body.MakeVertex(a), body.MakeVertex(b), fA / (fA - fB)));
    }

    return uiPoint;
  };

  for (plUInt32 t = 0; t < indices.GetCount(); t += 3)
  {
    const plUInt32 i[3] = {indices[t], indices[t + 1], indices[t + 2]};
    const bool s[3] = {field.GetSourceValue(i[0]) > 0.0f, field.GetSourceValue(i[1]) > 0.0f, field.GetSourceValue(i[2]) > 0.0f};

    if (s[0] == s[1] && s[1] == s[2])
      continue;

    const plUInt32 uiLone = s[1] == s[2] ? 0 : (s[0] == s[2] ? 1 : 2);
    const plUInt32 p = GetPoint(i[uiLone], i[(uiLone + 1) % 3]);
    const plUInt32 q = GetPoint(i[uiLone], i[(uiLone + 2) % 3]);

    if (p != q)
    {
      segments.PushBack(p);
      segments.PushBack(q);
    }
  }

  // segments that meet belong together
  plDynamicArray<plUInt32> group;
  group.SetCountUninitialized(m_Points.GetCount());
  for (plUInt32 i = 0; i < group.GetCount(); ++i)
    group[i] = i;

  auto Find = [&](plUInt32 i)
  {
    while (group[i] != i)
      i = group[i] = group[group[i]];
    return i;
  };

  for (plUInt32 s = 0; s < segments.GetCount(); s += 2)
    group[Find(segments[s])] = Find(segments[s + 1]);

  plHashTable<plUInt32, plDynamicArray<plUInt32>> chains;
  for (plUInt32 s = 0; s < segments.GetCount(); s += 2)
  {
    plDynamicArray<plUInt32>& chain = chains[Find(segments[s])];
    chain.PushBack(segments[s]);
    chain.PushBack(segments[s + 1]);
  }

  const float fMinRadius = 0.0145f * body.GetScale();

  for (auto it = chains.GetIterator(); it.IsValid(); ++it)
  {
    Ring ring;
    const bool bClosed = MeasureRing(it.Value(), cut, ring);
    bClosed ? ++m_uiClosed : ++m_uiBroken;

    if (ring.m_fCoverage > 0.6f && ring.m_fMeanRadius > fMinRadius)
      m_Rings.PushBack(std::move(ring));
  }

  // a character of loose shells may have no single line around the limb: all of them together then make one
  if (m_Rings.IsEmpty() && !segments.IsEmpty())
  {
    Ring ring;
    MeasureRing(segments, cut, ring);
    ring.m_Loop.Clear();

    if (ring.m_fCoverage > 0.4f && ring.m_fMeanRadius > fMinRadius * 0.5f)
      m_Rings.PushBack(std::move(ring));
  }

  m_Rings.Sort([](const Ring& a, const Ring& b)
    { return a.m_fMeanRadius > b.m_fMeanRadius; });

  for (plUInt32 i = 0; i < m_Rings.GetCount(); ++i)
  {
    if (m_Rings[i].m_fMeanRadius >= m_Rings[0].m_fMeanRadius * 0.5f && (m_Rings[i].m_vCenter - m_Rings[0].m_vCenter).GetLength() < m_Rings[0].m_fMeanRadius)
      m_uiFleshRing = i;
  }
}

bool plGoreOutline::MeasureRing(plArrayPtr<const plUInt32> segments, const plGoreCut& cut, Ring& out_ring) const
{
  auto Flat = [&](plUInt32 uiPoint)
  {
    const plVec3 d = m_Points[uiPoint].m_vPosition - cut.m_vPoint;
    return plVec3(d.Dot(m_vU), d.Dot(m_vV), d.Dot(cut.m_vAxis));
  };

  plHashTable<plUInt32, plHybridArray<plUInt32, 2>> neighbours;
  for (plUInt32 s = 0; s < segments.GetCount(); s += 2)
  {
    auto Link = [&](plUInt32 a, plUInt32 b)
    {
      auto& list = neighbours[a];
      if (!list.Contains(b))
        list.PushBack(b);
    };
    Link(segments[s], segments[s + 1]);
    Link(segments[s + 1], segments[s]);
  }

  bool bClosed = true;
  plVec2 vCenter = plVec2::MakeZero();
  for (auto it = neighbours.GetIterator(); it.IsValid(); ++it)
  {
    bClosed &= it.Value().GetCount() == 2;
    vCenter += Flat(it.Key()).GetAsVec2();
  }
  vCenter /= float(neighbours.GetCount());
  out_ring.m_vCenter = vCenter;

  // the widest skin in each direction
  for (plUInt32 k = 0; k < Directions; ++k)
  {
    out_ring.m_Radius[k] = 0.0f;
    out_ring.m_Height[k] = 0.0f;
    out_ring.m_Point[k] = segments[0];
  }

  for (plUInt32 s = 0; s < segments.GetCount(); s += 2)
  {
    const plVec3 a = Flat(segments[s]), b = Flat(segments[s + 1]);
    for (plUInt32 uiStep = 0; uiStep <= 10; ++uiStep)
    {
      const float t = uiStep * 0.1f;
      const plVec3 p = plMath::Lerp(a, b, t);
      const plVec2 d = p.GetAsVec2() - vCenter;
      const float fRadius = d.GetLength();
      const plUInt32 k = plUInt32((::atan2f(d.y, d.x) / 6.2831853f + 0.5f) * Directions) % Directions;

      if (fRadius > out_ring.m_Radius[k])
      {
        out_ring.m_Radius[k] = fRadius;
        out_ring.m_Height[k] = p.z;
        out_ring.m_Point[k] = t < 0.5f ? segments[s] : segments[s + 1];
      }
    }
  }

  plUInt32 uiKnown = 0;
  float fSum = 0.0f;
  bool known[Directions];
  for (plUInt32 k = 0; k < Directions; ++k)
  {
    known[k] = out_ring.m_Radius[k] > 0.0f;
    uiKnown += known[k];
    fSum += out_ring.m_Radius[k];
  }

  if (uiKnown == 0)
    return false;

  out_ring.m_fCoverage = float(uiKnown) / Directions;
  out_ring.m_fMeanRadius = fSum / uiKnown;

  for (plUInt32 k = 0; k < Directions; ++k)
  {
    if (known[k])
      continue;

    plUInt32 uiBefore = 1, uiAfter = 1;
    while (!known[(k + Directions - uiBefore) % Directions])
      ++uiBefore;
    while (!known[(k + uiAfter) % Directions])
      ++uiAfter;

    const plUInt32 a = (k + Directions - uiBefore) % Directions, b = (k + uiAfter) % Directions;
    const float t = float(uiBefore) / float(uiBefore + uiAfter);

    out_ring.m_Radius[k] = plMath::Lerp(out_ring.m_Radius[a], out_ring.m_Radius[b], t);
    out_ring.m_Height[k] = plMath::Lerp(out_ring.m_Height[a], out_ring.m_Height[b], t);
    out_ring.m_Point[k] = out_ring.m_Point[a];
  }

  if (!bClosed)
    return false;

  // walk around the ring
  const plUInt32 uiStart = segments[0];
  plUInt32 uiPrevious = plInvalidIndex, uiCurrent = uiStart;
  float fDoubleArea = 0.0f, fTurned = 0.0f, fTurnedBack = 0.0f;

  do
  {
    out_ring.m_Loop.PushBack(uiCurrent);

    const auto& next = neighbours[uiCurrent];
    const plUInt32 uiNext = next[0] != uiPrevious ? next[0] : next[1];

    const plVec2 a = Flat(uiCurrent).GetAsVec2() - vCenter, b = Flat(uiNext).GetAsVec2() - vCenter;
    const float fCross = a.x * b.y - a.y * b.x;
    fDoubleArea += fCross;
    (fCross > 0.0f ? fTurned : fTurnedBack) += plMath::Abs(::atan2f(fCross, a.Dot(b)));

    uiPrevious = uiCurrent;
    uiCurrent = uiNext;
  } while (uiCurrent != uiStart && out_ring.m_Loop.GetCount() <= neighbours.GetCount());

  // a loop that folds back on itself around the centre would give a face that overlaps itself
  if (plMath::Min(fTurned, fTurnedBack) > 0.35f || uiCurrent != uiStart)
  {
    out_ring.m_Loop.Clear();
    return true;
  }

  if (fDoubleArea < 0.0f)
  {
    for (plUInt32 i = 0, j = out_ring.m_Loop.GetCount() - 1; i < j; ++i, --j)
      plMath::Swap(out_ring.m_Loop[i], out_ring.m_Loop[j]);
  }

  return true;
}

//////////////////////////////////////////////////////////////////////////

void plGoreCapBuilder::Build(const plGoreCut& cut, const plGoreOutline& outline, float fScale, bool bLimbSide, plDynamicArray<plGoreVertex>& ref_vertices, plDynamicArray<plGoreTriangle>& ref_triangles)
{
  const plGoreOutline::Ring* pFlesh = outline.GetFleshRing();
  if (pFlesh == nullptr)
    return;

  const plVec3 vNormal = bLimbSide ? -cut.m_vAxis : cut.m_vAxis;
  GoreCapWriter writer{cut, vNormal, bLimbSide, ref_vertices, ref_triangles};

  const plUInt32 uiFirstVertex = ref_vertices.GetCount();
  const plUInt32 uiFirstTriangle = ref_triangles.GetCount();

  const plVec3& u = outline.GetU();
  const plVec3& v = outline.GetV();
  const plArrayPtr<const plGoreVertex> points = outline.GetPoints();
  const float R = pFlesh->m_fMeanRadius;
  const plVec3 vCenter = cut.m_vPoint + u * pFlesh->m_vCenter.x + v * pFlesh->m_vCenter.y;

  // the outline itself where it is one clean loop, else its shape in equal angular steps
  auto Collect = [&](const plGoreOutline::Ring& ring, plDynamicArray<plGoreVertex>& out_rim)
  {
    if (!ring.m_Loop.IsEmpty())
    {
      for (plUInt32 uiPoint : ring.m_Loop)
        out_rim.PushBack(points[uiPoint]);
      return;
    }

    for (plUInt32 k = 0; k < plGoreOutline::Directions; ++k)
    {
      const float fAngle = ((k + 0.5f) / plGoreOutline::Directions - 0.5f) * 6.2831853f;
      plGoreVertex rim = points[ring.m_Point[k]];
      rim.m_vPosition = cut.m_vPoint + u * (ring.m_vCenter.x + ::cosf(fAngle) * ring.m_Radius[k]) + v * (ring.m_vCenter.y + ::sinf(fAngle) * ring.m_Radius[k]) + cut.m_vAxis * ring.m_Height[k];
      out_rim.PushBack(rim);
    }
  };

  /// A strip under the skin, seen only through cracks between the face and the skin.
  auto AddSkirt = [&](plArrayPtr<const plGoreVertex> rim, float fShrink, float fDepth, float fValue)
  {
    plHybridArray<plUInt32, 64> top, bottom;
    for (const plGoreVertex& p : rim)
    {
      top.PushBack(writer.AddVertex(p, p.m_vPosition, vNormal, fValue));
      bottom.PushBack(writer.AddVertex(p, plMath::Lerp(vCenter, p.m_vPosition, fShrink) - vNormal * fDepth, vNormal, fValue));
    }
    writer.Join(bottom, top, plGoreSurface::Flesh);
  };

  plDynamicArray<plGoreVertex> rim;
  Collect(*pFlesh, rim);

  if (!cut.m_bCap)
  {
    // clothes over a body in another mesh: a soaked hem that turns inward
    plHybridArray<plUInt32, 64> outer, inner;
    for (const plGoreVertex& p : rim)
    {
      outer.PushBack(writer.AddVertex(p, p.m_vPosition, vNormal, 0.35f));
      inner.PushBack(writer.AddVertex(p, plMath::Lerp(vCenter, p.m_vPosition, 0.86f) - vNormal * (0.010f * fScale), vNormal, 0.1f));
    }
    writer.Join(outer, inner, plGoreSurface::Flesh);
    writer.RecomputeNormals(uiFirstVertex, uiFirstTriangle);
    return;
  }

  // rings from the skin to the middle
  constexpr float rings[] = {1.0f, 0.93f, 0.80f, 0.62f, 0.42f, 0.26f, 0.0f};
  plHybridArray<plUInt32, 64> previous, row;

  for (float fRing : rings)
  {
    row.Clear();
    for (const plGoreVertex& p : rim)
    {
      plVec3 vPosition = plMath::Lerp(vCenter, p.m_vPosition, fRing);

      if (fRing < 1.0f)
      {
        const plVec3 vOffset(bLimbSide ? 3.1f : cut.m_fSeed, 0, 0);
        const float fTorn = plGoreMath::Noise(vPosition * (70.0f / fScale) + vOffset) * 0.16f + plGoreMath::Noise(vPosition * (190.0f / fScale)) * 0.07f;
        vPosition += vNormal * (R * (fTorn - ::sinf((1.0f - fRing) * 1.7f) * 0.10f));
      }

      row.PushBack(writer.AddVertex(p, vPosition, vNormal, fRing));
    }

    if (!previous.IsEmpty())
      writer.Join(previous, row, plGoreSurface::Flesh);
    previous = row;
  }

  AddSkirt(rim, 0.97f, 0.006f * fScale, 0.9f);

  // the gap between the body and clothes in the same mesh
  const plGoreOutline::Ring& outerRing = outline.GetRings()[0];
  if (&outerRing != pFlesh)
  {
    plHybridArray<plUInt32, 64> outer, inner;
    for (plUInt32 k = 0; k < plGoreOutline::Directions; ++k)
    {
      const float fAngle = ((k + 0.5f) / plGoreOutline::Directions - 0.5f) * 6.2831853f;
      auto Place = [&](const plGoreOutline::Ring& ring, float fShrink, float fDepth, float fValue)
      {
        const plVec3 p = cut.m_vPoint + u * (ring.m_vCenter.x + ::cosf(fAngle) * ring.m_Radius[k] * fShrink) + v * (ring.m_vCenter.y + ::sinf(fAngle) * ring.m_Radius[k] * fShrink) + cut.m_vAxis * ring.m_Height[k];
        return writer.AddVertex(points[ring.m_Point[k]], p - vNormal * fDepth, vNormal, fValue);
      };

      outer.PushBack(Place(outerRing, 0.985f, 0.004f * fScale, 0.35f));
      inner.PushBack(Place(*pFlesh, 1.0f, 0.006f * fScale, 0.1f));
    }
    writer.Join(outer, inner, plGoreSurface::Flesh);
  }

  // bone ends: a broken rim around softer marrow
  struct BoneRow
  {
    float m_fHeight;
    float m_fRadius;
    float m_fValue;
  };
  constexpr BoneRow rows[] = {{-0.35f, 1.0f, 1.0f}, {0.24f, 1.0f, 1.0f}, {0.27f, 0.72f, 1.0f}, {0.12f, 0.6f, 0.0f}, {0.10f, 0.0f, 0.0f}};
  constexpr plUInt32 uiSides = 12;

  const bool bPair = cut.m_uiBones == 2;
  const float fBoneRadius = R * (bPair ? 0.19f : 0.27f);

  for (plUInt32 uiBone = 0; uiBone < cut.m_uiBones; ++uiBone)
  {
    const plVec3 vBase = vCenter + (bPair ? u * (R * (uiBone == 0 ? -0.36f : 0.36f)) : plVec3::MakeZero());

    previous.Clear();
    for (plUInt32 uiRow = 0; uiRow < PL_ARRAY_SIZE(rows); ++uiRow)
    {
      row.Clear();
      for (plUInt32 i = 0; i < uiSides; ++i)
      {
        const float fAngle = i * (6.2831853f / uiSides);
        const float fJag = (uiRow == 1 || uiRow == 2) ? plGoreMath::Noise(plVec3(i * 1.7f, uiBone * 5.0f + (bLimbSide ? 9.0f : 0.0f), cut.m_fSeed + cut.m_uiJoint)) * R * 0.14f : 0.0f;
        const plVec3 vPosition = vBase + (u * ::cosf(fAngle) + v * ::sinf(fAngle)) * (fBoneRadius * rows[uiRow].m_fRadius) + vNormal * (rows[uiRow].m_fHeight * R + fJag);

        row.PushBack(writer.AddVertex(rim[0], vPosition, vNormal, rows[uiRow].m_fValue));
      }

      if (!previous.IsEmpty())
        writer.Join(previous, row, plGoreSurface::Bone);
      previous = row;
    }
  }

  writer.RecomputeNormals(uiFirstVertex, uiFirstTriangle);
}

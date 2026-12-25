#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Kernel/GoreMath.h>
#include <GorePlugin/Kernel/GoreSurfaceIndex.h>

namespace
{
  /// A cluster farther away than this many radii (squared) counts as one patch.
  constexpr float s_fGoreFarFactor = 5.0f;

  constexpr float s_fGoreCellsAcross = 42.0f;
  constexpr plInt32 s_iGoreLeavesPerGroup = 4;

  PL_ALWAYS_INLINE plUInt64 GoreCellKey(plInt32 x, plInt32 y, plInt32 z)
  {
    return plUInt64(plUInt32(x + 0x100000)) << 42 | plUInt64(plUInt32(y + 0x100000)) << 21 | plUInt64(plUInt32(z + 0x100000));
  }

  PL_ALWAYS_INLINE plInt32 GoreGroupCoordinate(plInt32 iCell)
  {
    return plInt32(plMath::Floor(float(iCell) / s_iGoreLeavesPerGroup));
  }

  /// Four pi times the winding number a far cluster adds.
  PL_ALWAYS_INLINE float GorePatchAngle(const plVec3& vToCenter, float fDistanceSqr, const plVec3& vAreaNormal)
  {
    return vAreaNormal.Dot(vToCenter) / (fDistanceSqr * plMath::Sqrt(fDistanceSqr));
  }
} // namespace

void plGoreSurfaceIndex::Build(plArrayPtr<const plVec3> positions, plArrayPtr<const plUInt32> indices, float fSize)
{
  m_Triangles.Clear();
  m_Leaves.Clear();
  m_Groups.Clear();

  const plUInt32 uiTriangles = indices.GetCount() / 3;
  if (uiTriangles == 0)
    return;

  struct Entry
  {
    PL_DECLARE_POD_TYPE();

    plUInt64 m_uiGroup;
    plUInt64 m_uiLeaf;
    plUInt32 m_uiTriangle;

    bool operator<(const Entry& o) const
    {
      if (m_uiGroup != o.m_uiGroup)
        return m_uiGroup < o.m_uiGroup;
      if (m_uiLeaf != o.m_uiLeaf)
        return m_uiLeaf < o.m_uiLeaf;
      return m_uiTriangle < o.m_uiTriangle;
    }
    bool operator==(const Entry& o) const { return m_uiTriangle == o.m_uiTriangle; }
  };

  const float fInvCell = s_fGoreCellsAcross / plMath::Max(fSize, 0.001f);

  plDynamicArray<Entry> entries;
  entries.SetCountUninitialized(uiTriangles);

  for (plUInt32 i = 0; i < uiTriangles; ++i)
  {
    const plVec3 vCenter = (positions[indices[i * 3]] + positions[indices[i * 3 + 1]] + positions[indices[i * 3 + 2]]) * (fInvCell / 3.0f);
    const plInt32 x = plInt32(plMath::Floor(vCenter.x)), y = plInt32(plMath::Floor(vCenter.y)), z = plInt32(plMath::Floor(vCenter.z));

    entries[i].m_uiLeaf = GoreCellKey(x, y, z);
    entries[i].m_uiGroup = GoreCellKey(GoreGroupCoordinate(x), GoreGroupCoordinate(y), GoreGroupCoordinate(z));
    entries[i].m_uiTriangle = i;
  }

  entries.Sort();

  m_Triangles.SetCountUninitialized(uiTriangles);
  for (plUInt32 i = 0; i < uiTriangles; ++i)
  {
    const plUInt32 t = entries[i].m_uiTriangle;
    for (plUInt32 c = 0; c < 3; ++c)
    {
      m_Triangles[i].m_vCorner[c] = positions[indices[t * 3 + c]];
    }
    m_Triangles[i].m_uiSource = t;
  }

  plUInt32 uiGroupFirstTriangle = 0;
  plUInt32 uiGroupFirstLeaf = 0;

  for (plUInt32 uiFirst = 0; uiFirst < uiTriangles;)
  {
    plUInt32 uiEnd = uiFirst + 1;
    while (uiEnd < uiTriangles && entries[uiEnd].m_uiLeaf == entries[uiFirst].m_uiLeaf)
      ++uiEnd;

    m_Leaves.PushBack(MakeCluster(uiFirst, uiEnd - uiFirst));

    if (uiEnd == uiTriangles || entries[uiEnd].m_uiGroup != entries[uiFirst].m_uiGroup)
    {
      Cluster group = MakeCluster(uiGroupFirstTriangle, uiEnd - uiGroupFirstTriangle);
      group.m_uiFirst = uiGroupFirstLeaf;
      group.m_uiCount = m_Leaves.GetCount() - uiGroupFirstLeaf;
      m_Groups.PushBack(group);

      uiGroupFirstTriangle = uiEnd;
      uiGroupFirstLeaf = m_Leaves.GetCount();
    }

    uiFirst = uiEnd;
  }
}

plGoreSurfaceIndex::Cluster plGoreSurfaceIndex::MakeCluster(plUInt32 uiFirstTriangle, plUInt32 uiTriangleCount) const
{
  float fArea = 0.0f;
  plVec3 vCenter = plVec3::MakeZero();
  plVec3 vAreaNormal = plVec3::MakeZero();

  const auto triangles = m_Triangles.GetArrayPtr().GetSubArray(uiFirstTriangle, uiTriangleCount);

  for (const Triangle& t : triangles)
  {
    const plVec3 vNormal = (t.m_vCorner[1] - t.m_vCorner[0]).CrossRH(t.m_vCorner[2] - t.m_vCorner[0]) * 0.5f;
    const float fTriangleArea = vNormal.GetLength() + 1e-12f;

    fArea += fTriangleArea;
    vAreaNormal += vNormal;
    vCenter += (t.m_vCorner[0] + t.m_vCorner[1] + t.m_vCorner[2]) * (fTriangleArea / 3.0f);
  }

  Cluster cluster;
  cluster.m_vCenter = vCenter / fArea;
  cluster.m_vAreaNormal = vAreaNormal;
  cluster.m_uiFirst = uiFirstTriangle;
  cluster.m_uiCount = uiTriangleCount;

  float fRadiusSqr = 0.0f;
  for (const Triangle& t : triangles)
  {
    for (const plVec3& vCorner : t.m_vCorner)
    {
      fRadiusSqr = plMath::Max(fRadiusSqr, (vCorner - cluster.m_vCenter).GetLengthSquared());
    }
  }

  cluster.m_fRadius = plMath::Sqrt(fRadiusSqr);
  return cluster;
}

float plGoreSurfaceIndex::GetWinding(const plVec3& p) const
{
  float fPatches = 0.0f;
  float fTriangles = 0.0f;

  for (const Cluster& group : m_Groups)
  {
    const plVec3 vToGroup = group.m_vCenter - p;
    const float fGroupSqr = vToGroup.GetLengthSquared();

    if (fGroupSqr > group.m_fRadius * group.m_fRadius * s_fGoreFarFactor)
    {
      fPatches += GorePatchAngle(vToGroup, fGroupSqr, group.m_vAreaNormal);
      continue;
    }

    for (plUInt32 uiLeaf = group.m_uiFirst; uiLeaf < group.m_uiFirst + group.m_uiCount; ++uiLeaf)
    {
      const Cluster& leaf = m_Leaves[uiLeaf];
      const plVec3 vToLeaf = leaf.m_vCenter - p;
      const float fLeafSqr = vToLeaf.GetLengthSquared();

      if (fLeafSqr > leaf.m_fRadius * leaf.m_fRadius * s_fGoreFarFactor)
      {
        fPatches += GorePatchAngle(vToLeaf, fLeafSqr, leaf.m_vAreaNormal);
        continue;
      }

      for (plUInt32 i = leaf.m_uiFirst; i < leaf.m_uiFirst + leaf.m_uiCount; ++i)
      {
        const Triangle& t = m_Triangles[i];
        const plVec3 a = t.m_vCorner[0] - p, b = t.m_vCorner[1] - p, c = t.m_vCorner[2] - p;
        const float la = a.GetLength(), lb = b.GetLength(), lc = c.GetLength();

        fTriangles += ::atan2f(a.Dot(b.CrossRH(c)), la * lb * lc + a.Dot(b) * lc + b.Dot(c) * la + c.Dot(a) * lb);
      }
    }
  }

  return (fPatches + 2.0f * fTriangles) * (1.0f / 12.566370614f);
}

float plGoreSurfaceIndex::GetDistance(const plVec3& p, float fMaxDistance) const
{
  float fBest = fMaxDistance;
  float fBestSqr = fMaxDistance * fMaxDistance;

  auto IsTooFar = [&](const Cluster& cluster)
  {
    const float fReach = fBest + cluster.m_fRadius;
    return (cluster.m_vCenter - p).GetLengthSquared() >= fReach * fReach;
  };

  for (const Cluster& group : m_Groups)
  {
    if (IsTooFar(group))
      continue;

    for (plUInt32 uiLeaf = group.m_uiFirst; uiLeaf < group.m_uiFirst + group.m_uiCount; ++uiLeaf)
    {
      const Cluster& leaf = m_Leaves[uiLeaf];
      if (IsTooFar(leaf))
        continue;

      for (plUInt32 i = leaf.m_uiFirst; i < leaf.m_uiFirst + leaf.m_uiCount; ++i)
      {
        const Triangle& t = m_Triangles[i];
        const float fDistanceSqr = plGoreMath::TriangleDistanceSquared(p, t.m_vCorner[0], t.m_vCorner[1], t.m_vCorner[2]);

        if (fDistanceSqr < fBestSqr)
        {
          fBestSqr = fDistanceSqr;
          fBest = plMath::Sqrt(fDistanceSqr);
        }
      }
    }
  }

  return fBest;
}

void plGoreSurfaceIndex::FindTriangles(const plBoundingBox& box, plDynamicArray<plUInt32>& out_triangles) const
{
  auto Touches = [&](const Cluster& cluster)
  {
    const plVec3 r(cluster.m_fRadius);
    return box.Overlaps(plBoundingBox::MakeFromMinMax(cluster.m_vCenter - r, cluster.m_vCenter + r));
  };

  for (const Cluster& group : m_Groups)
  {
    if (!Touches(group))
      continue;

    for (plUInt32 uiLeaf = group.m_uiFirst; uiLeaf < group.m_uiFirst + group.m_uiCount; ++uiLeaf)
    {
      const Cluster& leaf = m_Leaves[uiLeaf];
      if (!Touches(leaf))
        continue;

      for (plUInt32 i = leaf.m_uiFirst; i < leaf.m_uiFirst + leaf.m_uiCount; ++i)
      {
        const Triangle& t = m_Triangles[i];
        const plVec3 vMin = t.m_vCorner[0].CompMin(t.m_vCorner[1]).CompMin(t.m_vCorner[2]);
        const plVec3 vMax = t.m_vCorner[0].CompMax(t.m_vCorner[1]).CompMax(t.m_vCorner[2]);

        if (vMax.x >= box.m_vMin.x && vMax.y >= box.m_vMin.y && vMax.z >= box.m_vMin.z && vMin.x <= box.m_vMax.x && vMin.y <= box.m_vMax.y && vMin.z <= box.m_vMax.z)
        {
          out_triangles.PushBack(t.m_uiSource);
        }
      }
    }
  }
}

bool plGoreSurfaceIndex::Raycast(const plVec3& vOrigin, const plVec3& vDirection, float fMaxDistance, Hit& out_hit) const
{
  float fBest = fMaxDistance;
  bool bHit = false;

  auto Misses = [&](const Cluster& cluster)
  {
    const plVec3 vTo = cluster.m_vCenter - vOrigin;
    const float fAlong = vTo.Dot(vDirection);

    return fAlong < -cluster.m_fRadius || fAlong > fBest + cluster.m_fRadius || vTo.GetLengthSquared() - fAlong * fAlong > cluster.m_fRadius * cluster.m_fRadius;
  };

  for (const Cluster& group : m_Groups)
  {
    if (Misses(group))
      continue;

    for (plUInt32 uiLeaf = group.m_uiFirst; uiLeaf < group.m_uiFirst + group.m_uiCount; ++uiLeaf)
    {
      const Cluster& leaf = m_Leaves[uiLeaf];
      if (Misses(leaf))
        continue;

      for (plUInt32 i = leaf.m_uiFirst; i < leaf.m_uiFirst + leaf.m_uiCount; ++i)
      {
        const Triangle& t = m_Triangles[i];
        const plVec3 e1 = t.m_vCorner[1] - t.m_vCorner[0], e2 = t.m_vCorner[2] - t.m_vCorner[0];
        const plVec3 h = vDirection.CrossRH(e2);
        const float fDet = e1.Dot(h);

        if (plMath::Abs(fDet) < 1e-14f)
          continue;

        const plVec3 s = vOrigin - t.m_vCorner[0];
        const float u = s.Dot(h) / fDet;
        const plVec3 q = s.CrossRH(e1);
        const float v = vDirection.Dot(q) / fDet;
        const float d = e2.Dot(q) / fDet;

        if (u < 0.0f || v < 0.0f || u + v > 1.0f || d < 0.0f || d >= fBest)
          continue;

        fBest = d;
        bHit = true;
        out_hit.m_fDistance = d;
        out_hit.m_uiTriangle = t.m_uiSource;
        out_hit.m_vNormal = plGoreMath::SafeNormalized(e1.CrossRH(e2), -vDirection);
      }
    }
  }

  if (bHit)
    out_hit.m_vPosition = vOrigin + vDirection * out_hit.m_fDistance;

  return bHit;
}

plUInt64 plGoreSurfaceIndex::GetHeapMemoryUsage() const
{
  return m_Triangles.GetHeapMemoryUsage() + m_Leaves.GetHeapMemoryUsage() + m_Groups.GetHeapMemoryUsage();
}

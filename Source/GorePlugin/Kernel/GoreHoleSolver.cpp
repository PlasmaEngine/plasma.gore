#include <GorePlugin/GorePCH.h>

#include <Foundation/Containers/HashSet.h>
#include <GorePlugin/Kernel/GoreHoleSolver.h>
#include <GorePlugin/Kernel/GoreMath.h>

namespace
{
  constexpr plInt32 s_iGoreCellBias = 0x100000;

  struct GoreCell
  {
    PL_DECLARE_POD_TYPE();

    plInt32 x, y, z;

    PL_ALWAYS_INLINE plUInt64 GetKey() const
    {
      return plUInt64(plUInt32(x + s_iGoreCellBias)) << 42 | plUInt64(plUInt32(y + s_iGoreCellBias)) << 21 | plUInt64(plUInt32(z + s_iGoreCellBias));
    }

    PL_ALWAYS_INLINE GoreCell Offset(plInt32 dx, plInt32 dy, plInt32 dz) const { return {x + dx, y + dy, z + dz}; }

    static GoreCell FromPosition(const plVec3& p, float fInvSize)
    {
      return {plInt32(plMath::Floor(p.x * fInvSize)), plInt32(plMath::Floor(p.y * fInvSize)), plInt32(plMath::Floor(p.z * fInvSize))};
    }
  };

  /// The longest skin edge that still gives a hole of this size a smooth border.
  float GoreFineEdge(const plGoreShape& s)
  {
    return plMath::Min(s.m_fRadius * (s.IsSlash() ? 0.60f : 0.42f), 0.03f);
  }

  /// Order that depends on the hits alone, not on when they came.
  bool GoreShapeLess(const plGoreShape& a, const plGoreShape& b)
  {
    for (plUInt32 i = 0; i < 3; ++i)
    {
      if (a.m_vStart.GetData()[i] != b.m_vStart.GetData()[i])
        return a.m_vStart.GetData()[i] < b.m_vStart.GetData()[i];
    }
    if (a.m_fRadius != b.m_fRadius)
      return a.m_fRadius < b.m_fRadius;
    if (a.m_vEnd.x != b.m_vEnd.x)
      return a.m_vEnd.x < b.m_vEnd.x;
    if (a.m_vHalfLength.x != b.m_vHalfLength.x)
      return a.m_vHalfLength.x < b.m_vHalfLength.x;
    return a.m_uiId < b.m_uiId;
  }

  /// Builds one group of holes.
  class GoreHoleBuild
  {
  public:
    GoreHoleBuild(const plGoreBody& body, plArrayPtr<const plGoreShape> shapes, plGoreHoleGroup& ref_result)
      : m_Body(body)
      , m_Shapes(shapes)
      , m_Result(ref_result)
      , m_Vertices(ref_result.m_Vertices)
    {
    }

    void Run()
    {
      SortBones();
      ChooseDetail();
      ImportTriangles();
      RefineTriangles();
      CutSkin();

      if (m_Rim.IsEmpty() || m_WallShapes.IsEmpty())
        return;

      BuildWall();
      FindInsideWall();
      TrimWall();
      AddThinBones();
      CheckRim();
    }

  private:
    struct WorkTriangle
    {
      PL_DECLARE_POD_TYPE();

      plUInt32 m_uiIndex[3];
      plUInt32 m_uiSource;
      bool m_bNearHole; ///< may be refined because of its own size
      bool m_bChanged;
    };

    struct WallVertex
    {
      PL_DECLARE_POD_TYPE();

      plVec3 m_vPosition;
      plVec3 m_vNormal;
      float m_fInside; ///< distance to the skin, negative outside the body
      bool m_bBone;
    };

    // --- setup ---

    void SortBones()
    {
      plBoundingBox reach = plBoundingBox::MakeInvalid();
      for (const plGoreShape& s : m_Shapes)
      {
        reach.ExpandToInclude(plGoreField::GetReach(s));
        if (s.m_bWall)
          m_WallShapes.PushBack(s);
        if (s.m_bBreaksBone)
          m_BreakingShapes.PushBack(s);
      }

      // thick bones shape the hole, thin ones are tubes that run through it
      for (const plGoreInnerBone& bone : m_Body.GetInnerBones())
      {
        const plVec3 r(bone.m_fRadius);
        if (!reach.Overlaps(plBoundingBox::MakeFromMinMax(bone.m_vA.CompMin(bone.m_vB) - r, bone.m_vA.CompMax(bone.m_vB) + r)))
          continue;

        if (bone.m_fRadius < 0.03f * m_Body.GetScale())
          m_ThinBones.PushBack(bone);
        else
          m_ThickBones.PushBack(bone);
      }

      m_Field = plGoreField(m_Shapes, m_ThickBones);
      m_WallField = plGoreField(m_WallShapes, m_ThickBones);
    }

    void ChooseDetail()
    {
      float fArea = 0.0f;
      m_fCell = 0.012f;
      m_fFinestEdge = 0.03f;

      for (const plGoreShape& s : m_Shapes)
      {
        if (plGoreField::IsSwallowed(s, m_Shapes))
          continue;

        const float r = s.m_fRadius, l = 2.0f * s.m_vHalfLength.GetLength(), d = (s.m_vEnd - s.m_vStart).GetLength();
        fArea += 12.6f * r * r + 6.3f * r * (d + l) + 2.0f * d * l;

        m_fCell = plMath::Min(m_fCell, r * (s.IsSlash() ? 0.34f : 0.24f));
        m_fFinestEdge = plMath::Min(m_fFinestEdge, GoreFineEdge(s));
      }

      m_fCell = plMath::Max(m_fCell, plMath::Sqrt(fArea / plGoreHoleSolver::s_fCellBudget));
      m_fInvCell = 1.0f / m_fCell;
      m_vOrigin = m_Shapes[0].m_vStart;
    }

    // --- skin ---

    plUInt32 AddVertex(const plGoreVertex& vertex, plUInt32 uiWeld)
    {
      m_Vertices.PushBack(vertex);
      m_Welds.PushBack(uiWeld);
      m_Values.PushBack(m_Field.Evaluate(vertex.m_vPosition));
      return m_Vertices.GetCount() - 1;
    }

    plUInt32 Import(plUInt32 uiSourceVertex)
    {
      bool bExisted = false;
      plUInt32& uiIndex = m_Imported.FindOrAdd(uiSourceVertex, &bExisted);
      if (!bExisted)
        uiIndex = AddVertex(m_Body.MakeVertex(uiSourceVertex), m_Body.GetWeldId(uiSourceVertex));
      return uiIndex;
    }

    void ImportTriangles()
    {
      const auto& indices = m_Body.GetSource().m_Indices;
      const auto& positions = m_Body.GetSource().m_Positions;

      plHashSet<plUInt32> near;
      plDynamicArray<plUInt32> found;
      for (const plGoreShape& s : m_Shapes)
        m_Body.GetSurface().FindTriangles(plGoreField::GetReach(s), found);

      plDynamicArray<plUInt32> list;
      plBoundingBox box = plBoundingBox::MakeInvalid();

      for (plUInt32 t : found)
      {
        if (!m_Body.CanSplit(t) || near.Insert(t))
          continue;

        list.PushBack(t);
        for (plUInt32 k = 0; k < 3; ++k)
        {
          const plVec3& a = positions[indices[t * 3 + k]];
          box.ExpandToInclude(a);
          m_bRefine |= (a - positions[indices[t * 3 + (k + 1) % 3]]).GetLength() > m_fFinestEdge;
        }
      }

      // splitting an edge also splits the triangle on its other side
      if (m_bRefine && box.IsValid())
      {
        found.Clear();
        box.Grow(plVec3(1e-4f * m_Body.GetScale()));
        m_Body.GetSurface().FindTriangles(box, found);
        for (plUInt32 t : found)
        {
          if (m_Body.CanSplit(t) && !near.Contains(t))
            list.PushBack(t);
        }
      }

      list.Sort();
      m_uiNextWeld = m_Body.GetWeldCount();

      for (plUInt32 t : list)
        m_Work.PushBack({{Import(indices[t * 3]), Import(indices[t * 3 + 1]), Import(indices[t * 3 + 2])}, t, near.Contains(t), false});
    }

    float EdgeLength(plUInt32 a, plUInt32 b) const { return (m_Vertices[a].m_vPosition - m_Vertices[b].m_vPosition).GetLength(); }
    plUInt64 WeldKey(plUInt32 a, plUInt32 b) const { return plGoreMath::EdgeKey(m_Welds[a], m_Welds[b]); }

    bool IsTooCoarse(const plVec3& vCenter, float fLongestEdge) const
    {
      for (const plGoreShape& s : m_Shapes)
      {
        if (fLongestEdge > GoreFineEdge(s) && plGoreField::GetShapeDistance(vCenter, s) - s.m_fRadius * 0.25f <= fLongestEdge * 0.62f)
          return true;
      }
      return false;
    }

    plUInt32 GetMidpoint(plUInt32 a, plUInt32 b)
    {
      bool bExisted = false;
      plUInt32& uiIndex = m_Midpoints.FindOrAdd(plGoreMath::EdgeKey(a, b), &bExisted);
      if (bExisted)
        return uiIndex;

      bool bWeldExisted = false;
      plUInt32& uiWeld = m_MidpointWelds.FindOrAdd(WeldKey(a, b), &bWeldExisted);
      if (!bWeldExisted)
        uiWeld = m_uiNextWeld++;

      const plGoreVertex middle = plGoreMath::Mix(m_Vertices[plMath::Min(a, b)], m_Vertices[plMath::Max(a, b)], 0.5f);
      uiIndex = AddVertex(middle, uiWeld);
      return uiIndex;
    }

    /// Halves long edges near the holes until the border can follow the shape.
    void RefineTriangles()
    {
      plHashSet<plUInt64> marked;
      plDynamicArray<WorkTriangle> next;

      for (plUInt32 uiPass = 0; m_bRefine && uiPass < 14; ++uiPass)
      {
        marked.Clear();
        for (const WorkTriangle& t : m_Work)
        {
          if (!t.m_bNearHole)
            continue;

          const plUInt32* i = t.m_uiIndex;
          const float l[3] = {EdgeLength(i[0], i[1]), EdgeLength(i[1], i[2]), EdgeLength(i[2], i[0])};
          const plUInt32 uiLongest = l[0] >= l[1] && l[0] >= l[2] ? 0 : (l[1] >= l[2] ? 1 : 2);

          if (l[uiLongest] <= m_fFinestEdge)
            continue;

          const plVec3 vCenter = (m_Vertices[i[0]].m_vPosition + m_Vertices[i[1]].m_vPosition + m_Vertices[i[2]].m_vPosition) / 3.0f;
          if (IsTooCoarse(vCenter, l[uiLongest]))
            marked.Insert(WeldKey(i[uiLongest], i[(uiLongest + 1) % 3]));
        }

        if (marked.IsEmpty())
          return;

        next.Clear();
        for (const WorkTriangle& t : m_Work)
          SplitMarked(t, marked, next);
        m_Work.Swap(next);
      }
    }

    void SplitMarked(const WorkTriangle& t, const plHashSet<plUInt64>& marked, plDynamicArray<WorkTriangle>& out_triangles)
    {
      const plUInt32 a = t.m_uiIndex[0], b = t.m_uiIndex[1], c = t.m_uiIndex[2];
      const bool m[3] = {marked.Contains(WeldKey(a, b)), marked.Contains(WeldKey(b, c)), marked.Contains(WeldKey(c, a))};
      const plUInt32 uiCount = plUInt32(m[0]) + plUInt32(m[1]) + plUInt32(m[2]);

      if (uiCount == 0)
      {
        out_triangles.PushBack(t);
        return;
      }

      auto Add = [&](plUInt32 i0, plUInt32 i1, plUInt32 i2)
      { out_triangles.PushBack({{i0, i1, i2}, t.m_uiSource, t.m_bNearHole, true}); };

      if (uiCount == 3)
      {
        const plUInt32 ab = GetMidpoint(a, b), bc = GetMidpoint(b, c), ca = GetMidpoint(c, a);
        Add(a, ab, ca);
        Add(ab, b, bc);
        Add(ca, bc, c);
        Add(ab, bc, ca);
      }
      else if (uiCount == 1)
      {
        const plUInt32 k = m[0] ? 0 : (m[1] ? 1 : 2);
        const plUInt32 p = t.m_uiIndex[k], q = t.m_uiIndex[(k + 1) % 3], r = t.m_uiIndex[(k + 2) % 3];
        const plUInt32 pq = GetMidpoint(p, q);
        Add(p, pq, r);
        Add(pq, q, r);
      }
      else
      {
        const plUInt32 k = !m[0] ? 0 : (!m[1] ? 1 : 2);
        const plUInt32 p = t.m_uiIndex[k], q = t.m_uiIndex[(k + 1) % 3], r = t.m_uiIndex[(k + 2) % 3];
        const plUInt32 qr = GetMidpoint(q, r), rp = GetMidpoint(r, p);
        Add(r, rp, qr);
        Add(p, q, qr);
        Add(p, qr, rp);
      }
    }

    struct RimPoint
    {
      PL_DECLARE_POD_TYPE();

      plUInt32 m_uiVertex;
      plUInt32 m_uiRim;
    };

    /// The point on an edge where the hole's border lies.
    RimPoint GetRimPoint(plUInt32 a, plUInt32 b)
    {
      bool bExisted = false;
      RimPoint& point = m_RimPoints.FindOrAdd(plGoreMath::EdgeKey(a, b), &bExisted);
      if (bExisted)
        return point;

      if (a > b)
        plMath::Swap(a, b);

      const plVec3 vA = m_Vertices[a].m_vPosition, vB = m_Vertices[b].m_vPosition;
      float fLow = 0.0f, fHigh = 1.0f, fAtLow = m_Values[a], fAtHigh = m_Values[b], t = 0.0f;
      const bool bLowOutside = fAtLow > 0.0f;

      for (plUInt32 i = 0; i < 5; ++i)
      {
        t = fLow + (fHigh - fLow) * plMath::Clamp(fAtLow / (fAtLow - fAtHigh), 0.08f, 0.92f);
        const float fValue = m_Field.Evaluate(plMath::Lerp(vA, vB, t));

        if ((fValue > 0.0f) == bLowOutside)
        {
          fLow = t;
          fAtLow = fValue;
        }
        else
        {
          fHigh = t;
          fAtHigh = fValue;
        }

        if (plMath::Abs(fValue) < 1e-5f)
          break;
      }

      plGoreVertex vertex = plGoreMath::Mix(m_Vertices[a], m_Vertices[b], t);
      vertex.m_fValue = 0.0f;

      m_Vertices.PushBack(vertex);
      point.m_uiVertex = m_Vertices.GetCount() - 1;
      point.m_uiRim = m_Rim.GetCount();
      m_Rim.PushBack(vertex);
      return point;
    }

    void AddSkin(plUInt32 a, plUInt32 b, plUInt32 c, plUInt32 uiSourceTriangle)
    {
      plGoreTriangle& t = m_Result.m_Skin.ExpandAndGetRef();
      t.m_uiIndex[0] = plGoreIndex::Made(a);
      t.m_uiIndex[1] = plGoreIndex::Made(b);
      t.m_uiIndex[2] = plGoreIndex::Made(c);
      t.m_uiSourceTriangle = uiSourceTriangle;
      t.m_uiSubMesh = m_Body.GetSource().m_SubMeshes[uiSourceTriangle];
      t.m_uiSurface = 0;
      t.m_uiPadding = 0;
    }

    void CutSkin()
    {
      // triangles inside the soaked band are replaced as well: the band is drawn from them
      plHashSet<plUInt32> removed;
      for (const WorkTriangle& t : m_Work)
      {
        if (t.m_bChanged || plMath::Min(m_Values[t.m_uiIndex[0]], m_Values[t.m_uiIndex[1]], m_Values[t.m_uiIndex[2]]) < plGoreHoleSolver::s_fBand)
        {
          if (!removed.Insert(t.m_uiSource))
            m_Result.m_Removed.PushBack(t.m_uiSource);
        }
      }
      m_Result.m_Removed.Sort();

      const plUInt32 uiSkinVertices = m_Vertices.GetCount();
      for (plUInt32 v = 0; v < uiSkinVertices; ++v)
        m_Vertices[v].m_fValue = plMath::Saturate(m_Values[v] / plGoreHoleSolver::s_fBand);

      for (const WorkTriangle& t : m_Work)
      {
        if (!removed.Contains(t.m_uiSource))
          continue;

        const plUInt32* i = t.m_uiIndex;
        const bool s[3] = {m_Values[i[0]] > 0.0f, m_Values[i[1]] > 0.0f, m_Values[i[2]] > 0.0f};
        const plUInt32 uiOutside = plUInt32(s[0]) + plUInt32(s[1]) + plUInt32(s[2]);

        if (uiOutside == 0)
          continue;

        if (uiOutside == 3)
        {
          AddSkin(i[0], i[1], i[2], t.m_uiSource);
          continue;
        }

        const bool bLoneSide = uiOutside == 1;
        const plUInt32 l = s[0] == bLoneSide ? 0 : (s[1] == bLoneSide ? 1 : 2);
        const plUInt32 a = i[l], b = i[(l + 1) % 3], c = i[(l + 2) % 3];
        const RimPoint ab = GetRimPoint(a, b), ac = GetRimPoint(a, c);

        m_RimSegments.PushBack(plVec2U32(ab.m_uiRim, ac.m_uiRim));

        if (bLoneSide)
        {
          AddSkin(a, ab.m_uiVertex, ac.m_uiVertex, t.m_uiSource);
        }
        else
        {
          AddSkin(ab.m_uiVertex, b, c, t.m_uiSource);
          AddSkin(ab.m_uiVertex, c, ac.m_uiVertex, t.m_uiSource);
        }
      }
    }

    // --- wall ---

    float GetNode(const GoreCell& c)
    {
      bool bExisted = false;
      float& fValue = m_Nodes.FindOrAdd(c.GetKey(), &bExisted);
      if (!bExisted)
        fValue = m_WallField.Evaluate(plVec3(float(c.x), float(c.y), float(c.z)) * m_fCell);
      return fValue;
    }

    /// Finds cells on the surface by walking out from inside a hole.
    void SeedFrom(const plVec3& vOrigin, float fReach, plDynamicArray<GoreCell>& ref_open) const
    {
      for (plInt32 dx = -1; dx <= 1; ++dx)
      {
        for (plInt32 dy = -1; dy <= 1; ++dy)
        {
          for (plInt32 dz = -1; dz <= 1; ++dz)
          {
            if (dx == 0 && dy == 0 && dz == 0)
              continue;

            const plVec3 vDirection = plVec3(float(dx), float(dy), float(dz)).GetNormalized();
            float fBefore = m_WallField.Evaluate(vOrigin);

            for (float t = 0.0f; t < fReach;)
            {
              t += plMath::Max(m_fCell * 0.8f, plMath::Abs(fBefore) * 0.5f);
              const plVec3 p = vOrigin + vDirection * t;
              const float fHere = m_WallField.Evaluate(p);

              if ((fHere < 0.0f) != (fBefore < 0.0f))
              {
                const GoreCell c = GoreCell::FromPosition(p, m_fInvCell);
                for (plInt32 n = 0; n < 27; ++n)
                  ref_open.PushBack(c.Offset(n % 3 - 1, n / 3 % 3 - 1, n / 9 - 1));
              }
              fBefore = fHere;
            }
          }
        }
      }
    }

    /// The surface of the removed volume: one vertex per cell it passes through, found by following it from cell to cell.
    void BuildWall()
    {
      constexpr plUInt8 edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};

      plDynamicArray<GoreCell> open;
      for (const plGoreShape& s : m_WallShapes)
      {
        const float fReach = s.m_fRadius * 1.6f + (s.m_vEnd - s.m_vStart).GetLength();
        const plUInt32 uiSeeds = s.IsSlash() ? 5 : 1;

        for (plUInt32 i = 0; i < uiSeeds; ++i)
        {
          const plVec3 vAlong = s.m_vHalfLength * (uiSeeds > 1 ? -0.85f + i * 0.425f : 0.0f);
          SeedFrom(s.m_vStart + vAlong, fReach, open);
          SeedFrom(s.m_vEnd + vAlong, fReach, open);
        }
      }
      for (const plGoreInnerBone& bone : m_ThickBones)
        SeedFrom(plMath::Lerp(bone.m_vA, bone.m_vB, 0.5f), bone.m_fRadius * 2.0f + (bone.m_vB - bone.m_vA).GetLength(), open);

      plHashSet<plUInt64> visited;
      plDynamicArray<GoreCell> list;

      while (!open.IsEmpty())
      {
        const GoreCell cell = open.PeekBack();
        open.PopBack();
        if (visited.Insert(cell.GetKey()))
          continue;

        float g[8];
        plUInt32 uiRemoved = 0;
        for (plUInt32 i = 0; i < 8; ++i)
        {
          g[i] = GetNode(cell.Offset(i & 1, (i >> 1) & 1, (i >> 2) & 1));
          uiRemoved += g[i] < 0.0f;
        }

        if (uiRemoved == 0 || uiRemoved == 8)
          continue;

        plVec3 vSum = plVec3::MakeZero();
        plUInt32 uiCrossings = 0;
        for (const auto& edge : edges)
        {
          const float g0 = g[edge[0]], g1 = g[edge[1]];
          if ((g0 < 0.0f) == (g1 < 0.0f))
            continue;

          const plVec3 c0(float(edge[0] & 1), float((edge[0] >> 1) & 1), float((edge[0] >> 2) & 1));
          const plVec3 c1(float(edge[1] & 1), float((edge[1] >> 1) & 1), float((edge[1] >> 2) & 1));
          vSum += plMath::Lerp(c0, c1, g0 / (g0 - g1));
          ++uiCrossings;
        }

        m_WallCells.Insert(cell.GetKey(), m_Wall.GetCount());
        list.PushBack(cell);
        AddWallVertex((plVec3(float(cell.x), float(cell.y), float(cell.z)) + vSum / float(uiCrossings)) * m_fCell);

        // go on through every side the surface passes through
        for (plUInt32 uiAxis = 0; uiAxis < 3; ++uiAxis)
        {
          for (plUInt32 uiSide = 0; uiSide < 2; ++uiSide)
          {
            plUInt32 uiCount = 0;
            for (plUInt32 i = 0; i < 8; ++i)
              uiCount += ((i >> uiAxis) & 1) == uiSide && g[i] < 0.0f;

            if (uiCount > 0 && uiCount < 4)
            {
              const plInt32 d = uiSide ? 1 : -1;
              open.PushBack(cell.Offset(uiAxis == 0 ? d : 0, uiAxis == 1 ? d : 0, uiAxis == 2 ? d : 0));
            }
          }
        }
      }

      for (const GoreCell& cell : list)
        AddWallQuads(cell);
    }

    void AddWallVertex(plVec3 p)
    {
      const float e = m_fCell * 0.35f;
      const plVec3 vGradient(
        m_WallField.Evaluate(p - plVec3(e, 0, 0)) - m_WallField.Evaluate(p + plVec3(e, 0, 0)),
        m_WallField.Evaluate(p - plVec3(0, e, 0)) - m_WallField.Evaluate(p + plVec3(0, e, 0)),
        m_WallField.Evaluate(p - plVec3(0, 0, e)) - m_WallField.Evaluate(p + plVec3(0, 0, e)));

      const plVec3 vNormal = plGoreMath::SafeNormalized(vGradient, plVec3(0, 0, 1));
      p += vNormal * plMath::Clamp(m_WallField.Evaluate(p), -m_fCell * 0.5f, m_fCell * 0.5f);

      m_Wall.PushBack({p, vNormal, 0.0f, false});
    }

    void AddWallQuads(const GoreCell& cell)
    {
      const bool bRemoved = GetNode(cell) < 0.0f;

      for (plUInt32 uiAxis = 0; uiAxis < 3; ++uiAxis)
      {
        plInt32 axis[3] = {0, 0, 0}, u[3] = {0, 0, 0}, v[3] = {0, 0, 0};
        axis[uiAxis] = 1;
        u[(uiAxis + 1) % 3] = -1;
        v[(uiAxis + 2) % 3] = -1;

        if ((GetNode(cell.Offset(axis[0], axis[1], axis[2])) < 0.0f) == bRemoved)
          continue;

        plUInt32 a, b, c, d;
        if (!m_WallCells.TryGetValue(cell.GetKey(), a) || !m_WallCells.TryGetValue(cell.Offset(u[0], u[1], u[2]).GetKey(), b) ||
            !m_WallCells.TryGetValue(cell.Offset(u[0] + v[0], u[1] + v[1], u[2] + v[2]).GetKey(), c) || !m_WallCells.TryGetValue(cell.Offset(v[0], v[1], v[2]).GetKey(), d))
          continue;

        if (!bRemoved)
        {
          m_WallTriangles.PushBack(plVec3U32(a, b, c));
          m_WallTriangles.PushBack(plVec3U32(a, c, d));
        }
        else
        {
          m_WallTriangles.PushBack(plVec3U32(a, c, b));
          m_WallTriangles.PushBack(plVec3U32(a, d, c));
        }
      }
    }

    void FindInsideWall()
    {
      const float fReach = plMath::Max(3.0f * m_fCell, 0.035f);

      for (WallVertex& w : m_Wall)
      {
        const float fDistance = m_Body.GetSurface().GetDistance(w.m_vPosition, fReach);
        w.m_fInside = m_Body.GetSurface().IsInside(w.m_vPosition) ? fDistance : -fDistance;
        w.m_bBone = !m_ThickBones.IsEmpty() && plGoreField::GetBoneDistance(w.m_vPosition, m_ThickBones) < m_fCell * 0.35f;
      }

      const plUInt32 uiStep = plMath::Max(1u, m_Rim.GetCount() / 70u);
      for (plUInt32 i = 0; i < m_Rim.GetCount(); i += uiStep)
        m_RimSamples.PushBack(m_Rim[i]);
    }

    /// A vertex that moves with the skin around the hole.
    plGoreVertex MakeInnerVertex(const plVec3& vPosition, const plVec3& vNormal, float fValue) const
    {
      plUInt16 bones[24];
      float weights[24];
      plUInt32 uiBones = 0;

      const plGoreVertex* pNearest = &m_RimSamples[0];
      float fNearest = plMath::MaxValue<float>();

      for (const plGoreVertex& rim : m_RimSamples)
      {
        const float fDistanceSqr = (vPosition - rim.m_vPosition).GetLengthSquared();
        const float fPull = 1.0f / (fDistanceSqr * plMath::Sqrt(fDistanceSqr) + 1e-9f);

        if (fDistanceSqr < fNearest)
        {
          fNearest = fDistanceSqr;
          pNearest = &rim;
        }

        for (plUInt32 k = 0; k < 4; ++k)
        {
          if (rim.m_fBoneWeight[k] <= 0.0f)
            continue;

          plUInt32 i = 0;
          while (i < uiBones && bones[i] != rim.m_uiBone[k])
            ++i;

          if (i == uiBones)
          {
            if (uiBones == PL_ARRAY_SIZE(bones))
              continue;
            bones[uiBones] = rim.m_uiBone[k];
            weights[uiBones++] = 0.0f;
          }
          weights[i] += rim.m_fBoneWeight[k] * fPull;
        }
      }

      plGoreVertex vertex = *pNearest;
      vertex.m_vPosition = vPosition;
      vertex.m_vNormal = vNormal;
      vertex.m_vLocal = vPosition - m_vOrigin;
      vertex.m_fValue = fValue;

      float fSum = 0.0f;
      for (plUInt32 k = 0; k < 4; ++k)
      {
        plUInt32 uiBest = plInvalidIndex;
        for (plUInt32 i = 0; i < uiBones; ++i)
        {
          if (weights[i] > 0.0f && (uiBest == plInvalidIndex || weights[i] > weights[uiBest]))
            uiBest = i;
        }

        vertex.m_uiBone[k] = uiBest != plInvalidIndex ? bones[uiBest] : vertex.m_uiBone[0];
        vertex.m_fBoneWeight[k] = uiBest != plInvalidIndex ? weights[uiBest] : 0.0f;
        fSum += vertex.m_fBoneWeight[k];
        if (uiBest != plInvalidIndex)
          weights[uiBest] = 0.0f;
      }

      for (float& fWeight : vertex.m_fBoneWeight)
        fWeight /= fSum;

      return vertex;
    }

    static float GetFleshValue(const WallVertex& w, float fScale) { return plMath::Max(0.04f, 1.0f - plMath::Max(0.0f, w.m_fInside) * (30.0f / fScale)); }

    plUInt32 PutWallVertex(plUInt32 uiWall, bool bBone)
    {
      bool bExisted = false;
      plUInt32& uiIndex = m_PlacedWall.FindOrAdd(uiWall * 2 + (bBone ? 1 : 0), &bExisted);
      if (!bExisted)
      {
        const WallVertex& w = m_Wall[uiWall];
        m_Vertices.PushBack(MakeInnerVertex(w.m_vPosition, w.m_vNormal, bBone ? 1.0f : GetFleshValue(w, m_Body.GetScale())));
        uiIndex = m_Vertices.GetCount() - 1;
      }
      return uiIndex;
    }

    void AddFlesh(plUInt32 a, plUInt32 b, plUInt32 c, plGoreSurface::Enum surface)
    {
      plGoreTriangle& t = m_Result.m_Flesh.ExpandAndGetRef();
      t.m_uiIndex[0] = plGoreIndex::Made(a);
      t.m_uiIndex[1] = plGoreIndex::Made(b);
      t.m_uiIndex[2] = plGoreIndex::Made(c);
      t.m_uiSourceTriangle = plInvalidIndex;
      t.m_uiSubMesh = plGoreTriangle::NoSubMesh;
      t.m_uiSurface = surface;
      t.m_uiPadding = 0;
    }

    void BuildRimGrid()
    {
      const float fInvGrid = 1.0f / (2.4f * m_fCell);
      for (plUInt32 s = 0; s < m_RimSegments.GetCount(); ++s)
      {
        const plVec3& a = m_Rim[m_RimSegments[s].x].m_vPosition;
        const plVec3& b = m_Rim[m_RimSegments[s].y].m_vPosition;
        const GoreCell lo = GoreCell::FromPosition(a.CompMin(b), fInvGrid), hi = GoreCell::FromPosition(a.CompMax(b), fInvGrid);

        for (plInt32 z = lo.z; z <= hi.z; ++z)
          for (plInt32 y = lo.y; y <= hi.y; ++y)
            for (plInt32 x = lo.x; x <= hi.x; ++x)
              m_RimGrid[GoreCell{x, y, z}.GetKey()].PushBack(s);
      }
    }

    /// Moves a point of the wall's border onto the skin's edge when that is close.
    void SnapToRim(plGoreVertex& ref_vertex) const
    {
      const GoreCell c = GoreCell::FromPosition(ref_vertex.m_vPosition, 1.0f / (2.4f * m_fCell));
      float fBest = 2.2f * m_fCell;
      plVec3 vBest = plVec3::MakeZero();
      const plGoreVertex* pBest = nullptr;

      for (plInt32 n = 0; n < 27; ++n)
      {
        const plHybridArray<plUInt32, 4>* pSegments = nullptr;
        if (!m_RimGrid.TryGetValue(c.Offset(n % 3 - 1, n / 3 % 3 - 1, n / 9 - 1).GetKey(), pSegments))
          continue;

        for (plUInt32 s : *pSegments)
        {
          const plGoreVertex& a = m_Rim[m_RimSegments[s].x];
          const plGoreVertex& b = m_Rim[m_RimSegments[s].y];
          const plVec3 ab = b.m_vPosition - a.m_vPosition;
          const float fLengthSqr = ab.GetLengthSquared();
          const float t = fLengthSqr < 1e-14f ? 0.0f : plMath::Saturate((ref_vertex.m_vPosition - a.m_vPosition).Dot(ab) / fLengthSqr);
          const plVec3 p = a.m_vPosition + ab * t;
          const float fDistance = (ref_vertex.m_vPosition - p).GetLength();

          if (fDistance < fBest)
          {
            fBest = fDistance;
            vBest = p;
            pBest = t < 0.5f ? &a : &b;
          }
        }
      }

      if (pBest == nullptr)
        return;

      ref_vertex.m_vPosition = vBest;
      plMemoryUtils::Copy(ref_vertex.m_uiSource, pBest->m_uiSource, 3);
      plMemoryUtils::Copy(ref_vertex.m_fSourceWeight, pBest->m_fSourceWeight, 3);
      plMemoryUtils::Copy(ref_vertex.m_uiBone, pBest->m_uiBone, 4);
      plMemoryUtils::Copy(ref_vertex.m_fBoneWeight, pBest->m_fBoneWeight, 4);
    }

    plUInt32 GetBorderVertex(plUInt32 a, plUInt32 b)
    {
      bool bExisted = false;
      plUInt32& uiIndex = m_Border.FindOrAdd(plGoreMath::EdgeKey(a, b), &bExisted);
      if (bExisted)
        return uiIndex;

      const WallVertex& wa = m_Wall[plMath::Min(a, b)];
      const WallVertex& wb = m_Wall[plMath::Max(a, b)];
      const float t = wa.m_fInside / (wa.m_fInside - wb.m_fInside);

      plGoreVertex vertex = MakeInnerVertex(plMath::Lerp(wa.m_vPosition, wb.m_vPosition, t), plGoreMath::SafeNormalized(plMath::Lerp(wa.m_vNormal, wb.m_vNormal, t), wa.m_vNormal), 1.0f);
      SnapToRim(vertex);

      m_Vertices.PushBack(vertex);
      uiIndex = m_Vertices.GetCount() - 1;
      return uiIndex;
    }

    /// Keeps the part of the wall that lies inside the body and joins it to the skin's edge.
    void TrimWall()
    {
      BuildRimGrid();

      for (const plVec3U32& triangle : m_WallTriangles)
      {
        const plUInt32 i[3] = {triangle.x, triangle.y, triangle.z};
        const bool s[3] = {m_Wall[i[0]].m_fInside > 0.0f, m_Wall[i[1]].m_fInside > 0.0f, m_Wall[i[2]].m_fInside > 0.0f};
        const plUInt32 uiInside = plUInt32(s[0]) + plUInt32(s[1]) + plUInt32(s[2]);
        if (uiInside == 0)
          continue;

        const plUInt32 uiBone = plUInt32(m_Wall[i[0]].m_bBone) + plUInt32(m_Wall[i[1]].m_bBone) + plUInt32(m_Wall[i[2]].m_bBone);
        const bool bBone = uiBone >= 2;
        const plGoreSurface::Enum surface = bBone ? plGoreSurface::Bone : plGoreSurface::Flesh;
        m_uiInsideTriangles++;

        if (uiInside == 3)
        {
          AddFlesh(PutWallVertex(i[0], bBone), PutWallVertex(i[1], bBone), PutWallVertex(i[2], bBone), surface);
          continue;
        }

        const bool bLoneSide = uiInside == 1;
        const plUInt32 l = s[0] == bLoneSide ? 0 : (s[1] == bLoneSide ? 1 : 2);
        const plUInt32 a = i[l], b = i[(l + 1) % 3], c = i[(l + 2) % 3];
        const plUInt32 ab = GetBorderVertex(a, b), ac = GetBorderVertex(a, c);

        if (bLoneSide)
        {
          AddFlesh(PutWallVertex(a, bBone), ab, ac, surface);
        }
        else
        {
          AddFlesh(ab, PutWallVertex(b, bBone), PutWallVertex(c, bBone), surface);
          AddFlesh(ab, PutWallVertex(c, bBone), ac, surface);
        }
      }
    }

    // --- bones ---

    /// Thin bones run through the hole as tubes. The flesh hides what is still buried, and a strong hit breaks them.
    void AddThinBones()
    {
      if (m_uiInsideTriangles == 0)
        return;

      const plGoreField hole(m_WallShapes, {});
      const plGoreField breaking(m_BreakingShapes, {});

      for (const plGoreInnerBone& bone : m_ThinBones)
        AddTube(bone, hole, breaking);
    }

    void AddTube(const plGoreInnerBone& bone, const plGoreField& hole, const plGoreField& breaking)
    {
      const plVec3 vLength = bone.m_vB - bone.m_vA;
      const float fLength = vLength.GetLength();
      if (fLength < 1e-4f)
        return;

      const plVec3 vAxis = vLength / fLength;
      plVec3 u, v;
      plGoreMath::MakeBasis(vAxis, u, v);

      const float fScale = m_Body.GetScale();
      const plUInt32 uiRings = plMath::Max(2, plInt32(fLength / (0.009f * fScale) + 0.5f));
      const plUInt32 uiSides = bone.m_fRadius > 0.009f * fScale ? 12 : 8;

      plHybridArray<bool, 64> seen, broken;
      for (plUInt32 i = 0; i <= uiRings; ++i)
      {
        const plVec3 c = plMath::Lerp(bone.m_vA, bone.m_vB, float(i) / uiRings);
        seen.PushBack(hole.Evaluate(c) < bone.m_fRadius * 1.6f);
        broken.PushBack(!breaking.IsEmpty() && breaking.Evaluate(c) < 0.0f);
      }

      auto AddRing = [&](const plVec3& c, float fRadius, float fJag)
      {
        const plUInt32 uiFirst = m_Vertices.GetCount();
        const plGoreVertex center = MakeInnerVertex(c, vAxis, 1.0f);

        for (plUInt32 k = 0; k < uiSides; ++k)
        {
          const float fAngle = k * (6.2831853f / uiSides);
          plGoreVertex vertex = center;
          vertex.m_vNormal = u * ::cosf(fAngle) + v * ::sinf(fAngle);
          vertex.m_vPosition = c + vertex.m_vNormal * fRadius + vAxis * (fJag * plGoreMath::Noise(plVec3(k * 1.7f, c.z * 90.0f, 3.0f)) * bone.m_fRadius);
          vertex.m_vLocal = vertex.m_vPosition - m_vOrigin;
          m_Vertices.PushBack(vertex);
        }
        return uiFirst;
      };

      auto CloseEnd = [&](plUInt32 uiRing, const plVec3& c, float fDirection)
      {
        const plUInt32 uiMiddle = m_Vertices.GetCount();
        m_Vertices.PushBack(MakeInnerVertex(c - vAxis * (fDirection * bone.m_fRadius * 0.5f), vAxis * fDirection, 0.0f));

        for (plUInt32 k = 0; k < uiSides; ++k)
        {
          const plUInt32 a = uiRing + k, b = uiRing + (k + 1) % uiSides;
          if (fDirection > 0.0f)
            AddFlesh(a, b, uiMiddle, plGoreSurface::Bone);
          else
            AddFlesh(b, a, uiMiddle, plGoreSurface::Bone);
        }
      };

      plUInt32 uiPrevious = plInvalidIndex;
      plVec3 vPrevious = bone.m_vA;

      for (plUInt32 i = 0; i <= uiRings; ++i)
      {
        const plVec3 c = plMath::Lerp(bone.m_vA, bone.m_vB, float(i) / uiRings);
        const bool bNearHole = seen[i] || (i > 0 && seen[i - 1]) || (i < uiRings && seen[i + 1]);

        if (broken[i] || !bNearHole)
        {
          if (uiPrevious != plInvalidIndex && broken[i])
            CloseEnd(uiPrevious, vPrevious, 1.0f);
          uiPrevious = plInvalidIndex;
          continue;
        }

        const bool bBrokenBefore = i > 0 && broken[i - 1];
        const bool bBrokenAfter = i < uiRings && broken[i + 1];
        const plUInt32 uiRing = AddRing(c, bone.m_fRadius * (1.0f + 0.10f * plGoreMath::Noise(plVec3(i * 0.7f, bone.m_vA.x * 40.0f, 1.0f))), bBrokenBefore || bBrokenAfter ? 0.9f : 0.0f);

        if (uiPrevious == plInvalidIndex)
        {
          if (bBrokenBefore)
            CloseEnd(uiRing, c, -1.0f);
        }
        else
        {
          for (plUInt32 k = 0; k < uiSides; ++k)
          {
            const plUInt32 j = (k + 1) % uiSides;
            AddFlesh(uiPrevious + k, uiPrevious + j, uiRing + k, plGoreSurface::Bone);
            AddFlesh(uiPrevious + j, uiRing + j, uiRing + k, plGoreSurface::Bone);
          }
        }

        uiPrevious = uiRing;
        vPrevious = c;
      }
    }

    void CheckRim()
    {
      m_Result.m_uiRimPoints = m_Rim.GetCount();

      for (const plGoreVertex& rim : m_Rim)
      {
        float fNearest = plMath::MaxValue<float>();
        for (auto it = m_Border.GetIterator(); it.IsValid(); ++it)
          fNearest = plMath::Min(fNearest, (m_Vertices[it.Value()].m_vPosition - rim.m_vPosition).GetLengthSquared());

        if (fNearest > plMath::Square(m_fCell * 1.6f))
          ++m_Result.m_uiOpenRimPoints;
      }
    }

    const plGoreBody& m_Body;
    plArrayPtr<const plGoreShape> m_Shapes;
    plGoreHoleGroup& m_Result;
    plDynamicArray<plGoreVertex>& m_Vertices;

    plHybridArray<plGoreShape, 8> m_WallShapes;
    plHybridArray<plGoreShape, 8> m_BreakingShapes;
    plHybridArray<plGoreInnerBone, 8> m_ThickBones;
    plHybridArray<plGoreInnerBone, 32> m_ThinBones;
    plGoreField m_Field;
    plGoreField m_WallField;
    plVec3 m_vOrigin;
    float m_fCell = 0.0f;
    float m_fInvCell = 0.0f;
    float m_fFinestEdge = 0.0f;
    bool m_bRefine = false;

    plDynamicArray<plUInt32> m_Welds;
    plDynamicArray<float> m_Values;
    plHashTable<plUInt32, plUInt32> m_Imported;
    plHashTable<plUInt64, plUInt32> m_Midpoints;
    plHashTable<plUInt64, plUInt32> m_MidpointWelds;
    plUInt32 m_uiNextWeld = 0;
    plDynamicArray<WorkTriangle> m_Work;

    plHashTable<plUInt64, RimPoint> m_RimPoints;
    plDynamicArray<plGoreVertex> m_Rim;
    plDynamicArray<plVec2U32> m_RimSegments;
    plHashTable<plUInt64, plHybridArray<plUInt32, 4>> m_RimGrid;
    plDynamicArray<plGoreVertex> m_RimSamples;

    plHashTable<plUInt64, float> m_Nodes;
    plHashTable<plUInt64, plUInt32> m_WallCells;
    plDynamicArray<WallVertex> m_Wall;
    plDynamicArray<plVec3U32> m_WallTriangles;
    plHashTable<plUInt32, plUInt32> m_PlacedWall;
    plHashTable<plUInt64, plUInt32> m_Border;
    plUInt32 m_uiInsideTriangles = 0;
  };
} // namespace

plSharedPtr<plGoreHoleGroup> plGoreHoleSolver::SolveGroup(const plGoreBody& body, plArrayPtr<const plGoreShape> shapes)
{
  plSharedPtr<plGoreHoleGroup> pGroup = PL_DEFAULT_NEW(plGoreHoleGroup);

  for (const plGoreShape& s : shapes)
    pGroup->m_ShapeIds.PushBack(s.m_uiId);
  pGroup->m_ShapeIds.Sort();

  GoreHoleBuild build(body, shapes, *pGroup);
  build.Run();
  return pGroup;
}

void plGoreHoleSolver::Solve(const plGoreBody& body, plArrayPtr<const plGoreShape> shapes, plDynamicArray<plGoreHoleGroupPtr>& inout_groups)
{
  plDynamicArray<plGoreHoleGroupPtr> known;
  known.Swap(inout_groups);

  plHybridArray<plGoreShape, 16> sorted;
  sorted = shapes;
  sorted.Sort([](const plGoreShape& a, const plGoreShape& b)
    { return GoreShapeLess(a, b); });

  plHybridArray<plUInt32, 16> group;
  for (plUInt32 i = 0; i < sorted.GetCount(); ++i)
    group.PushBack(i);

  auto Find = [&](plUInt32 i)
  {
    while (group[i] != i)
      i = group[i];
    return i;
  };

  // hits that reach the same triangle belong together
  {
    plHashTable<plUInt32, plUInt32> shapeOfTriangle;
    plDynamicArray<plUInt32> triangles;
    for (plUInt32 i = 0; i < sorted.GetCount(); ++i)
    {
      triangles.Clear();
      body.GetSurface().FindTriangles(plGoreField::GetReach(sorted[i]), triangles);
      for (plUInt32 t : triangles)
      {
        bool bExisted = false;
        plUInt32& uiShape = shapeOfTriangle.FindOrAdd(t, &bExisted);
        if (bExisted)
          group[Find(i)] = Find(uiShape);
        else
          uiShape = i;
      }
    }
  }

  // Refining long triangles can make two groups replace the same one. Those are joined and solved again.
  while (true)
  {
    inout_groups.Clear();
    plHybridArray<plUInt32, 16> rootOfGroup;

    for (plUInt32 uiRoot = 0; uiRoot < sorted.GetCount(); ++uiRoot)
    {
      if (Find(uiRoot) != uiRoot)
        continue;

      plHybridArray<plGoreShape, 16> members;
      plHybridArray<plUInt32, 16> ids;
      for (plUInt32 i = 0; i < sorted.GetCount(); ++i)
      {
        if (Find(i) == uiRoot)
        {
          members.PushBack(sorted[i]);
          ids.PushBack(sorted[i].m_uiId);
        }
      }
      ids.Sort();

      plGoreHoleGroupPtr pGroup;
      for (const plGoreHoleGroupPtr& pKnown : known)
      {
        if (pKnown->m_ShapeIds == ids)
          pGroup = pKnown;
      }

      if (pGroup == nullptr)
      {
        pGroup = SolveGroup(body, members);
        known.PushBack(pGroup);
      }

      inout_groups.PushBack(pGroup);
      rootOfGroup.PushBack(uiRoot);
    }

    bool bJoined = false;
    plHashTable<plUInt32, plUInt32> groupOfTriangle;
    for (plUInt32 g = 0; g < inout_groups.GetCount(); ++g)
    {
      for (plUInt32 t : inout_groups[g]->m_Removed)
      {
        bool bExisted = false;
        plUInt32& uiGroup = groupOfTriangle.FindOrAdd(t, &bExisted);
        if (!bExisted)
        {
          uiGroup = g;
        }
        else if (uiGroup != g)
        {
          const plUInt32 a = Find(rootOfGroup[uiGroup]), b = Find(rootOfGroup[g]);
          if (a != b)
          {
            group[plMath::Max(a, b)] = plMath::Min(a, b);
            bJoined = true;
          }
        }
      }
    }

    if (!bJoined)
      return;
  }
}

plGoreHoleSolver::Remaining plGoreHoleSolver::FindWeakestLimb(const plGoreBody& body, plArrayPtr<const plGoreShape> shapes, plUInt64 uiIgnoredLimbs)
{
  Remaining weakest;
  if (shapes.IsEmpty())
    return weakest;

  const plGoreField field(shapes, {});
  const plArrayPtr<const plGoreLimb> limbs = body.GetAnatomy().GetLimbs();
  const float fNear = 0.13f * body.GetScale();

  for (plUInt32 uiLimb = 0; uiLimb < limbs.GetCount(); ++uiLimb)
  {
    if (uiLimb < 64 && (uiIgnoredLimbs & PL_BIT(uiLimb)) != 0)
      continue;

    const plVec3 a = body.GetLimbStart(uiLimb), ab = body.GetLimbEnd(uiLimb) - a;
    const plVec3 vAxis = plGoreMath::SafeNormalized(ab, plVec3(0, 0, 1));

    bool bReached = false;
    for (const plGoreShape& s : shapes)
      bReached |= plGoreField::GetReach(s).Overlaps(plBoundingBox::MakeFromMinMax(a.CompMin(a + ab) - plVec3(fNear), a.CompMax(a + ab) + plVec3(fNear)));

    if (!bReached)
      continue;

    auto Measure = [&](const plGoreBody::Slice& slice)
    {
      plUInt32 uiLeft = 0;
      for (const plVec3& p : slice.m_Points)
        uiLeft += field.Evaluate(p) > 0.0f;

      const float fShare = float(uiLeft) / slice.m_Points.GetCount();
      if (fShare < weakest.m_fShare)
      {
        weakest.m_uiLimb = uiLimb;
        weakest.m_fPosition = slice.m_fPosition;
        weakest.m_vNormal = slice.m_vNormal;
        weakest.m_fShare = fShare;
      }
    };

    for (const plGoreBody::Slice& slice : body.GetSlices(uiLimb))
      Measure(slice);

    // one more through every hit: straight across for a round hole, along the blade for a cut
    for (const plGoreShape& s : shapes)
    {
      plVec3 vNormal = vAxis;
      if (s.IsSlash())
      {
        const plVec3 vBlade = plGoreMath::SafeNormalized(s.m_vHalfLength.CrossRH(s.m_vEnd - s.m_vStart), vAxis);
        const float fAlong = vBlade.Dot(vAxis);
        if (plMath::Abs(fAlong) > 0.28f)
          vNormal = fAlong < 0.0f ? -vBlade : vBlade;
      }

      const float t = (s.m_vStart - a).Dot(vNormal) / ab.Dot(vNormal);
      if (!(t > 0.03f && t < 0.97f) || plGoreField::GetShapeDistance(a + ab * t, s) > fNear)
        continue;

      plGoreBody::Slice slice;
      if (body.MakeSlice(uiLimb, t, vNormal, slice))
        Measure(slice);
    }
  }

  return weakest;
}

float plGoreHoleSolver::GetRemainingHead(const plGoreBody& body, plArrayPtr<const plGoreShape> shapes)
{
  const auto& points = body.GetHeadSlice().m_Points;
  if (points.IsEmpty() || shapes.IsEmpty())
    return 1.0f;

  const plGoreField field(shapes, {});
  plUInt32 uiLeft = 0;
  for (const plVec3& p : points)
    uiLeft += field.Evaluate(p) > 0.0f;

  return float(uiLeft) / points.GetCount();
}

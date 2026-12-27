#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Kernel/GoreLimbCutter.h>
#include <GorePlugin/Kernel/GoreMath.h>
#include <GorePlugin/Kernel/GoreMeshSolver.h>
#include <GorePlugin/Kernel/GoreSplitter.h>

namespace
{
  /// The torso is region 0, the piece that starts at cut c is region c + 1.
  constexpr plUInt8 s_uiGoreReplaced = 0xFF;

  struct GoreMadeTriangle
  {
    PL_DECLARE_POD_TYPE();

    plGoreTriangle m_Triangle;
    plUInt8 m_uiRegion;
  };

  class GoreMeshBuild
  {
  public:
    GoreMeshBuild(plGoreMeshJob& ref_job, plArrayPtr<const plUInt32> wantedCuts)
      : m_Job(ref_job)
      , m_Body(*ref_job.m_pBody)
      , m_Vertices(ref_job.m_Vertices)
      , m_WantedCuts(wantedCuts)
    {
    }

    void Run()
    {
      m_Vertices.Clear();
      m_Regions.SetCount(m_Body.GetTriangleCount(), 0);

      AddHoles();
      AddPaints();

      m_Fields.SetCount(m_Job.m_Cuts.GetCount());
      for (plUInt32 c = 0; c < m_Job.m_Cuts.GetCount(); ++c)
        ApplyCut(c);
      for (plUInt32 c = 0; c < m_Job.m_Cuts.GetCount(); ++c)
        AddStumpBand(c);

      Collect();
    }

  private:
    plUInt8 GetHolderRegion(plUInt32 uiCut) const
    {
      plUInt8 uiRegion = 0;
      for (plUInt32 k = 0; k < uiCut; ++k)
      {
        if (m_Body.GetAnatomy().IsBelow(m_Job.m_Cuts[uiCut].m_uiJoint, m_Job.m_Cuts[k].m_uiJoint))
          uiRegion = static_cast<plUInt8>(k + 1);
      }
      return uiRegion;
    }

    bool IsWanted(plUInt8 uiRegion) const { return uiRegion == 0 || m_WantedCuts.Contains(uiRegion - 1u); }

    static plGoreTriangle MakeFlesh(plUInt32 a, plUInt32 b, plUInt32 c, plUInt8 uiSurface)
    {
      plGoreTriangle t;
      t.m_uiIndex[0] = a;
      t.m_uiIndex[1] = b;
      t.m_uiIndex[2] = c;
      t.m_uiSourceTriangle = plInvalidIndex;
      t.m_uiSubMesh = plGoreTriangle::NoSubMesh;
      t.m_uiSurface = uiSurface;
      t.m_uiPadding = 0;
      return t;
    }

    /// A copy of a skin vertex that lies just above the skin.
    plUInt32 AddShellVertex(plGoreVertex vertex, const plVec3& vLocal, float fSeed)
    {
      vertex.m_vPosition += vertex.m_vNormal * (plGoreMeshSolver::s_fShellOffset * m_Body.GetScale());
      vertex.m_vLocal = vLocal;
      vertex.m_fValue = fSeed;
      m_Vertices.PushBack(vertex);
      return plGoreIndex::Made(m_Vertices.GetCount() - 1);
    }

    void AddHoles()
    {
      plGoreHoleSolver::Solve(m_Body, m_Job.m_Shapes, m_Job.m_Holes);
      m_HoleField = plGoreField(m_Job.m_Shapes, {});
      DropWholeTriangles();

      for (const plGoreHoleGroupPtr& pGroup : m_Job.m_Holes)
      {
        for (plUInt32 t : pGroup->m_Removed)
          m_Regions[t] = s_uiGoreReplaced;

        const plUInt32 uiFirst = m_Vertices.GetCount();
        m_Vertices.PushBackRange(pGroup->m_Vertices);

        auto Append = [&](const plDynamicArray<plGoreTriangle>& triangles)
        {
          for (plGoreTriangle t : triangles)
          {
            for (plUInt32& i : t.m_uiIndex)
              i = plGoreIndex::Made(plGoreIndex::Raw(i) + uiFirst);
            m_Made.PushBack({t, 0});
          }
        };

        Append(pGroup->m_Skin);
        Append(pGroup->m_Flesh);

        // the soaked band around the hole
        const float fSeed = plMath::Fraction(pGroup->m_ShapeIds[0] * 0.618034f);
        plHashTable<plUInt32, plUInt32> shell;

        for (const plGoreTriangle& t : pGroup->m_Skin)
        {
          float fLowest = 1.0f;
          for (plUInt32 i : t.m_uiIndex)
            fLowest = plMath::Min(fLowest, pGroup->m_Vertices[plGoreIndex::Raw(i)].m_fValue);
          if (fLowest >= 1.0f)
            continue;

          plUInt32 corners[3];
          for (plUInt32 k = 0; k < 3; ++k)
          {
            const plUInt32 uiRaw = plGoreIndex::Raw(t.m_uiIndex[k]);
            bool bExisted = false;
            plUInt32& uiCopy = shell.FindOrAdd(uiRaw, &bExisted);
            if (!bExisted)
              uiCopy = AddShellVertex(pGroup->m_Vertices[uiRaw], plVec3(pGroup->m_Vertices[uiRaw].m_fValue, 0, 0), fSeed);
            corners[k] = uiCopy;
          }
          m_Made.PushBack({MakeFlesh(corners[0], corners[1], corners[2], plGoreSurface::Soak), 0});
        }
      }
    }

    /// Triangles that can't be split vanish when their middle lies in a hole.
    void DropWholeTriangles()
    {
      if (m_Body.GetSource().m_WholeSubMeshes.IsEmpty())
        return;

      const auto& indices = m_Body.GetSource().m_Indices;
      const auto& positions = m_Body.GetSource().m_Positions;
      plDynamicArray<plUInt32> triangles;

      for (const plGoreShape& shape : m_Job.m_Shapes)
        m_Body.GetSurface().FindTriangles(plGoreField::GetReach(shape), triangles);

      for (plUInt32 t : triangles)
      {
        if (m_Body.CanSplit(t))
          continue;

        const plVec3 vMiddle = (positions[indices[t * 3]] + positions[indices[t * 3 + 1]] + positions[indices[t * 3 + 2]]) / 3.0f;
        if (m_HoleField.Evaluate(vMiddle) < 0.0f)
          m_Regions[t] = s_uiGoreReplaced;
      }
    }

    void AddPaints()
    {
      constexpr float fReach = 1.35f;

      const auto& indices = m_Body.GetSource().m_Indices;
      const auto& positions = m_Body.GetSource().m_Positions;
      plDynamicArray<plUInt32> triangles;

      for (const plGorePaint& paint : m_Job.m_Paints)
      {
        if (!m_HoleField.IsEmpty() && m_HoleField.Evaluate(paint.m_vCenter) < -paint.m_fHalfWidth * 0.5f)
          continue;

        triangles.Clear();
        m_Body.GetSurface().FindTriangles(plBoundingBox::MakeFromCenterAndHalfExtents(paint.m_vCenter, plVec3(paint.m_fHalfLength * fReach)), triangles);

        plHashTable<plUInt32, plUInt32> shell;
        plGoreSplitter splitter(m_Body, m_Vertices);

        for (plUInt32 t : triangles)
        {
          if (!m_Body.CanSplit(t))
            continue;

          const plUInt32 i[3] = {indices[t * 3], indices[t * 3 + 1], indices[t * 3 + 2]};

          plVec3 local[3];
          for (plUInt32 k = 0; k < 3; ++k)
          {
            const plVec3 d = positions[i[k]] - paint.m_vCenter;
            local[k].Set(d.Dot(paint.m_vAcross) / paint.m_fHalfLength, d.Dot(paint.m_vSide) / paint.m_fHalfWidth, d.Dot(paint.m_vInto) / paint.m_fHalfLength);
          }

          const plVec3 vMin = local[0].CompMin(local[1]).CompMin(local[2]), vMax = local[0].CompMax(local[1]).CompMax(local[2]);
          const plVec3 vNormal = plGoreMath::SafeNormalized((positions[i[1]] - positions[i[0]]).CrossRH(positions[i[2]] - positions[i[0]]), -paint.m_vInto);

          // only the side that was hit
          if (vMax.x < -fReach || vMin.x > fReach || vMax.y < -fReach || vMin.y > fReach || vMax.z < -1.0f || vMin.z > 1.0f || vNormal.Dot(paint.m_vInto) > 0.1f)
            continue;

          plUInt32 corners[3];
          for (plUInt32 k = 0; k < 3; ++k)
          {
            bool bExisted = false;
            plUInt32& uiCopy = shell.FindOrAdd(i[k], &bExisted);
            if (!bExisted)
              uiCopy = AddShellVertex(m_Body.MakeVertex(i[k]), local[k], paint.m_fSeed);
            corners[k] = uiCopy;
          }

          CarveIntoMade(splitter, MakeFlesh(corners[0], corners[1], corners[2], paint.m_uiSurface), 0);
        }
      }
    }

    /// Adds a triangle without the part a hole has removed.
    void CarveIntoMade(plGoreSplitter& ref_splitter, const plGoreTriangle& t, plUInt8 uiRegion)
    {
      if (m_HoleField.IsEmpty())
      {
        m_Made.PushBack({t, uiRegion});
        return;
      }

      float values[3];
      for (plUInt32 k = 0; k < 3; ++k)
        values[k] = m_HoleField.Evaluate(m_Vertices[plGoreIndex::Raw(t.m_uiIndex[k])].m_vPosition);

      ref_splitter.Split(
        t, values, [&](const plGoreTriangle& part, bool bOutside)
        {
          if (bOutside)
            m_Made.PushBack({part, uiRegion});
        },
        [](plUInt32, plUInt32) {});
    }

    void ApplyCut(plUInt32 uiCut)
    {
      const plGoreCut& cut = m_Job.m_Cuts[uiCut];
      plGoreCutField& field = m_Fields[uiCut];

      field.Build(m_Body, cut, true);
      if (!field.IsTouching())
        return;

      const plUInt8 uiPiece = static_cast<plUInt8>(uiCut + 1);
      plGoreSplitter splitter(m_Body, m_Vertices);
      plDynamicArray<GoreMadeTriangle> made;
      made.Swap(m_Made);

      plDynamicArray<float> madeValues;
      madeValues.SetCountUninitialized(m_Vertices.GetCount());
      for (plUInt32 v = 0; v < madeValues.GetCount(); ++v)
        madeValues[v] = field.Evaluate(m_Vertices[v]);

      auto SplitTriangle = [&](const plGoreTriangle& t, const float (&values)[3], plUInt8 uiRegion)
      {
        splitter.Split(
          t, values, [&](const plGoreTriangle& part, bool bBeyond)
          { m_Made.PushBack({part, bBeyond ? uiPiece : uiRegion}); },
          [](plUInt32, plUInt32) {});
      };

      const auto& source = m_Body.GetSource();
      for (plUInt32 t = 0; t < m_Regions.GetCount(); ++t)
      {
        if (m_Regions[t] == s_uiGoreReplaced)
          continue;

        const plUInt32* i = &source.m_Indices[t * 3];
        const float values[3] = {field.GetSourceValue(i[0]), field.GetSourceValue(i[1]), field.GetSourceValue(i[2])};
        const plUInt32 uiBeyond = plUInt32(values[0] > 0.0f) + plUInt32(values[1] > 0.0f) + plUInt32(values[2] > 0.0f);

        if (uiBeyond == 0)
          continue;

        if (uiBeyond == 3 || !m_Body.CanSplit(t))
        {
          if (uiBeyond >= 2)
            m_Regions[t] = uiPiece;
          continue;
        }

        plGoreTriangle triangle;
        plMemoryUtils::Copy(triangle.m_uiIndex, i, 3);
        triangle.m_uiSourceTriangle = t;
        triangle.m_uiSubMesh = source.m_SubMeshes[t];
        triangle.m_uiSurface = 0;
        triangle.m_uiPadding = 0;

        SplitTriangle(triangle, values, m_Regions[t]);
        m_Regions[t] = s_uiGoreReplaced;
      }

      for (const GoreMadeTriangle& t : made)
      {
        float values[3];
        for (plUInt32 k = 0; k < 3; ++k)
        {
          const plUInt32 i = t.m_Triangle.m_uiIndex[k];
          values[k] = plGoreIndex::IsMade(i) ? madeValues[plGoreIndex::Raw(i)] : field.GetSourceValue(i);
        }
        SplitTriangle(t.m_Triangle, values, t.m_uiRegion);
      }

      AddStump(cut, field, GetHolderRegion(uiCut), uiPiece);
    }

    void AddStump(const plGoreCut& cut, const plGoreCutField& field, plUInt8 uiHolder, plUInt8 uiPiece)
    {
      plGoreOutline outline;
      outline.Build(m_Body, cut, field);

      plDynamicArray<plGoreTriangle> face;
      for (bool bLimbSide : {false, true})
      {
        const plUInt8 uiRegion = bLimbSide ? uiPiece : uiHolder;
        if (!IsWanted(uiRegion))
          continue;

        face.Clear();
        plGoreCapBuilder::Build(cut, outline, m_Body.GetScale(), bLimbSide, m_Vertices, face);

        plGoreSplitter splitter(m_Body, m_Vertices);
        for (const plGoreTriangle& t : face)
          CarveIntoMade(splitter, t, uiRegion);
      }
    }

    /// Soaked skin on both sides of a cut.
    void AddStumpBand(plUInt32 uiCut)
    {
      const plGoreCutField& field = m_Fields[uiCut];
      if (!field.IsTouching())
        return;

      const float fBand = plGoreMeshSolver::s_fStumpBand * m_Body.GetScale();
      const float fSeed = plMath::Fraction(m_Job.m_Cuts[uiCut].m_fSeed);
      const plUInt8 uiHolder = GetHolderRegion(uiCut);
      const plUInt8 uiPiece = static_cast<plUInt8>(uiCut + 1);

      plHashTable<plUInt32, plUInt32> shells[2];

      auto Add = [&](const plUInt32* i, plUInt8 uiRegion)
      {
        if ((uiRegion != uiHolder && uiRegion != uiPiece) || !IsWanted(uiRegion))
          return;

        float distance[3];
        for (plUInt32 k = 0; k < 3; ++k)
        {
          const float fValue = plGoreIndex::IsMade(i[k]) ? field.Evaluate(m_Vertices[plGoreIndex::Raw(i[k])]) : field.GetSourceValue(i[k]);
          distance[k] = plMath::Max(0.0f, uiRegion == uiPiece ? fValue : -fValue) / fBand;
        }

        if (plMath::Min(distance[0], distance[1], distance[2]) >= 1.0f)
          return;

        plUInt32 corners[3];
        for (plUInt32 k = 0; k < 3; ++k)
        {
          bool bExisted = false;
          plUInt32& uiCopy = shells[uiRegion == uiPiece].FindOrAdd(i[k], &bExisted);
          if (!bExisted)
          {
            const plGoreVertex vertex = plGoreIndex::IsMade(i[k]) ? m_Vertices[plGoreIndex::Raw(i[k])] : m_Body.MakeVertex(i[k]);
            uiCopy = AddShellVertex(vertex, plVec3(distance[k], 0, 0), fSeed);
          }
          corners[k] = uiCopy;
        }
        m_Made.PushBack({MakeFlesh(corners[0], corners[1], corners[2], plGoreSurface::Soak), uiRegion});
      };

      const auto& indices = m_Body.GetSource().m_Indices;
      for (plUInt32 t = 0; t < m_Regions.GetCount(); ++t)
      {
        if (m_Regions[t] != s_uiGoreReplaced && m_Body.CanSplit(t))
          Add(&indices[t * 3], m_Regions[t]);
      }

      const plUInt32 uiMade = m_Made.GetCount();
      for (plUInt32 t = 0; t < uiMade; ++t)
      {
        const GoreMadeTriangle made = m_Made[t];
        if (made.m_Triangle.m_uiSubMesh != plGoreTriangle::NoSubMesh)
          Add(made.m_Triangle.m_uiIndex, made.m_uiRegion);
      }
    }

    void Collect()
    {
      m_Job.m_Body = plGorePieceGeometry();
      m_Job.m_Pieces.Clear();
      m_Job.m_Pieces.SetCount(m_WantedCuts.GetCount());

      auto GetPiece = [&](plUInt8 uiRegion) -> plGorePieceGeometry*
      {
        if (uiRegion == 0)
          return &m_Job.m_Body;

        const plUInt32 uiIndex = m_WantedCuts.IndexOf(uiRegion - 1u);
        return uiIndex != plInvalidIndex ? &m_Job.m_Pieces[uiIndex] : nullptr;
      };

      for (plUInt32 t = 0; t < m_Regions.GetCount(); ++t)
      {
        if (m_Regions[t] == s_uiGoreReplaced)
          continue;
        if (plGorePieceGeometry* pPiece = GetPiece(m_Regions[t]))
          pPiece->m_WholeTriangles.PushBack(t);
      }

      for (const GoreMadeTriangle& t : m_Made)
      {
        if (plGorePieceGeometry* pPiece = GetPiece(t.m_uiRegion))
        {
          const bool bFlesh = t.m_Triangle.m_uiSubMesh == plGoreTriangle::NoSubMesh;
          (bFlesh ? pPiece->m_Flesh : pPiece->m_Skin).PushBack(t.m_Triangle);
        }
      }
    }

    plGoreMeshJob& m_Job;
    const plGoreBody& m_Body;
    plDynamicArray<plGoreVertex>& m_Vertices;
    plArrayPtr<const plUInt32> m_WantedCuts;

    plGoreField m_HoleField;
    plDynamicArray<plUInt8> m_Regions; ///< one per source triangle
    plDynamicArray<GoreMadeTriangle> m_Made;
    plDynamicArray<plGoreCutField> m_Fields;
  };
} // namespace

void plGoreMeshSolver::Solve(plGoreMeshJob& ref_job, plArrayPtr<const plUInt32> wantedCuts)
{
  GoreMeshBuild build(ref_job, wantedCuts);
  build.Run();
}

void plGoreMeshSolver::SortCuts(plDynamicArray<plGoreCut>& ref_cuts)
{
  // joints come after their parents
  ref_cuts.Sort([](const plGoreCut& a, const plGoreCut& b)
    { return a.m_uiJoint < b.m_uiJoint; });
}

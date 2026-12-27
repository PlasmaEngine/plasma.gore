#include <GoreTest/GoreTestPCH.h>

#include <Foundation/Configuration/Startup.h>
#include <Foundation/Logging/ConsoleWriter.h>
#include <Foundation/Logging/Log.h>
#include <Foundation/Math/Random.h>
#include <Foundation/Time/Stopwatch.h>
#include <GorePlugin/Kernel/GoreLimbCutter.h>
#include <GorePlugin/Character/GoreState.h>
#include <GorePlugin/Kernel/GoreMath.h>
#include <GoreTest/GoreTestCheck.h>
#include <GoreTest/TestCharacter.h>

#include <cstdio>

// Headless checks of the cutter on generated characters. Prints one line per check and returns the number of failures.

static plUInt32 s_uiFailures = 0;
static plUInt32 s_uiChecks = 0;

void Check(bool bOk, const char* szWhat, double fValue)
{
  ++s_uiChecks;
  s_uiFailures += bOk ? 0 : 1;
  std::printf("%s  %s (%.7g)\n", bOk ? "PASS" : "FAIL", szWhat, fValue);
  std::fflush(stdout);
}

void Info(const char* szWhat, double a, double b, double c)
{
  std::printf("INFO  %s: %.4g  %.4g  %.4g\n", szWhat, a, b, c);
  std::fflush(stdout);
}

namespace
{
  plGoreCut MakeCut(const plGoreBody& body, plUInt32 uiLimb, float t)
  {
    const plVec3 a = body.GetLimbStart(uiLimb);
    const plVec3 b = body.GetLimbEnd(uiLimb);
    const plGoreLimb& limb = body.GetAnatomy().GetLimbs()[uiLimb];

    plGoreCut cut;
    cut.m_vPoint = a + (b - a) * t;
    cut.m_vAxis = (b - a).GetNormalized();
    cut.m_uiJoint = limb.m_uiJoint;
    cut.m_uiLimb = static_cast<plUInt16>(uiLimb);
    cut.m_uiBones = limb.m_uiBones;
    cut.m_bCap = true;
    cut.m_fSeed = 0.37f + uiLimb * 1.7f;
    return cut;
  }

  /// What a piece looks like from outside, as one triangle list. The painted shells are left out.
  struct Surface
  {
    enum Kind : plUInt8
    {
      Skin,
      Flesh,
      Bone,
    };

    plDynamicArray<plVec3> m_Positions;
    plDynamicArray<plUInt32> m_Indices;
    plDynamicArray<plUInt8> m_Kind;
    plGoreSurfaceIndex m_Index;

    void Build(const plGoreMeshJob& job, const plGorePieceGeometry& piece)
    {
      const plGoreBody::Source& source = job.m_pBody->GetSource();
      m_Positions = source.m_Positions;

      const plUInt32 uiFirstMade = m_Positions.GetCount();
      for (const plGoreVertex& v : job.m_Vertices)
        m_Positions.PushBack(v.m_vPosition);

      for (plUInt32 t : piece.m_WholeTriangles)
      {
        for (plUInt32 k = 0; k < 3; ++k)
          m_Indices.PushBack(source.m_Indices[t * 3 + k]);

        m_Kind.PushBack(Skin);
      }

      Add(piece.m_Skin, uiFirstMade);
      Add(piece.m_Flesh, uiFirstMade);
      m_Index.Build(m_Positions, m_Indices, 1.8f);
    }

  private:
    void Add(plArrayPtr<const plGoreTriangle> triangles, plUInt32 uiFirstMade)
    {
      for (const plGoreTriangle& t : triangles)
      {
        const bool bFlesh = t.m_uiSubMesh == plGoreTriangle::NoSubMesh;
        if (bFlesh && t.m_uiSurface < plGoreSurface::Flesh)
          continue;

        for (plUInt32 i : t.m_uiIndex)
          m_Indices.PushBack(plGoreIndex::IsMade(i) ? plGoreIndex::Raw(i) + uiFirstMade : i);

        m_Kind.PushBack(!bFlesh ? Skin : (t.m_uiSurface == plGoreSurface::Bone ? Bone : Flesh));
      }
    }
  };

  /// Share of rays from outside that first meet the back of the skin. On screen that is a see-through spot: skin is drawn from
  /// the front only, flesh from both sides.
  float GetSeeThroughShare(const Surface& surface, const plVec3& vCenter, float fRadius, plRandom& ref_random, plUInt32 uiRays)
  {
    plUInt32 uiHits = 0;
    plUInt32 uiBack = 0;

    for (plUInt32 i = 0; i < uiRays; ++i)
    {
      const plVec3 vFrom = plVec3::MakeRandomDirection(ref_random);
      const plVec3 vTarget = vCenter + plVec3::MakeRandomPointInSphere(ref_random) * fRadius;

      plGoreSurfaceIndex::Hit hit;
      if (!surface.m_Index.Raycast(vTarget + vFrom * 2.5f, -vFrom, 5.0f, hit))
        continue;

      ++uiHits;
      uiBack += surface.m_Kind[hit.m_uiTriangle] == Surface::Skin && hit.m_vNormal.Dot(vFrom) < 0.0f ? 1 : 0;
    }

    return uiHits > 0 ? static_cast<float>(uiBack) / uiHits : 0.0f;
  }

  /// Unit normals, weights that add up to one, valid source vertices.
  bool IsSane(const plGoreMeshJob& job)
  {
    const plUInt32 uiSourceVertices = job.m_pBody->GetSource().m_Positions.GetCount();

    for (const plGoreVertex& v : job.m_Vertices)
    {
      float fBones = 0.0f;
      for (float w : v.m_fBoneWeight)
        fBones += w;

      float fSources = 0.0f;
      for (float w : v.m_fSourceWeight)
        fSources += w;

      if (v.m_vPosition.IsNaN() || v.m_vNormal.IsNaN() || plMath::Abs(v.m_vNormal.GetLength() - 1.0f) > 0.05f)
        return false;

      if (plMath::Abs(fBones - 1.0f) > 0.01f || plMath::Abs(fSources - 1.0f) > 0.01f)
        return false;

      for (plUInt32 i : v.m_uiSource)
      {
        if (i >= uiSourceVertices)
          return false;
      }
    }

    return true;
  }

  plGoreField::Hit MakeHit(const plGoreSurfaceIndex::Hit& skin, float fWidth, float fLength, float fDepth, plRandom& ref_random)
  {
    static plUInt32 s_uiLastId = 0;

    plGoreField::Hit hit;
    hit.m_vPosition = skin.m_vPosition;
    hit.m_vNormal = skin.m_vNormal;
    hit.m_vDirection = -skin.m_vNormal;
    hit.m_fWidth = fWidth;
    hit.m_fLength = fLength;
    hit.m_fDepth = fDepth;
    hit.m_fSeed = ref_random.FloatMinMax(0.0f, 40.0f);
    hit.m_uiId = ++s_uiLastId;
    return hit;
  }

  /// A random place on the outside of the body.
  plGoreSurfaceIndex::Hit PickSkin(const plGoreBody& body, plRandom& ref_random)
  {
    plGoreSurfaceIndex::Hit hit;

    while (true)
    {
      const plVec3 vFrom = plVec3::MakeRandomDirection(ref_random);
      const plVec3 vTarget(0.0f, ref_random.FloatMinMax(-0.5f, 0.5f), ref_random.FloatMinMax(0.1f, 1.75f));

      if (body.GetSurface().Raycast(vTarget + vFrom * 2.0f, -vFrom, 4.0f, hit) && hit.m_vNormal.Dot(vFrom) > 0.3f)
        return hit;
    }
  }

  plVec3 GetPosition(const plGoreMeshJob& job, plUInt32 uiIndex)
  {
    return plGoreIndex::IsMade(uiIndex) ? job.m_Vertices[plGoreIndex::Raw(uiIndex)].m_vPosition : job.m_pBody->GetSource().m_Positions[uiIndex];
  }

  /// The same for any order of the triangles.
  plUInt64 HashGeometry(const plGoreMeshJob& job, const plGorePieceGeometry& piece)
  {
    plUInt64 uiSum = 0;

    auto Add = [&](plArrayPtr<const plGoreTriangle> triangles)
    {
      for (const plGoreTriangle& t : triangles)
      {
        plVec3 data[4];
        for (plUInt32 k = 0; k < 3; ++k)
          data[k] = GetPosition(job, t.m_uiIndex[k]);

        data[3].Set(static_cast<float>(t.m_uiSubMesh), static_cast<float>(t.m_uiSurface), 0.0f);
        uiSum += plHashingUtils::xxHash64(data, sizeof(data));
      }
    };

    Add(piece.m_Skin);
    Add(piece.m_Flesh);

    for (plUInt32 t : piece.m_WholeTriangles)
      uiSum += plHashingUtils::xxHash64(&t, sizeof(t));

    return uiSum;
  }

  //////////////////////////////////////////////////////////////////////////

  void TestNames()
  {
    struct Name
    {
      const char* m_szName;
      plGoreRole::Enum m_Role;
    };

    constexpr Name names[] = {
      {"upperarm_l", plGoreRole::UpperArm},
      {"lowerarm_r", plGoreRole::Forearm},
      {"upperarm_twist_01_l", plGoreRole::None},
      {"thigh_l", plGoreRole::Thigh},
      {"calf_r", plGoreRole::Shin},
      {"clavicle_l", plGoreRole::None},
      {"mixamorig:LeftArm", plGoreRole::UpperArm},
      {"mixamorig:LeftForeArm", plGoreRole::Forearm},
      {"mixamorig:LeftUpLeg", plGoreRole::Thigh},
      {"mixamorig:LeftLeg", plGoreRole::Shin},
      {"mixamorig:LeftHandIndex1", plGoreRole::None},
      {"mixamorig:Hips", plGoreRole::Pelvis},
      {"mixamorig:LeftShoulder", plGoreRole::None},
      {"Bip01 L UpperArm", plGoreRole::UpperArm},
      {"Bip01 L Calf", plGoreRole::Shin},
      {"Bip01 Neck", plGoreRole::Neck},
      {"Bip01 Head", plGoreRole::Head},
      {"Bip01 L Finger0", plGoreRole::None},
      {"UpperLeg.L", plGoreRole::Thigh},
      {"LowerLeg.L", plGoreRole::Shin},
      {"DEF-upper_arm.L", plGoreRole::UpperArm},
      {"DEF-shin.L", plGoreRole::Shin},
      {"DEF-spine.004", plGoreRole::Spine},
      {"Armature", plGoreRole::None},
      {"weapon_r", plGoreRole::None},
    };

    plUInt32 uiWrong = 0;
    for (const Name& n : names)
    {
      const plGoreRole::Enum role = plGoreAnatomy::GetRoleFromName(n.m_szName);
      if (role == n.m_Role)
        continue;

      ++uiWrong;
      std::printf("      %s was read as %d\n", n.m_szName, static_cast<int>(role));
    }

    Check(uiWrong == 0, "joint names of common rigs read wrong", uiWrong);
  }

  void TestBody(const TestCharacter& character)
  {
    const plGoreBody& body = *character.m_pBody;
    const plUInt32 uiLimbs = character.m_pAnatomy->GetLimbs().GetCount();
    const plVec3 vChest(0.0f, 0.0f, 1.2f);
    const plVec3 vInFront(0.4f, 0.0f, 1.2f);

    Check(uiLimbs == 9, "limbs found from the joint names", uiLimbs);
    Check(body.GetSurface().IsInside(vChest), "the chest is inside", body.GetSurface().GetWinding(vChest));
    Check(!body.GetSurface().IsInside(vInFront), "in front of the chest is outside", body.GetSurface().GetWinding(vInFront));
    Check(body.GetInnerBones().GetCount() > 40, "bones, skull and ribs made", body.GetInnerBones().GetCount());
  }

  void TestLimbs(const TestCharacter& character)
  {
    plRandom random;
    random.Initialize(11);

    float fWorstSeeThrough = 0.0f;
    double fSlowest = 0.0;
    plUInt32 uiBroken = 0;
    plUInt32 uiInsane = 0;
    plUInt32 uiNoFace = 0;

    for (plUInt32 uiLimb = 0; uiLimb < character.m_pAnatomy->GetLimbs().GetCount(); ++uiLimb)
    {
      for (float t : {0.35f, 0.5f, 0.65f})
      {
        plGoreMeshJob job;
        job.m_pBody = character.m_pBody;
        job.m_Cuts.PushBack(MakeCut(*character.m_pBody, uiLimb, t));

        plGoreCutField field;
        field.Build(*character.m_pBody, job.m_Cuts[0], true);

        plGoreOutline outline;
        outline.Build(*character.m_pBody, job.m_Cuts[0], field);
        uiBroken += outline.GetBrokenCount();

        const plUInt32 wanted[] = {0};
        plStopwatch watch;
        plGoreMeshSolver::Solve(job, wanted);
        fSlowest = plMath::Max(fSlowest, watch.GetRunningTotal().GetMilliseconds());

        uiInsane += IsSane(job) ? 0 : 1;
        uiNoFace += job.m_Body.m_Flesh.IsEmpty() || job.m_Pieces[0].m_Flesh.IsEmpty() ? 1 : 0;

        for (const plGorePieceGeometry* pPiece : {&job.m_Body, &job.m_Pieces[0]})
        {
          Surface surface;
          surface.Build(job, *pPiece);

          const float fShare = GetSeeThroughShare(surface, job.m_Cuts[0].m_vPoint, 0.09f, random, 1500);
          fWorstSeeThrough = plMath::Max(fWorstSeeThrough, fShare);
        }
      }
    }

    Check(uiBroken == 0, "limb cuts with an open outline", uiBroken);
    Check(uiInsane == 0, "limb cuts with bad vertices", uiInsane);
    Check(uiNoFace == 0, "limb cuts without a stump face", uiNoFace);
    Check(fWorstSeeThrough < 0.001f, "worst see-through share at a stump", fWorstSeeThrough);
    Info("slowest limb cut, ms", fSlowest);
  }

  /// Whatever is missing, every bit of skin belongs to exactly one piece.
  void TestLimbCombinations(const TestCharacter& character)
  {
    plRandom random;
    random.Initialize(5);

    const plGoreBody& body = *character.m_pBody;
    const plUInt32 uiLimbs = character.m_pAnatomy->GetLimbs().GetCount();

    auto GetArea = [](const plVec3& a, const plVec3& b, const plVec3& c)
    { return (b - a).CrossRH(c - a).GetLength() * 0.5f; };

    double fSourceArea = 0.0;
    for (plUInt32 t = 0; t < body.GetTriangleCount(); ++t)
    {
      const plGoreBody::Source& source = body.GetSource();
      fSourceArea += GetArea(source.m_Positions[source.m_Indices[t * 3]], source.m_Positions[source.m_Indices[t * 3 + 1]], source.m_Positions[source.m_Indices[t * 3 + 2]]);
    }

    plUInt32 uiWrong = 0;
    constexpr plUInt32 uiTests = 40;

    for (plUInt32 uiTest = 0; uiTest < uiTests; ++uiTest)
    {
      const plUInt32 uiMask = random.UIntInRange(1u << uiLimbs);

      plGoreMeshJob job;
      job.m_pBody = character.m_pBody;

      plHybridArray<plUInt32, 16> wanted;
      for (plUInt32 i = 0; i < uiLimbs; ++i)
      {
        if ((uiMask & (1u << i)) == 0)
          continue;

        wanted.PushBack(job.m_Cuts.GetCount());
        job.m_Cuts.PushBack(MakeCut(body, i, 0.5f));
      }

      plGoreMeshSolver::SortCuts(job.m_Cuts);
      plGoreMeshSolver::Solve(job, wanted);

      double fArea = 0.0;
      bool bTwice = false;
      plDynamicArray<bool> used;
      used.SetCount(body.GetTriangleCount(), false);

      auto Count = [&](const plGorePieceGeometry& piece)
      {
        const plGoreBody::Source& source = body.GetSource();

        for (plUInt32 t : piece.m_WholeTriangles)
        {
          bTwice |= used[t];
          used[t] = true;
          fArea += GetArea(source.m_Positions[source.m_Indices[t * 3]], source.m_Positions[source.m_Indices[t * 3 + 1]], source.m_Positions[source.m_Indices[t * 3 + 2]]);
        }

        for (const plGoreTriangle& t : piece.m_Skin)
          fArea += GetArea(GetPosition(job, t.m_uiIndex[0]), GetPosition(job, t.m_uiIndex[1]), GetPosition(job, t.m_uiIndex[2]));
      };

      Count(job.m_Body);
      for (const plGorePieceGeometry& piece : job.m_Pieces)
        Count(piece);

      uiWrong += bTwice || plMath::Abs(fArea - fSourceArea) > fSourceArea * 0.0005 ? 1 : 0;
    }

    Check(uiWrong == 0, "of 40 sets of lost limbs, those with missing or doubled skin", uiWrong);
  }

  struct HoleCase
  {
    const char* m_szName;
    float m_fWidth;
    float m_fLength;
    float m_fDepth;
  };

  void TestHoleSize(const TestCharacter& character, const HoleCase& hole, plRandom& ref_random)
  {
    constexpr plUInt32 uiCount = 24;

    plHybridArray<double, uiCount> times;
    double fSeeThrough = 0.0;
    plUInt32 uiShut = 0;
    plUInt32 uiNoWall = 0;
    plUInt32 uiInsane = 0;
    plUInt32 uiRim = 0;
    plUInt32 uiOpenRim = 0;
    plUInt32 uiTriangles = 0;

    for (plUInt32 i = 0; i < uiCount; ++i)
    {
      const plGoreSurfaceIndex::Hit skin = PickSkin(*character.m_pBody, ref_random);

      plGoreMeshJob job;
      job.m_pBody = character.m_pBody;
      job.m_Shapes.PushBack(plGoreField::MakeShape(MakeHit(skin, hole.m_fWidth, hole.m_fLength, hole.m_fDepth, ref_random)));

      plStopwatch watch;
      plGoreMeshSolver::Solve(job, {});
      times.PushBack(watch.GetRunningTotal().GetMilliseconds());

      plUInt32 uiWall = 0;
      for (const auto& pGroup : job.m_Holes)
      {
        uiOpenRim += pGroup->m_uiOpenRimPoints;
        uiRim += pGroup->m_uiRimPoints;
        uiWall += pGroup->m_Flesh.GetCount();
        uiTriangles += pGroup->m_Flesh.GetCount() + pGroup->m_Skin.GetCount();
      }

      uiNoWall += uiWall == 0 ? 1 : 0;
      uiInsane += IsSane(job) ? 0 : 1;

      Surface surface;
      surface.Build(job, job.m_Body);
      fSeeThrough += GetSeeThroughShare(surface, skin.m_vPosition, plMath::Max(hole.m_fWidth, hole.m_fLength) * 0.6f, ref_random, 400) / uiCount;

      // straight in at the middle the skin is gone
      plGoreSurfaceIndex::Hit hit;
      const float fOpen = 0.05f + plMath::Min(hole.m_fDepth, hole.m_fWidth) * 0.2f;
      if (surface.m_Index.Raycast(skin.m_vPosition + skin.m_vNormal * 0.05f, -skin.m_vNormal, 2.0f, hit) && hit.m_fDistance < fOpen && surface.m_Kind[hit.m_uiTriangle] != Surface::Bone)
        ++uiShut;
    }

    times.Sort();

    plStringBuilder sLabel;
    auto Label = [&](const char* szWhat)
    {
      sLabel.Set(hole.m_szName, ": ", szWhat);
      return sLabel.GetData();
    };

    Check(uiShut == 0, Label("holes that did not open"), uiShut);
    Check(uiNoWall == 0, Label("holes without a wall"), uiNoWall);
    Check(uiInsane == 0, Label("holes with bad vertices"), uiInsane);
    Check(fSeeThrough < 0.01, Label("mean see-through share"), fSeeThrough);
    Check(uiRim > 0 && uiOpenRim < uiRim * 0.03, Label("share of the edge without a wall"), uiRim > 0 ? static_cast<double>(uiOpenRim) / uiRim : 1.0);
    Info(Label("ms typical, ms slowest, triangles"), times[uiCount / 2], times.PeekBack(), uiTriangles / uiCount);
  }

  void TestHoles(const TestCharacter& character)
  {
    constexpr HoleCase cases[] = {
      {"round 1 cm", 0.01f, 0.0f, 0.015f},
      {"round 2 cm", 0.02f, 0.0f, 0.03f},
      {"round 5 cm", 0.05f, 0.0f, 0.055f},
      {"round 10 cm", 0.10f, 0.0f, 0.07f},
      {"round 20 cm", 0.20f, 0.0f, 0.12f},
      {"round 30 cm", 0.30f, 0.0f, 0.17f},
      {"flat 12 cm, 2 deep", 0.12f, 0.0f, 0.02f},
      {"slash 15 x 2 cm", 0.02f, 0.15f, 0.04f},
      {"slash 30 x 2 cm", 0.02f, 0.30f, 0.04f},
      {"slash 30 x 6 cm", 0.06f, 0.30f, 0.07f},
    };

    plRandom random;
    random.Initialize(7);

    for (const HoleCase& hole : cases)
      TestHoleSize(character, hole, random);
  }

  /// Nine hits, half of them close together, one after the other in four different orders.
  void TestOrder(const TestCharacter& character)
  {
    plRandom random;
    random.Initialize(23);

    const plGoreBody& body = *character.m_pBody;
    const plGoreSurfaceIndex::Hit first = PickSkin(body, random);

    plDynamicArray<plGoreShape> shapes;
    shapes.PushBack(plGoreField::MakeShape(MakeHit(first, 0.08f, 0.0f, 0.06f, random)));

    for (plUInt32 i = 0; i < 8; ++i)
    {
      plGoreSurfaceIndex::Hit skin = PickSkin(body, random);

      if (i % 2 == 0)
      {
        const plVec3 vAside = plVec3::MakeRandomDirection(random) * 0.07f;
        plGoreSurfaceIndex::Hit near;
        if (body.GetSurface().Raycast(first.m_vPosition + first.m_vNormal * 0.1f + vAside, -first.m_vNormal, 0.4f, near) && near.m_vNormal.Dot(first.m_vNormal) > 0.2f)
          skin = near;
      }

      shapes.PushBack(plGoreField::MakeShape(MakeHit(skin, random.FloatMinMax(0.02f, 0.09f), i % 3 == 0 ? 0.16f : 0.0f, 0.05f, random)));
    }

    plUInt64 uiExpected = 0;
    plUInt32 uiDifferent = 0;

    for (plUInt32 uiOrder = 0; uiOrder < 4; ++uiOrder)
    {
      plGoreMeshJob job;
      job.m_pBody = character.m_pBody;

      plDynamicArray<plGoreShape> left;
      left = shapes;

      while (!left.IsEmpty())
      {
        const plUInt32 uiNext = uiOrder == 0 ? 0 : random.UIntInRange(left.GetCount());
        job.m_Shapes.PushBack(left[uiNext]);
        left.RemoveAtAndCopy(uiNext);
        plGoreMeshSolver::Solve(job, {});
      }

      const plUInt64 uiHash = HashGeometry(job, job.m_Body);
      if (uiOrder == 0)
        uiExpected = uiHash;
      else
        uiDifferent += uiHash != uiExpected ? 1 : 0;
    }

    Check(uiDifferent == 0, "other orders of nine hits that give another mesh", uiDifferent);
  }

  /// One deep, thin cut across a limb takes it off, and hole and stump fit together.
  void TestLimbLoss(const TestCharacter& character)
  {
    plRandom random;
    random.Initialize(31);

    const plGoreBody& body = *character.m_pBody;
    plUInt32 uiTests = 0;
    plUInt32 uiMissed = 0;
    float fWorstSeeThrough = 0.0f;

    for (plUInt32 uiLimb = 0; uiLimb < character.m_pAnatomy->GetLimbs().GetCount(); ++uiLimb)
    {
      if (character.m_pAnatomy->GetLimbs()[uiLimb].m_Kind == plGoreLimbKind::Head)
        continue;

      const plVec3 a = body.GetLimbStart(uiLimb);
      const plVec3 b = body.GetLimbEnd(uiLimb);
      const plVec3 vAxis = (b - a).GetNormalized();

      plVec3 u, v;
      plGoreMath::MakeBasis(vAxis, u, v);

      for (plUInt32 uiTry = 0; uiTry < 6; ++uiTry)
      {
        const plVec3 vPoint = a + (b - a) * random.FloatMinMax(0.35f, 0.7f);
        const plAngle angle = plAngle::MakeFromDegree(random.FloatMinMax(0.0f, 360.0f));
        const plVec3 vFrom = u * plMath::Cos(angle) + v * plMath::Sin(angle);

        plGoreSurfaceIndex::Hit skin;
        if (!body.GetSurface().Raycast(vPoint + vFrom * 0.25f, -vFrom, 0.5f, skin))
          continue;

        // the chest is in the way
        if ((skin.m_vPosition - vPoint).GetLength() > 0.12f)
          continue;

        plGoreField::Hit hit = MakeHit(skin, 0.02f, 0.28f, 0.17f, random);
        hit.m_vDirection = -vFrom;
        hit.m_vNormal = vFrom;
        hit.m_vBlade = vAxis.CrossRH(vFrom) + vAxis * random.FloatMinMax(-0.5f, 0.5f);
        hit.m_bBreaksBone = true;

        plGoreMeshJob job;
        job.m_pBody = character.m_pBody;
        job.m_Shapes.PushBack(plGoreField::MakeShape(hit));
        ++uiTests;

        const auto weakest = plGoreHoleSolver::FindWeakestLimb(body, job.m_Shapes, 0);
        if (weakest.m_uiLimb == plInvalidIndex || weakest.m_fShare > 0.36f)
        {
          ++uiMissed;
          continue;
        }

        plGoreCut cut = MakeCut(body, weakest.m_uiLimb, weakest.m_fPosition);
        cut.m_vAxis = weakest.m_vNormal;
        job.m_Cuts.PushBack(cut);

        const plUInt32 wanted[] = {0};
        plGoreMeshSolver::Solve(job, wanted);

        for (const plGorePieceGeometry* pPiece : {&job.m_Body, &job.m_Pieces[0]})
        {
          Surface surface;
          surface.Build(job, *pPiece);
          fWorstSeeThrough = plMath::Max(fWorstSeeThrough, GetSeeThroughShare(surface, cut.m_vPoint, 0.09f, random, 800));
        }
      }
    }

    Check(uiMissed == 0, "deep cuts that did not take the limb off", uiMissed);
    Check(fWorstSeeThrough < 0.03f, "worst see-through share where a hole meets a stump", fWorstSeeThrough);
    Info("limbs cut off by a blade", uiTests);
  }

  void TestPaint(const TestCharacter& character)
  {
    plRandom random;
    random.Initialize(3);

    plUInt32 uiEmpty = 0;
    plUInt32 uiFar = 0;

    for (plUInt32 i = 0; i < 40; ++i)
    {
      const plGoreSurfaceIndex::Hit skin = PickSkin(*character.m_pBody, random);

      plGorePaint paint;
      paint.m_vCenter = skin.m_vPosition;
      paint.m_vInto = -skin.m_vNormal;
      plGoreMath::MakeBasis(skin.m_vNormal, paint.m_vAcross, paint.m_vSide);
      paint.m_fHalfLength = 0.025f;
      paint.m_fHalfWidth = 0.025f;
      paint.m_fSeed = 0.4f;
      paint.m_uiSurface = plGoreSurface::Puncture;

      plGoreMeshJob job;
      job.m_pBody = character.m_pBody;
      job.m_Paints.PushBack(paint);
      plGoreMeshSolver::Solve(job, {});

      uiEmpty += job.m_Body.m_Flesh.IsEmpty() ? 1 : 0;
      for (const plGoreVertex& v : job.m_Vertices)
        uiFar += plMath::Abs(v.m_vLocal.z) > 3.0f ? 1 : 0;
    }

    Check(uiEmpty == 0, "painted wounds that found no skin", uiEmpty);
    Check(uiFar == 0, "vertices of painted wounds on the far side of the body", uiFar);
  }

  void TestShirt()
  {
    TestCharacter character;
    character.Create(0.012f, false, true);

    const plGoreCut cut = MakeCut(*character.m_pBody, character.FindLimb("upperarm_l"), 0.4f);

    plGoreCutField field;
    field.Build(*character.m_pBody, cut, true);

    plGoreOutline outline;
    outline.Build(*character.m_pBody, cut, field);

    float fWidest = 0.0f;
    for (const auto& ring : outline.GetRings())
      fWidest = plMath::Max(fWidest, ring.m_fMeanRadius);

    const auto* pFlesh = outline.GetFleshRing();
    Check(outline.GetRings().GetCount() > 1, "outlines of an arm in a sleeve", outline.GetRings().GetCount());
    Check(pFlesh != nullptr && pFlesh->m_fMeanRadius < fWidest * 0.95f, "the flesh goes to the inner outline", pFlesh != nullptr ? pFlesh->m_fMeanRadius : 0.0f);
  }

  /// A garment that something else moves is kept or dropped triangle by triangle, but never split.
  void TestCloth()
  {
    TestCharacter character;
    character.Create(0.0125f, false, true, true);
    const plGoreBody& body = *character.m_pBody;

    plUInt32 uiCloth = 0;
    for (plUInt32 t = 0; t < body.GetTriangleCount(); ++t)
      uiCloth += body.GetSource().m_SubMeshes[t] == 1 ? 1 : 0;

    plGoreMeshJob job;
    job.m_pBody = character.m_pBody;
    job.m_Cuts.PushBack(MakeCut(body, character.FindLimb("upperarm_l"), 0.4f));
    plGoreMeshSolver::SortCuts(job.m_Cuts);

    const plUInt32 wanted[] = {0};
    plGoreMeshSolver::Solve(job, wanted);

    plUInt32 uiKept = 0, uiSplit = 0;
    for (const plGorePieceGeometry* pPiece : {&job.m_Body, &job.m_Pieces[0]})
    {
      for (plUInt32 t : pPiece->m_WholeTriangles)
        uiKept += body.GetSource().m_SubMeshes[t] == 1 ? 1 : 0;
      for (const plGoreTriangle& triangle : pPiece->m_Skin)
        uiSplit += triangle.m_uiSubMesh == 1 ? 1 : 0;
    }

    Check(uiSplit == 0, "split triangles of a cloth", uiSplit);
    Check(uiKept == uiCloth, "triangles of a cloth on the body and the arm together", static_cast<double>(uiKept) - uiCloth);
  }

  void TestState()
  {
    plRandom random;
    random.Initialize(17);

    plGoreState state;
    for (plUInt32 i = 0; i < plGoreState::MaxHits + 5; ++i)
    {
      plGoreHit hit;
      hit.m_vPosition = plVec3::MakeRandomPointInSphere(random);
      hit.m_vDirection = plVec3::MakeRandomDirection(random);
      hit.m_vBlade = i % 3 == 0 ? plVec3::MakeZero() : plVec3::MakeRandomDirection(random);
      hit.m_fWidth = random.FloatMinMax(0.01f, 0.3f);
      hit.m_fLength = random.FloatMinMax(0.0f, 0.3f);
      hit.m_fDepth = random.FloatMinMax(0.01f, 0.2f);
      hit.m_uiJoint = static_cast<plUInt16>(random.UIntInRange(17));
      hit.m_uiId = 0;
      hit.m_uiKind = static_cast<plUInt8>(random.UIntInRange(3));
      hit.m_bHole = random.Bool();
      hit.m_bBreaksBone = random.Bool();
      hit.m_uiPadding = 0;
      state.AddHit(hit);
    }
    Check(state.GetHits().GetCount() == plGoreState::MaxHits, "the oldest wounds go", state.GetHits().GetCount());

    plGoreLostLimb limb;
    limb.m_vNormal = plVec3::MakeRandomDirection(random);
    limb.m_fPosition = 0.37f;
    limb.m_uiJoint = 6;
    limb.m_uiId = 0;
    Check(state.AddLostLimb(limb) && !state.AddLostLimb(limb), "a limb is lost once");

    // through three machines
    plDataBuffer first, last;
    state.Save(first);
    plGoreState copy;
    bool bSame = true;
    for (plUInt32 i = 0; i < 3; ++i)
    {
      copy.Save(last);
      bSame &= copy.Load(i == 0 ? first : last).Succeeded() && copy == state;
      copy.Save(last);
    }
    Check(bSame && last == first, "a state stays the same however often it is copied");
    Info("bytes of a full state", first.GetCount());

    // every way a buffer can be too short, and bytes that mean nothing
    bool bRefused = true;
    for (plUInt32 uiCount = 1; uiCount < first.GetCount(); ++uiCount)
    {
      plDataBuffer cut = first;
      cut.SetCount(uiCount);
      bRefused &= copy.Load(cut).Failed();
    }
    Check(bRefused && copy == state, "an incomplete state is refused and changes nothing");

    for (plUInt32 i = 0; i < 2000; ++i)
    {
      plDataBuffer noise = first;
      for (plUInt32 k = 0; k < 6; ++k)
        noise[random.UIntInRange(noise.GetCount())] = static_cast<plUInt8>(random.UIntInRange(256));
      copy.Load(noise).IgnoreResult();
    }
    Check(true, "damaged states don't crash");
  }

  void TestFlippedTriangles(const TestCharacter& character)
  {
    TestCharacter flipped;
    flipped.Create(0.0125f, true);

    Check(!character.m_pBody->IsWindingFlipped(), "normal triangle direction recognised");
    Check(flipped.m_pBody->IsWindingFlipped(), "flipped triangle direction recognised");
    Check(flipped.m_pBody->GetSurface().IsInside(plVec3(0.0f, 0.0f, 1.2f)), "the inside is found with flipped triangles");
  }

  void MeasureDenseCharacter()
  {
    TestCharacter character;
    character.Create(0.0062f);

    const plGoreBody& body = *character.m_pBody;
    Info("dense character: triangles, vertices", body.GetTriangleCount(), body.GetSource().m_Positions.GetCount());

    plGoreBody::Source source = body.GetSource();
    plSharedPtr<plGoreBody> pAgain = PL_DEFAULT_NEW(plGoreBody);
    plStopwatch prepare;
    pAgain->Build(std::move(source), character.m_pAnatomy);
    Info("dense character: ms to prepare", prepare.GetRunningTotal().GetMilliseconds());

    plRandom random;
    random.Initialize(77);

    plGoreMeshJob job;
    job.m_pBody = character.m_pBody;

    double fFirst = 0.0;
    double fLast = 0.0;
    for (plUInt32 i = 0; i < 8; ++i)
    {
      job.m_Shapes.PushBack(plGoreField::MakeShape(MakeHit(PickSkin(body, random), random.FloatMinMax(0.04f, 0.12f), 0.0f, 0.06f, random)));

      plStopwatch watch;
      plGoreMeshSolver::Solve(job, {});
      fLast = watch.GetRunningTotal().GetMilliseconds();
      fFirst = i == 0 ? fLast : fFirst;
    }
    Info("dense character: ms for the first and the eighth hit", fFirst, fLast);

    job.m_Cuts.PushBack(MakeCut(body, character.FindLimb("upperarm_l"), 0.5f));
    job.m_Cuts.PushBack(MakeCut(body, character.FindLimb("thigh_r"), 0.5f));
    plGoreMeshSolver::SortCuts(job.m_Cuts);

    const plUInt32 wanted[] = {0, 1};
    plStopwatch watch;
    plGoreMeshSolver::Solve(job, wanted);
    Info("dense character: ms for two lost limbs after eight hits", watch.GetRunningTotal().GetMilliseconds());
  }

  void RunAll()
  {
    TestNames();

    TestCharacter character;
    character.Create(0.0125f);
    Info("character: triangles, vertices", character.m_pBody->GetTriangleCount(), character.m_pBody->GetSource().m_Positions.GetCount());

    TestBody(character);
    TestLimbs(character);
    TestLimbCombinations(character);
    TestHoles(character);
    TestOrder(character);
    TestLimbLoss(character);
    TestPaint(character);
    TestShirt();
    TestCloth();
    TestState();
    TestFlippedTriangles(character);
    MeasureDenseCharacter();
  }
} // namespace

/// GoreTest [kernel|scene]: one half of the tests, so both can run side by side. Without it, all of them.
int main(int argc, const char** argv)
{
  plStartup::StartupCoreSystems();
  plGlobalLog::AddLogWriter(plLogWriter::Console::LogMessageHandler);

  const plStringView sHalf = argc > 1 ? argv[1] : "";
  if (sHalf != "scene")
    RunAll();
  if (sHalf != "kernel")
    TestScene();

  std::printf("%u checks, %u failed\n", s_uiChecks, s_uiFailures);
  std::fflush(stdout);

  plStartup::ShutdownCoreSystems();
  return static_cast<int>(s_uiFailures);
}

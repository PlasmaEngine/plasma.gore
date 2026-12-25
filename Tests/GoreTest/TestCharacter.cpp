#include <GoreTest/GoreTestPCH.h>

#include <GoreTest/TestCharacter.h>

#include <Foundation/Math/Math.h>
#include <GorePlugin/Kernel/GoreMath.h>

namespace
{
  struct TestBone
  {
    const char* m_szName;
    plInt32 m_iParent;
    plVec3 m_vA, m_vB;
    float m_fRadius;
  };

  /// Side, up, front to front, side, up.
  plVec3 At(float fSide, float fUp, float fFront)
  {
    return plVec3(fFront, fSide, fUp);
  }

  const plHybridArray<TestBone, 20>& Bones()
  {
    static plHybridArray<TestBone, 20> s_Bones;
    if (!s_Bones.IsEmpty())
      return s_Bones;

    s_Bones.PushBack({"pelvis", -1, At(0, 0.96f, 0), At(0, 1.08f, 0), 0.12f});
    s_Bones.PushBack({"spine_01", 0, At(0, 1.08f, 0), At(0, 1.27f, 0), 0.12f});
    s_Bones.PushBack({"spine_02", 1, At(0, 1.27f, 0), At(0, 1.47f, -0.01f), 0.13f});
    s_Bones.PushBack({"neck_01", 2, At(0, 1.47f, -0.01f), At(0, 1.58f, 0.005f), 0.055f});
    s_Bones.PushBack({"head", 3, At(0, 1.58f, 0.005f), At(0, 1.80f, 0.02f), 0.09f});

    // every joint is followed by all that hang on it, as in an imported skeleton: the animation runtime keeps that order only
    const char* arms[2][3] = {{"upperarm_l", "lowerarm_l", "hand_l"}, {"upperarm_r", "lowerarm_r", "hand_r"}};
    for (plInt32 i = 0; i < 2; ++i)
    {
      const float s = i == 0 ? 1.0f : -1.0f;
      const plInt32 b = plInt32(s_Bones.GetCount());
      s_Bones.PushBack({arms[i][0], 2, At(0.185f * s, 1.425f, -0.01f), At(0.385f * s, 1.195f, -0.02f), 0.046f});
      s_Bones.PushBack({arms[i][1], b, At(0.385f * s, 1.195f, -0.02f), At(0.56f * s, 0.985f, 0.02f), 0.034f});
      s_Bones.PushBack({arms[i][2], b + 1, At(0.56f * s, 0.985f, 0.02f), At(0.655f * s, 0.86f, 0.045f), 0.03f});
    }

    const char* legs[2][3] = {{"thigh_l", "calf_l", "foot_l"}, {"thigh_r", "calf_r", "foot_r"}};
    for (plInt32 i = 0; i < 2; ++i)
    {
      const float s = i == 0 ? 1.0f : -1.0f;
      const plInt32 b = plInt32(s_Bones.GetCount());
      s_Bones.PushBack({legs[i][0], 0, At(0.095f * s, 0.93f, 0), At(0.125f * s, 0.51f, 0.01f), 0.075f});
      s_Bones.PushBack({legs[i][1], b, At(0.125f * s, 0.51f, 0.01f), At(0.145f * s, 0.09f, -0.02f), 0.045f});
      s_Bones.PushBack({legs[i][2], b + 1, At(0.145f * s, 0.09f, -0.02f), At(0.165f * s, 0.035f, 0.15f), 0.035f});
    }
    return s_Bones;
  }

  float SmoothMin(float a, float b, float k)
  {
    const float h = plMath::Max(k - plMath::Abs(a - b), 0.0f) / k;
    return plMath::Min(a, b) - h * h * k * 0.25f;
  }

  float RoundCone(const plVec3& p, const plVec3& a, const plVec3& b, float r1, float r2)
  {
    const plVec3 ba = b - a, pa = p - a;
    const float l2 = ba.GetLengthSquared(), rr = r1 - r2, a2 = l2 - rr * rr, il2 = 1.0f / l2, y = pa.Dot(ba), z = y - l2;
    const float x2 = (pa * l2 - ba * y).GetLengthSquared(), y2 = y * y * l2, z2 = z * z * l2, k = plMath::Sign(rr) * rr * rr * x2;
    if (plMath::Sign(z) * a2 * z2 > k)
      return plMath::Sqrt(x2 + z2) * il2 - r2;
    if (plMath::Sign(y) * a2 * y2 < k)
      return plMath::Sqrt(x2 + y2) * il2 - r1;
    return (plMath::Sqrt(x2 * a2 * il2) + y * rr) * il2 - r1;
  }

  float Ellipsoid(const plVec3& p, const plVec3& c, const plVec3& r)
  {
    const plVec3 q = p - c;
    const float k0 = plVec3(q.x / r.x, q.y / r.y, q.z / r.z).GetLength();
    const float k1 = plVec3(q.x / (r.x * r.x), q.y / (r.y * r.y), q.z / (r.z * r.z)).GetLength();
    return k1 < 1e-9f ? -plMath::Min(r.x, r.y, r.z) : k0 * (k0 - 1.0f) / k1;
  }

  struct TestLimb
  {
    plVec3 a, b;
    float r1, r2;
  };

  const plHybridArray<TestLimb, 48>& Limbs()
  {
    static plHybridArray<TestLimb, 48> s_Limbs;
    if (!s_Limbs.IsEmpty())
      return s_Limbs;

    for (float s : {1.0f, -1.0f})
    {
      auto Add = [&](float ax, float ay, float az, float bx, float by, float bz, float r1, float r2)
      { s_Limbs.PushBack({At(ax * s, ay, az), At(bx * s, by, bz), r1, r2}); };

      Add(0.165f, 1.43f, -0.012f, 0.21f, 1.40f, -0.012f, 0.062f, 0.058f);
      Add(0.185f, 1.425f, -0.01f, 0.385f, 1.195f, -0.02f, 0.054f, 0.038f);
      Add(0.25f, 1.35f, 0.008f, 0.32f, 1.27f, 0.0f, 0.036f, 0.030f);
      Add(0.385f, 1.195f, -0.02f, 0.44f, 1.13f, -0.008f, 0.039f, 0.041f);
      Add(0.44f, 1.13f, -0.008f, 0.56f, 0.985f, 0.02f, 0.041f, 0.024f);
      Add(0.56f, 0.985f, 0.02f, 0.60f, 0.925f, 0.032f, 0.025f, 0.036f);
      for (plInt32 f = 0; f < 4; ++f)
      {
        const float d = plMath::Abs(f - 1.4f) * 0.006f;
        Add(0.603f + f * 0.004f, 0.915f, 0.012f + f * 0.017f, 0.652f - d, 0.835f + d, 0.014f + f * 0.019f, 0.0125f, 0.009f);
      }
      Add(0.585f, 0.945f, 0.05f, 0.615f, 0.89f, 0.093f, 0.014f, 0.010f);
      Add(0.095f, 0.92f, 0, 0.125f, 0.51f, 0.01f, 0.092f, 0.052f);
      Add(0.105f, 0.80f, 0.025f, 0.12f, 0.62f, 0.028f, 0.062f, 0.045f);
      Add(0.125f, 0.51f, 0.014f, 0.13f, 0.47f, 0.006f, 0.050f, 0.047f);
      Add(0.13f, 0.42f, -0.022f, 0.14f, 0.25f, -0.022f, 0.054f, 0.036f);
      Add(0.127f, 0.50f, 0.01f, 0.145f, 0.09f, -0.02f, 0.045f, 0.031f);
      Add(0.145f, 0.055f, -0.035f, 0.16f, 0.045f, 0.085f, 0.037f, 0.034f);
      Add(0.16f, 0.04f, 0.085f, 0.168f, 0.03f, 0.155f, 0.036f, 0.024f);
      Add(0.075f, 0.93f, -0.055f, 0.085f, 0.88f, -0.05f, 0.075f, 0.07f);
    }
    return s_Limbs;
  }

  float Body(const plVec3& p)
  {
    float d = Ellipsoid(p, At(0, 1.33f, -0.012f), At(0.185f, 0.19f, 0.118f));
    d = SmoothMin(d, Ellipsoid(p, At(0, 1.10f, 0), At(0.142f, 0.20f, 0.098f)), 0.09f);
    d = SmoothMin(d, Ellipsoid(p, At(0, 0.965f, -0.008f), At(0.165f, 0.125f, 0.112f)), 0.07f);
    d = SmoothMin(d, Ellipsoid(p, At(0.078f, 1.355f, 0.072f), At(0.085f, 0.062f, 0.045f)), 0.035f);
    d = SmoothMin(d, Ellipsoid(p, At(-0.078f, 1.355f, 0.072f), At(0.085f, 0.062f, 0.045f)), 0.035f);
    d = SmoothMin(d, RoundCone(p, At(-0.15f, 1.455f, -0.02f), At(0.15f, 1.455f, -0.02f), 0.047f, 0.0469f), 0.06f);
    for (const TestLimb& l : Limbs())
    {
      if (plMath::Abs(p.y) < 0.02f || (p.y > 0) == (l.a.y > 0))
        d = SmoothMin(d, RoundCone(p, l.a, l.b, l.r1, l.r2), l.r1 < 0.02f ? 0.012f : 0.032f);
    }
    d = SmoothMin(d, RoundCone(p, At(0, 1.46f, -0.018f), At(0, 1.60f, 0), 0.062f, 0.054f), 0.05f);

    float h = Ellipsoid(p, At(0, 1.705f, 0.008f), At(0.077f, 0.105f, 0.098f));
    h = SmoothMin(h, Ellipsoid(p, At(0, 1.635f, 0.042f), At(0.050f, 0.055f, 0.052f)), 0.045f);
    return SmoothMin(d, h, 0.03f);
  }

  /// A closed layer 12 mm off the skin of the trunk and the upper arms.
  float Shirt(const plVec3& p)
  {
    const float fSkin = Body(p);
    const float fLayer = plMath::Abs(fSkin - 0.012f) - 0.004f;
    const float fBottom = 0.95f - p.z, fTop = p.z - 1.46f, fSleeve = plMath::Abs(p.y) - 0.33f;
    return plMath::Max(fLayer, plMath::Max(fBottom, fTop, fSleeve));
  }

  using Field = float (*)(const plVec3&);

  void Mesh(Field field, float h, plUInt16 uiSubMesh, plGoreBody::Source& ref_source)
  {
    const plVec3 lo = At(-0.75f, -0.05f, -0.25f), hi = At(0.75f, 1.90f, 0.30f);
    const plInt32 n[3] = {plInt32((hi.x - lo.x) / h) + 2, plInt32((hi.y - lo.y) / h) + 2, plInt32((hi.z - lo.z) / h) + 2};
    auto Id = [&](plInt32 x, plInt32 y, plInt32 z)
    { return plUInt32(x + n[0] * (y + n[1] * z)); };

    plDynamicArray<float> grid;
    grid.SetCountUninitialized(n[0] * n[1] * n[2]);
    for (plInt32 z = 0; z < n[2]; ++z)
      for (plInt32 y = 0; y < n[1]; ++y)
        for (plInt32 x = 0; x < n[0]; ++x)
          grid[Id(x, y, z)] = field(lo + plVec3(x * h, y * h, z * h));

    plDynamicArray<plUInt32> cells;
    cells.SetCount(grid.GetCount(), plInvalidIndex);
    const plUInt32 uiFirst = ref_source.m_Positions.GetCount();

    for (plInt32 z = 0; z < n[2] - 1; ++z)
      for (plInt32 y = 0; y < n[1] - 1; ++y)
        for (plInt32 x = 0; x < n[0] - 1; ++x)
        {
          plVec3 vSum = plVec3::MakeZero();
          plUInt32 uiCount = 0;
          for (plUInt32 i = 0; i < 8; ++i)
            for (plUInt32 uiAxis = 0; uiAxis < 3; ++uiAxis)
            {
              const plUInt32 j = i | (1u << uiAxis);
              if (j == i)
                continue;
              const plVec3 ci(float(i & 1), float((i >> 1) & 1), float(i >> 2)), cj(float(j & 1), float((j >> 1) & 1), float(j >> 2));
              const float a = grid[Id(x + plInt32(ci.x), y + plInt32(ci.y), z + plInt32(ci.z))], b = grid[Id(x + plInt32(cj.x), y + plInt32(cj.y), z + plInt32(cj.z))];
              if ((a < 0) != (b < 0))
              {
                vSum += plMath::Lerp(ci, cj, a / (a - b));
                ++uiCount;
              }
            }
          if (uiCount > 0)
          {
            cells[Id(x, y, z)] = ref_source.m_Positions.GetCount();
            ref_source.m_Positions.PushBack(lo + (plVec3(float(x), float(y), float(z)) + vSum / float(uiCount)) * h);
          }
        }

    for (plInt32 z = 1; z < n[2] - 1; ++z)
      for (plInt32 y = 1; y < n[1] - 1; ++y)
        for (plInt32 x = 1; x < n[0] - 1; ++x)
          for (plInt32 uiAxis = 0; uiAxis < 3; ++uiAxis)
          {
            plInt32 q[3] = {0, 0, 0}, u[3] = {0, 0, 0}, v[3] = {0, 0, 0};
            q[uiAxis] = 1;
            u[(uiAxis + 1) % 3] = 1;
            v[(uiAxis + 2) % 3] = 1;
            const bool bIn = grid[Id(x, y, z)] < 0, bNext = grid[Id(x + q[0], y + q[1], z + q[2])] < 0;
            if (bIn == bNext)
              continue;
            const plUInt32 A = cells[Id(x, y, z)], B = cells[Id(x - u[0], y - u[1], z - u[2])], C = cells[Id(x - u[0] - v[0], y - u[1] - v[1], z - u[2] - v[2])], D = cells[Id(x - v[0], y - v[1], z - v[2])];
            const plUInt32 quad[2][6] = {{A, C, B, A, D, C}, {A, B, C, A, C, D}};
            for (plUInt32 i : quad[bIn])
              ref_source.m_Indices.PushBack(i);
            ref_source.m_SubMeshes.PushBack(uiSubMesh);
            ref_source.m_SubMeshes.PushBack(uiSubMesh);
          }

    for (plUInt32 i = uiFirst; i < ref_source.m_Positions.GetCount(); ++i)
    {
      const plVec3 p = ref_source.m_Positions[i];
      const float e = 0.002f;
      plVec3 vNormal(field(p + plVec3(e, 0, 0)) - field(p - plVec3(e, 0, 0)), field(p + plVec3(0, e, 0)) - field(p - plVec3(0, e, 0)), field(p + plVec3(0, 0, e)) - field(p - plVec3(0, 0, e)));
      ref_source.m_Normals.PushBack(plGoreMath::SafeNormalized(vNormal, plVec3(0, 0, 1)));
    }
  }

  void Skin(plGoreBody::Source& ref_source)
  {
    const auto& bones = Bones();
    for (const plVec3& p : ref_source.m_Positions)
    {
      plHybridArray<float, 20> d;
      plUInt32 m = 0;
      for (plUInt32 b = 0; b < bones.GetCount(); ++b)
      {
        const bool bOtherSide = plMath::Abs(bones[b].m_vA.y) > 0.01f && (bones[b].m_vA.y > 0) != (p.y > 0);
        d.PushBack(bOtherSide ? 9.0f : plGoreMath::SegmentDistance(p, bones[b].m_vA, bones[b].m_vB) - bones[b].m_fRadius);
        if (d[b] < d[m])
          m = b;
      }

      plHybridArray<plVec2, 20> w;
      for (plUInt32 b = 0; b < bones.GetCount(); ++b)
      {
        if (b == m || bones[b].m_iParent == plInt32(m) || bones[m].m_iParent == plInt32(b))
          w.PushBack(plVec2(::expf(-(d[b] - d[m]) / 0.012f), float(b)));
      }
      w.Sort([](const plVec2& a, const plVec2& b)
        { return a.x > b.x; });

      float fSum = 0.0f;
      for (plUInt32 k = 0; k < plMath::Min(4u, w.GetCount()); ++k)
        fSum += w[k].x;
      for (plUInt32 k = 0; k < 4; ++k)
      {
        ref_source.m_Bones.PushBack(k < w.GetCount() ? plUInt16(w[k].y) : plUInt16(m));
        ref_source.m_Weights.PushBack(k < w.GetCount() ? w[k].x / fSum : 0.0f);
      }
    }
  }
} // namespace

void TestCharacter::Create(float fCell, bool bFlipped, bool bShirt, bool bClothShirt)
{
  plGoreBody::Source source;
  Mesh(&Body, fCell, 0, source);
  if (bShirt)
    Mesh(&Shirt, plMath::Min(fCell, 0.006f), 1, source);
  Skin(source);

  if (bFlipped)
  {
    for (plUInt32 t = 0; t < source.m_Indices.GetCount(); t += 3)
      plMath::Swap(source.m_Indices[t], source.m_Indices[t + 1]);
  }

  plDynamicArray<plGoreAnatomy::Joint> joints;
  plDynamicArray<float> share;
  for (const TestBone& bone : Bones())
  {
    plGoreAnatomy::Joint& joint = joints.ExpandAndGetRef();
    joint.m_sName.Assign(bone.m_szName);
    joint.m_uiParent = bone.m_iParent < 0 ? plUInt16(0xFFFF) : plUInt16(bone.m_iParent);
    source.m_JointPositions.PushBack(bone.m_vA);
    source.m_BoneToJoint.PushBack(plUInt16(source.m_BoneToJoint.GetCount()));
    m_JointNames.PushBack(bone.m_szName);
    share.PushBack(1.0f / Bones().GetCount());
  }

  if (bClothShirt)
  {
    source.m_WholeSubMeshes.PushBack(false);
    source.m_WholeSubMeshes.PushBack(true);
  }

  m_pAnatomy = PL_DEFAULT_NEW(plGoreAnatomy);
  m_pAnatomy->Build(joints, source.m_JointPositions, share);

  m_Source = source;
  m_pBody = PL_DEFAULT_NEW(plGoreBody);
  m_pBody->Build(std::move(source), m_pAnatomy);
}

plUInt32 TestCharacter::FindLimb(const char* szJoint) const
{
  const plUInt16 uiJoint = m_pAnatomy->FindJoint(plTempHashedString(szJoint));
  return uiJoint == 0xFFFF ? plInvalidIndex : m_pAnatomy->FindLimb(uiJoint);
}

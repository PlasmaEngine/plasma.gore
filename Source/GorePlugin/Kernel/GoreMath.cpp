#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Kernel/GoreMath.h>

namespace
{
  PL_ALWAYS_INLINE float GoreLatticeValue(plInt32 x, plInt32 y, plInt32 z)
  {
    plUInt32 h = plUInt32(x) * 374761393u + plUInt32(y) * 668265263u + plUInt32(z) * 1274126177u;
    h = (h ^ (h >> 13)) * 1274126177u;

    return float((h ^ (h >> 16)) & 0xFFFFFF) * (1.0f / 16777215.0f);
  }

  PL_ALWAYS_INLINE float GoreFade(float t)
  {
    return t * t * (3.0f - 2.0f * t);
  }

  /// Adds one weighted entry to a small list of unique keys.
  template <typename T, plUInt32 N>
  void GoreAccumulate(T (&keys)[N], float (&weights)[N], plUInt32& inout_uiCount, T key, float fWeight)
  {
    if (fWeight <= 0.0f)
      return;

    for (plUInt32 i = 0; i < inout_uiCount; ++i)
    {
      if (keys[i] == key)
      {
        weights[i] += fWeight;
        return;
      }
    }

    if (inout_uiCount < N)
    {
      keys[inout_uiCount] = key;
      weights[inout_uiCount] = fWeight;
      ++inout_uiCount;
    }
  }

  /// Copies the strongest entries, strongest first, with weights that add up to one.
  template <typename T, plUInt32 N, plUInt32 Max>
  void GoreKeepStrongest(T (&keys)[N], float (&weights)[N], plUInt32 uiCount, T (&out_keys)[Max], float (&out_weights)[Max])
  {
    float fSum = 0.0f;

    for (plUInt32 uiSlot = 0; uiSlot < Max; ++uiSlot)
    {
      plUInt32 uiBest = plInvalidIndex;
      for (plUInt32 i = 0; i < uiCount; ++i)
      {
        if (weights[i] > 0.0f && (uiBest == plInvalidIndex || weights[i] > weights[uiBest]))
          uiBest = i;
      }

      if (uiBest == plInvalidIndex)
      {
        out_keys[uiSlot] = uiSlot > 0 ? out_keys[0] : T(0);
        out_weights[uiSlot] = 0.0f;
        continue;
      }

      out_keys[uiSlot] = keys[uiBest];
      out_weights[uiSlot] = weights[uiBest];
      fSum += weights[uiBest];
      weights[uiBest] = 0.0f;
    }

    if (fSum > 0.0f)
    {
      for (plUInt32 uiSlot = 0; uiSlot < Max; ++uiSlot)
      {
        out_weights[uiSlot] /= fSum;
      }
    }
  }
} // namespace

float plGoreMath::Noise(const plVec3& p)
{
  const float fx = plMath::Floor(p.x), fy = plMath::Floor(p.y), fz = plMath::Floor(p.z);
  const plInt32 x = plInt32(fx), y = plInt32(fy), z = plInt32(fz);
  const float u = GoreFade(p.x - fx), v = GoreFade(p.y - fy), w = GoreFade(p.z - fz);

  const float x00 = plMath::Lerp(GoreLatticeValue(x, y, z), GoreLatticeValue(x + 1, y, z), u);
  const float x10 = plMath::Lerp(GoreLatticeValue(x, y + 1, z), GoreLatticeValue(x + 1, y + 1, z), u);
  const float x01 = plMath::Lerp(GoreLatticeValue(x, y, z + 1), GoreLatticeValue(x + 1, y, z + 1), u);
  const float x11 = plMath::Lerp(GoreLatticeValue(x, y + 1, z + 1), GoreLatticeValue(x + 1, y + 1, z + 1), u);

  return plMath::Lerp(plMath::Lerp(x00, x10, v), plMath::Lerp(x01, x11, v), w) * 2.0f - 1.0f;
}

float plGoreMath::TornEdge(const plVec3& p, float fScale)
{
  return Noise(p * (95.0f / fScale)) + 0.5f * Noise(p * (260.0f / fScale));
}

float plGoreMath::TriangleDistanceSquared(const plVec3& p, const plVec3& a, const plVec3& b, const plVec3& c)
{
  const plVec3 ab = b - a, ac = c - a, ap = p - a;

  const float d1 = ab.Dot(ap), d2 = ac.Dot(ap);
  if (d1 <= 0.0f && d2 <= 0.0f)
    return ap.GetLengthSquared();

  const float fAbAb = ab.GetLengthSquared(), fAbAc = ab.Dot(ac), fAcAc = ac.GetLengthSquared();
  const float d3 = d1 - fAbAb, d4 = d2 - fAbAc;
  if (d3 >= 0.0f && d4 <= d3)
    return (p - b).GetLengthSquared();

  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    return (ap - ab * (d1 / (d1 - d3))).GetLengthSquared();

  const float d5 = d1 - fAbAc, d6 = d2 - fAcAc;
  if (d6 >= 0.0f && d5 <= d6)
    return (p - c).GetLengthSquared();

  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    return (ap - ac * (d2 / (d2 - d6))).GetLengthSquared();

  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f)
    return (p - (b + (c - b) * ((d4 - d3) / (d4 - d3 + d5 - d6)))).GetLengthSquared();

  const float fSum = va + vb + vc;
  if (fSum <= 0.0f)
    return ap.GetLengthSquared();

  return (ap - ab * (vb / fSum) - ac * (vc / fSum)).GetLengthSquared();
}

void plGoreMath::MakeBasis(const plVec3& vNormal, plVec3& out_vU, plVec3& out_vV)
{
  const plVec3 vHelper = plMath::Abs(vNormal.z) < 0.9f ? plVec3(0, 0, 1) : plVec3(1, 0, 0);

  out_vU = SafeNormalized(vNormal.CrossRH(vHelper), plVec3(1, 0, 0));
  out_vV = vNormal.CrossRH(out_vU);
}

plGoreVertex plGoreMath::Mix(const plGoreVertex& a, const plGoreVertex& b, float t)
{
  const float s = 1.0f - t;

  plGoreVertex r;
  r.m_vPosition = a.m_vPosition * s + b.m_vPosition * t;
  r.m_vNormal = SafeNormalized(a.m_vNormal * s + b.m_vNormal * t, a.m_vNormal);
  r.m_vLocal = a.m_vLocal * s + b.m_vLocal * t;
  r.m_fValue = a.m_fValue * s + b.m_fValue * t;

  plUInt32 sources[6];
  float sourceWeights[6];
  plUInt32 uiSources = 0;

  for (plUInt32 i = 0; i < 3; ++i)
    GoreAccumulate(sources, sourceWeights, uiSources, a.m_uiSource[i], a.m_fSourceWeight[i] * s);
  for (plUInt32 i = 0; i < 3; ++i)
    GoreAccumulate(sources, sourceWeights, uiSources, b.m_uiSource[i], b.m_fSourceWeight[i] * t);

  GoreKeepStrongest(sources, sourceWeights, uiSources, r.m_uiSource, r.m_fSourceWeight);

  plUInt16 bones[8];
  float boneWeights[8];
  plUInt32 uiBones = 0;

  for (plUInt32 i = 0; i < 4; ++i)
    GoreAccumulate(bones, boneWeights, uiBones, a.m_uiBone[i], a.m_fBoneWeight[i] * s);
  for (plUInt32 i = 0; i < 4; ++i)
    GoreAccumulate(bones, boneWeights, uiBones, b.m_uiBone[i], b.m_fBoneWeight[i] * t);

  GoreKeepStrongest(bones, boneWeights, uiBones, r.m_uiBone, r.m_fBoneWeight);
  return r;
}

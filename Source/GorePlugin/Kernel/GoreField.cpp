#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Kernel/GoreField.h>
#include <GorePlugin/Kernel/GoreMath.h>

plGoreField::plGoreField(plArrayPtr<const plGoreShape> shapes, plArrayPtr<const plGoreInnerBone> bones)
{
  m_Shapes = shapes;
  m_Bones = bones;
}

plGoreShape plGoreField::MakeShape(const Hit& hit)
{
  // a hit that grazes the skin still goes in
  const plVec3 vInto = plGoreMath::SafeNormalized(hit.m_vDirection * 0.7f - hit.m_vNormal * 0.5f, -hit.m_vNormal);

  plGoreShape s;
  s.m_fRadius = hit.m_fWidth * 0.5f;
  s.m_fRoughness = s.m_fRadius;
  s.m_fSeed = hit.m_fSeed;
  s.m_uiId = hit.m_uiId;
  s.m_bBreaksBone = hit.m_bBreaksBone;
  s.m_bWall = hit.m_bWall;
  s.m_vStart = hit.m_vPosition;
  s.m_vHalfLength.SetZero();

  float fDepth = hit.m_fDepth - s.m_fRadius;

  // shallower than half its width: the edge of a bigger ball
  if (fDepth < 0.0f)
  {
    const float fBowl = plMath::Max(hit.m_fDepth, hit.m_fWidth * 0.1f);
    const float fRadius = (s.m_fRadius * s.m_fRadius + fBowl * fBowl) / (2.0f * fBowl);

    s.m_vStart += vInto * (fBowl - fRadius);
    s.m_fRadius = fRadius;
    s.m_fRoughness = fBowl;
    fDepth = 0.0f;
  }

  s.m_vEnd = s.m_vStart + vInto * fDepth;

  if (hit.m_fLength > hit.m_fWidth * 1.05f)
  {
    plVec3 u, v;
    plGoreMath::MakeBasis(vInto, u, v);

    const plAngle angle = plAngle::MakeFromRadian(hit.m_fSeed);
    const plVec3 vFree = u * plMath::Cos(angle) + v * plMath::Sin(angle);
    const plVec3 vBlade = plGoreMath::SafeNormalized(hit.m_vBlade - vInto * hit.m_vBlade.Dot(vInto), vFree);

    s.m_vHalfLength = vBlade * ((hit.m_fLength - hit.m_fWidth) * 0.5f);
  }

  return s;
}

float plGoreField::GetShapeDistance(const plVec3& vPosition, const plGoreShape& s)
{
  if (!s.IsSlash())
    return plGoreMath::SegmentDistance(vPosition, s.m_vStart, s.m_vEnd) - s.m_fRadius;

  // sweep the bar along the blade; it gets thinner toward both ends
  const float t = plMath::Clamp((vPosition - s.m_vStart).Dot(s.m_vHalfLength) / s.m_vHalfLength.GetLengthSquared(), -1.0f, 1.0f);

  return plGoreMath::SegmentDistance(vPosition - s.m_vHalfLength * t, s.m_vStart, s.m_vEnd) - s.m_fRadius * (1.0f - 0.5f * t * t);
}

float plGoreField::GetBoneDistance(const plVec3& vPosition, plArrayPtr<const plGoreInnerBone> bones)
{
  float fBest = plMath::MaxValue<float>();
  for (const plGoreInnerBone& bone : bones)
  {
    fBest = plMath::Min(fBest, plGoreMath::SegmentDistance(vPosition, bone.m_vA, bone.m_vB) - bone.m_fRadius);
  }

  return fBest;
}

float plGoreField::Evaluate(const plVec3& p) const
{
  float fResult = 1e9f;
  float fBoneDistance = 0.0f;
  bool bBoneKnown = false;

  for (const plGoreShape& s : m_Shapes)
  {
    const float fBase = GetShapeDistance(p, s);

    if (fBase > s.m_fRadius * 0.6f || fBase > fResult)
    {
      fResult = plMath::Min(fResult, fBase);
      continue;
    }

    const float fInvRadius = 1.0f / s.m_fRadius;
    float fDistance = fBase + s.m_fRoughness * (0.30f * plGoreMath::Noise(p * (1.3f * fInvRadius) + plVec3(s.m_fSeed, 0, 0)) + 0.10f * plGoreMath::Noise(p * (3.4f * fInvRadius) + plVec3(0, s.m_fSeed, 0)));

    if (!m_Bones.IsEmpty() && !s.m_bBreaksBone)
    {
      if (!bBoneKnown)
      {
        fBoneDistance = GetBoneDistance(p, m_Bones);
        bBoneKnown = true;
      }

      fDistance = plMath::Max(fDistance, -fBoneDistance);
    }

    fResult = plMath::Min(fResult, fDistance);
  }

  return fResult;
}

plBoundingBox plGoreField::GetReach(const plGoreShape& s)
{
  const plVec3 vLength(plMath::Abs(s.m_vHalfLength.x), plMath::Abs(s.m_vHalfLength.y), plMath::Abs(s.m_vHalfLength.z));
  const plVec3 vMargin = vLength + plVec3(s.m_fRadius * 1.45f + 0.022f);

  return plBoundingBox::MakeFromMinMax(s.m_vStart.CompMin(s.m_vEnd) - vMargin, s.m_vStart.CompMax(s.m_vEnd) + vMargin);
}

bool plGoreField::IsSwallowed(const plGoreShape& shape, plArrayPtr<const plGoreShape> shapes)
{
  for (const plGoreShape& other : shapes)
  {
    if (&other == &shape || other.m_fRadius <= shape.m_fRadius)
      continue;

    const float fDepth = -shape.m_fRadius * 1.4f - other.m_fRadius * 0.4f;

    if (GetShapeDistance(shape.m_vStart - shape.m_vHalfLength, other) < fDepth && GetShapeDistance(shape.m_vStart + shape.m_vHalfLength, other) < fDepth &&
        GetShapeDistance(shape.m_vEnd - shape.m_vHalfLength, other) < fDepth && GetShapeDistance(shape.m_vEnd + shape.m_vHalfLength, other) < fDepth)
      return true;
  }

  return false;
}

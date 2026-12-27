#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Kernel/GoreBody.h>
#include <GorePlugin/Kernel/GoreLimbCutter.h>
#include <GorePlugin/Kernel/GoreMath.h>

namespace
{
  constexpr float s_fGoreHumanSize = 1.8f;

  /// Distance between the sample points of a slice, relative to a human.
  constexpr float s_fGoreSliceStep = 0.0117f;

  constexpr plUInt32 s_uiGoreSlicesPerLimb = 8;
} // namespace

void plGoreBody::Build(Source&& source, const plSharedPtr<const plGoreAnatomy>& pAnatomy)
{
  m_Source = std::move(source);
  m_pAnatomy = pAnatomy;

  m_Bounds = plBoundingBox::MakeInvalid();
  for (const plVec3& vPosition : m_Source.m_Positions)
    m_Bounds.ExpandToInclude(vPosition);

  // the skeleton gives the size of the character; one mesh of it may be only a glove
  plBoundingBox skeleton = m_Bounds;
  for (const plVec3& vPosition : m_Source.m_JointPositions)
    skeleton.ExpandToInclude(vPosition);

  const plVec3 vExtents = skeleton.IsValid() ? skeleton.GetExtents() : plVec3(s_fGoreHumanSize);
  const float fSize = plMath::Max(vExtents.x, vExtents.y, vExtents.z, 0.01f);
  m_fScale = fSize / s_fGoreHumanSize;

  FixWinding();
  WeldVertices();

  m_Surface.Build(m_Source.m_Positions, m_Source.m_Indices, fSize);

  FindInnerBones();
  FindCutPlaces();

  m_LimbSlices.SetCount(m_pAnatomy->GetLimbs().GetCount());
}

void plGoreBody::FixWinding()
{
  float fAgreement = 0.0f;

  for (plUInt32 t = 0; t < m_Source.m_Indices.GetCount(); t += 3)
  {
    const plUInt32 a = m_Source.m_Indices[t], b = m_Source.m_Indices[t + 1], c = m_Source.m_Indices[t + 2];
    const plVec3 vNormal = (m_Source.m_Positions[b] - m_Source.m_Positions[a]).CrossRH(m_Source.m_Positions[c] - m_Source.m_Positions[a]);

    fAgreement += vNormal.Dot(m_Source.m_Normals[a] + m_Source.m_Normals[b] + m_Source.m_Normals[c]);
  }

  m_bWindingFlipped = fAgreement < 0.0f;
  if (!m_bWindingFlipped)
    return;

  for (plUInt32 t = 0; t < m_Source.m_Indices.GetCount(); t += 3)
    plMath::Swap(m_Source.m_Indices[t + 1], m_Source.m_Indices[t + 2]);
}

void plGoreBody::WeldVertices()
{
  const float fInvStep = 1.0f / (3e-5f * s_fGoreHumanSize * m_fScale);
  const plVec3 vOrigin = m_Bounds.IsValid() ? m_Bounds.m_vMin : plVec3::MakeZero();

  plHashTable<plUInt64, plUInt32> cells;
  cells.Reserve(m_Source.m_Positions.GetCount());
  m_WeldIds.SetCountUninitialized(m_Source.m_Positions.GetCount());

  for (plUInt32 v = 0; v < m_WeldIds.GetCount(); ++v)
  {
    const plVec3 p = (m_Source.m_Positions[v] - vOrigin) * fInvStep;
    const plUInt64 uiKey = plUInt64(p.x + 0.5f) << 42 | plUInt64(p.y + 0.5f) << 21 | plUInt64(p.z + 0.5f);

    bool bExisted = false;
    plUInt32& uiId = cells.FindOrAdd(uiKey, &bExisted);
    if (!bExisted)
      uiId = m_uiWeldCount++;

    m_WeldIds[v] = uiId;
  }
}

plGoreVertex plGoreBody::MakeVertex(plUInt32 v) const
{
  plGoreVertex r;
  r.m_vPosition = m_Source.m_Positions[v];
  r.m_vNormal = m_Source.m_Normals[v];
  r.m_uiSource[0] = r.m_uiSource[1] = r.m_uiSource[2] = v;
  r.m_fSourceWeight[0] = 1.0f;
  r.m_fSourceWeight[1] = r.m_fSourceWeight[2] = 0.0f;

  for (plUInt32 k = 0; k < 4; ++k)
  {
    r.m_uiBone[k] = m_Source.m_Bones[v * 4 + k];
    r.m_fBoneWeight[k] = m_Source.m_Weights[v * 4 + k];
  }

  r.m_vLocal.SetZero();
  r.m_fValue = 1.0f;
  return r;
}

//////////////////////////////////////////////////////////////////////////

void plGoreBody::FindInnerBones()
{
  const plArrayPtr<const plGoreAnatomy::Joint> joints = m_pAnatomy->GetJoints();
  const plDynamicArray<plVec3>& positions = m_Source.m_JointPositions;

  auto AddBone = [&](const plVec3& a, const plVec3& b, float fShare)
  {
    const plVec3 vMiddle = plMath::Lerp(a, b, 0.5f);
    if (!m_Surface.IsInside(vMiddle))
      return;

    plGoreInnerBone& bone = m_InnerBones.ExpandAndGetRef();
    bone.m_vA = a;
    bone.m_vB = b;
    bone.m_fRadius = plMath::Clamp(m_Surface.GetDistance(vMiddle, 0.14f * m_fScale) * fShare, 0.006f * m_fScale, 0.024f * m_fScale);
  };

  for (plUInt32 uiLimb = 0; uiLimb < m_pAnatomy->GetLimbs().GetCount(); ++uiLimb)
  {
    AddBone(GetLimbStart(uiLimb), GetLimbEnd(uiLimb), m_pAnatomy->GetLimbs()[uiLimb].m_Kind == plGoreLimbKind::Head ? 0.34f : 0.30f);
  }

  for (plUInt32 i = 0; i < joints.GetCount(); ++i)
  {
    const plGoreRole::Enum role = joints[i].m_Role;
    if ((role != plGoreRole::Spine && role != plGoreRole::Neck) || joints[i].m_uiParent == 0xFFFF)
      continue;

    const plGoreRole::Enum parentRole = joints[joints[i].m_uiParent].m_Role;
    if (parentRole == plGoreRole::Spine || parentRole == plGoreRole::Pelvis)
      AddBone(positions[joints[i].m_uiParent], positions[i], 0.30f);
  }

  // the skull fills most of the head
  for (plUInt32 i = 0; i < joints.GetCount(); ++i)
  {
    if (joints[i].m_Role != plGoreRole::Head)
      continue;

    plBoundingBox head = plBoundingBox::MakeInvalid();
    for (plUInt32 v = 0; v < m_Source.m_Positions.GetCount(); ++v)
    {
      const plUInt16 uiJoint = m_Source.m_Weights[v * 4] > 0.5f ? m_Source.m_BoneToJoint[m_Source.m_Bones[v * 4]] : plUInt16(0xFFFF);
      if (uiJoint != 0xFFFF && m_pAnatomy->IsBelow(uiJoint, static_cast<plUInt16>(i)))
        head.ExpandToInclude(m_Source.m_Positions[v]);
    }

    if (head.IsValid() && m_Surface.IsInside(head.GetCenter()))
    {
      plGoreInnerBone& skull = m_InnerBones.ExpandAndGetRef();
      skull.m_vA = skull.m_vB = head.GetCenter();
      skull.m_fRadius = m_Surface.GetDistance(head.GetCenter(), 0.2f * m_fScale) * 0.8f;

      m_HeadSlice.m_vNormal = plVec3(0, 0, 1);
      FloodSlice(head.GetCenter(), m_HeadSlice.m_vNormal, 13, m_HeadSlice.m_Points);
    }
    break;
  }

  AddRibs();
}

float plGoreBody::CastInside(const plVec3& vOrigin, const plVec3& vDirection, float fMaxDistance) const
{
  float t = 0.0f;
  for (plUInt32 uiStep = 0; uiStep < 24 && t < fMaxDistance; ++uiStep)
  {
    const plVec3 p = vOrigin + vDirection * t;
    if (!m_Surface.IsInside(p))
      break;

    const float fDistance = m_Surface.GetDistance(p, 0.3f * m_fScale);
    if (fDistance < 0.003f * m_fScale)
      break;

    t += fDistance;
  }

  return plMath::Min(t, fMaxDistance);
}

void plGoreBody::AddRibs()
{
  const plArrayPtr<const plGoreAnatomy::Joint> joints = m_pAnatomy->GetJoints();
  const plDynamicArray<plVec3>& positions = m_Source.m_JointPositions;

  plUInt32 uiFirstSpine = plInvalidIndex, uiNeck = plInvalidIndex;
  plHybridArray<plUInt32, 4> shoulders;

  for (plUInt32 i = 0; i < joints.GetCount(); ++i)
  {
    if (joints[i].m_Role == plGoreRole::Spine && uiFirstSpine == plInvalidIndex)
      uiFirstSpine = i;
    if (joints[i].m_Role == plGoreRole::Neck && uiNeck == plInvalidIndex)
      uiNeck = i;
    if (joints[i].m_Role == plGoreRole::UpperArm && m_pAnatomy->FindLimb(static_cast<plUInt16>(i)) != 0xFFFF)
      shoulders.PushBack(i);
  }

  if (uiFirstSpine == plInvalidIndex || uiNeck == plInvalidIndex || shoulders.GetCount() < 2)
    return;

  const float S = m_fScale;
  const plVec3 vBase = plMath::Lerp(positions[uiFirstSpine], positions[uiNeck], 0.30f);
  const plVec3 vTop = plMath::Lerp(positions[uiFirstSpine], positions[uiNeck], 0.96f);
  const plVec3 vUp = plGoreMath::SafeNormalized(vTop - vBase, plVec3(0, 0, 1));

  plVec3 vSide = positions[shoulders[0]] - positions[shoulders[1]];
  vSide = plGoreMath::SafeNormalized(vSide - vUp * vSide.Dot(vUp), plVec3(0, 1, 0));

  // the spine lies near the back, so the front is where there is more body
  plVec3 vFront = vSide.CrossRH(vUp);
  const plVec3 vMiddle = plMath::Lerp(vBase, vTop, 0.5f);
  if (CastInside(vMiddle, vFront, 0.4f * S) < CastInside(vMiddle, -vFront, 0.4f * S))
    vFront = -vFront;

  auto AddThin = [&](const plVec3& a, const plVec3& b, float fRadius)
  {
    if ((a - b).GetLength() < 0.13f * S)
      m_InnerBones.PushBack({a, b, fRadius * S});
  };

  constexpr plUInt32 uiPairs = 6;
  constexpr plUInt32 uiSteps = 7;

  plVec3 vSternum = plVec3::MakeZero();
  bool bSternum = false;

  for (plUInt32 uiPair = 0; uiPair < uiPairs; ++uiPair)
  {
    const plVec3 vSpine = plMath::Lerp(vBase, vTop, float(uiPair) / (uiPairs - 1));

    if (uiPair > 1)
    {
      const plVec3 vFrom = vSpine - vUp * (0.032f * S);
      const plVec3 p = vFrom + vFront * plMath::Max(0.02f * S, CastInside(vFrom, vFront, 0.17f * S) - 0.021f * S);
      if (bSternum)
        AddThin(vSternum, p, 0.011f);
      vSternum = p;
      bSternum = true;
    }

    for (float fSide : {1.0f, -1.0f})
    {
      plVec3 vLast = plVec3::MakeZero();
      for (plUInt32 k = 0; k <= uiSteps; ++k)
      {
        const float t = float(k) / uiSteps;
        const float fAngle = (0.12f + 0.80f * t) * 3.14159265f;
        const plVec3 vDirection = (vSide * (::sinf(fAngle) * fSide) - vFront * ::cosf(fAngle)).GetNormalized();
        const plVec3 vFrom = vSpine + vUp * ((0.018f - 0.05f * t) * S);
        const plVec3 p = vFrom + vDirection * plMath::Max(0.02f * S, CastInside(vFrom, vDirection, 0.17f * S) - 0.019f * S);

        if (k > 0)
          AddThin(vLast, p, 0.0062f);
        if (k == uiSteps && bSternum)
          AddThin(p, vSternum, 0.0062f);

        vLast = p;
      }
    }
  }
}

//////////////////////////////////////////////////////////////////////////

void plGoreBody::FindCutPlaces()
{
  const plArrayPtr<const plGoreLimb> limbs = m_pAnatomy->GetLimbs();
  m_CutPlaces.SetCount(limbs.GetCount());

  constexpr plUInt32 uiPlaces = 13;

  plGoreCutField field;
  plGoreOutline outline;

  for (plUInt32 uiLimb = 0; uiLimb < limbs.GetCount(); ++uiLimb)
  {
    const plVec3 a = GetLimbStart(uiLimb), b = GetLimbEnd(uiLimb);

    float fFirst = 0.2f, fLast = 0.85f;
    if (limbs[uiLimb].m_Role == plGoreRole::Neck)
    {
      fFirst = -0.6f;
      fLast = 0.7f;
    }
    else if (limbs[uiLimb].m_Role == plGoreRole::UpperArm || limbs[uiLimb].m_Role == plGoreRole::Thigh)
    {
      fFirst = 0.28f;
    }

    plGoreCut cut;
    cut.m_vAxis = plGoreMath::SafeNormalized(b - a, plVec3(0, 0, 1));
    cut.m_uiJoint = limbs[uiLimb].m_uiJoint;
    cut.m_uiLimb = static_cast<plUInt16>(uiLimb);
    cut.m_uiBones = limbs[uiLimb].m_uiBones;
    cut.m_bCap = true;
    cut.m_fSeed = 0.0f;

    CutPlace& best = m_CutPlaces[uiLimb];

    for (plUInt32 i = 0; i < uiPlaces; ++i)
    {
      const float t = plMath::Lerp(fFirst, fLast, float(i) / (uiPlaces - 1));
      cut.m_vPoint = a + (b - a) * t;

      field.Build(*this, cut, false);
      if (!field.IsTouching())
        break;

      outline.Build(*this, cut, field);
      const plGoreOutline::Ring* pRing = outline.GetFleshRing();
      if (pRing == nullptr)
        continue;

      // where the skin weights pull the edge off the plane, the cut looks torn askew
      float fOffPlane = 0.0f;
      for (const plGoreVertex& point : outline.GetPoints())
        fOffPlane = plMath::Max(fOffPlane, plMath::Abs((point.m_vPosition - cut.m_vPoint).Dot(cut.m_vAxis)) / m_fScale);

      float fScore = outline.GetRings()[0].m_fMeanRadius / m_fScale * 100.0f;
      if (outline.GetBrokenCount() > 0)
        fScore += 100.0f + 20.0f * outline.GetBrokenCount();
      if (outline.GetClosedCount() > 1)
        fScore += 10.0f * (outline.GetClosedCount() - 1);
      if (outline.GetRings()[0].m_fCoverage < 0.85f)
        fScore += 200.0f;
      if (fOffPlane > 0.004f)
        fScore += fOffPlane * 200.0f;

      if (!best.m_bCovered || fScore < best.m_fScore)
      {
        best.m_bCovered = true;
        best.m_fPosition = t;
        best.m_fScore = fScore;
        best.m_fRadius = pRing->m_fMeanRadius;
      }
    }
  }
}

//////////////////////////////////////////////////////////////////////////

void plGoreBody::FloodSlice(const plVec3& vCenter, const plVec3& vNormal, plInt32 iReach, plDynamicArray<plVec3>& out_points) const
{
  plVec3 u, v;
  plGoreMath::MakeBasis(vNormal, u, v);

  const float fStep = s_fGoreSliceStep * m_fScale;
  const plInt32 iWidth = iReach * 2 + 1;

  plHybridArray<bool, 32 * 32> seen;
  seen.SetCount(iWidth * iWidth, false);

  plHybridArray<plVec2I32, 64> open;
  auto Visit = [&](plInt32 x, plInt32 y)
  {
    if (plMath::Abs(x) > iReach || plMath::Abs(y) > iReach)
      return;

    bool& bSeen = seen[(y + iReach) * iWidth + x + iReach];
    if (!bSeen)
    {
      bSeen = true;
      open.PushBack(plVec2I32(x, y));
    }
  };

  Visit(0, 0);
  while (!open.IsEmpty())
  {
    const plVec2I32 c = open.PeekBack();
    open.PopBack();

    const plVec3 p = vCenter + u * (c.x * fStep) + v * (c.y * fStep);
    if (!m_Surface.IsInside(p))
      continue;

    out_points.PushBack(p);
    Visit(c.x + 1, c.y);
    Visit(c.x - 1, c.y);
    Visit(c.x, c.y + 1);
    Visit(c.x, c.y - 1);
  }
}

bool plGoreBody::MakeSlice(plUInt32 uiLimb, float fPosition, const plVec3& vNormal, Slice& out_slice) const
{
  out_slice.m_vNormal = vNormal;
  out_slice.m_fPosition = fPosition;
  out_slice.m_Points.Clear();

  FloodSlice(plMath::Lerp(GetLimbStart(uiLimb), GetLimbEnd(uiLimb), fPosition), vNormal, 13, out_slice.m_Points);
  return out_slice.m_Points.GetCount() > 5;
}

plArrayPtr<const plGoreBody::Slice> plGoreBody::GetSlices(plUInt32 uiLimb) const
{
  PL_LOCK(m_SliceMutex);

  LimbSlices& limb = m_LimbSlices[uiLimb];
  if (!limb.m_bBuilt)
  {
    limb.m_bBuilt = true;
    const plVec3 vAxis = plGoreMath::SafeNormalized(GetLimbEnd(uiLimb) - GetLimbStart(uiLimb), plVec3(0, 0, 1));

    for (plUInt32 i = 1; i <= s_uiGoreSlicesPerLimb; ++i)
    {
      Slice slice;
      if (MakeSlice(uiLimb, float(i) / (s_uiGoreSlicesPerLimb + 1), vAxis, slice))
        limb.m_Slices.PushBack(std::move(slice));
    }
  }

  return limb.m_Slices;
}

plUInt64 plGoreBody::GetHeapMemoryUsage() const
{
  return m_Source.m_Positions.GetHeapMemoryUsage() + m_Source.m_Normals.GetHeapMemoryUsage() + m_Source.m_Bones.GetHeapMemoryUsage() + m_Source.m_Weights.GetHeapMemoryUsage() +
         m_Source.m_Indices.GetHeapMemoryUsage() + m_Source.m_SubMeshes.GetHeapMemoryUsage() + m_WeldIds.GetHeapMemoryUsage() + m_Surface.GetHeapMemoryUsage();
}

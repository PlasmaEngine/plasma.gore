#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Character/GoreCharacterJob.h>
#include <GorePlugin/Kernel/GoreMath.h>

namespace
{
  /// Limbs one job can take off because of wounds.
  constexpr plUInt32 s_uiGoreMaxWeakLimbs = 3;

  /// Room for hitboxes that don't fit the skin exactly, for a human.
  constexpr float s_fGoreHitTolerance = 0.15f;

  /// Clothes and the body below them, for a human.
  constexpr float s_fGoreLayerDepth = 0.1f;

  float GetGoreSeed(plUInt32 uiId)
  {
    return plMath::Fraction(static_cast<float>(uiId) * 0.6180339887f) * 100.0f;
  }

  /// The first skin along a ray that is seen from outside.
  bool CastOnGoreSkin(const plGoreBody& body, plVec3 vOrigin, const plVec3& vDirection, float fMaxDistance, plGoreSurfaceIndex::Hit& out_hit)
  {
    float fPassed = 0.0f;

    for (plUInt32 i = 0; i < 6 && fPassed < fMaxDistance; ++i)
    {
      if (!body.GetSurface().Raycast(vOrigin + vDirection * fPassed, vDirection, fMaxDistance - fPassed, out_hit))
        return false;

      out_hit.m_fDistance += fPassed;
      if (out_hit.m_vNormal.Dot(vDirection) < 0.0f)
        return true;

      fPassed = out_hit.m_fDistance + 0.001f;
    }

    return false;
  }

  plVec3 ToGoreDirection(const plMat4& m, const plVec3& vDirection)
  {
    return plGoreMath::SafeNormalized(m.TransformDirection(vDirection), plVec3::MakeZero());
  }

  struct GoreRunningJobs
  {
    plMutex m_Mutex;
    plDynamicArray<Plasma::JobHandle> m_Handles;
  };

  GoreRunningJobs& GetGoreRunningJobs()
  {
    static GoreRunningJobs s_Jobs;
    return s_Jobs;
  }
} // namespace

Plasma::JobHandle plGoreCharacterJob::Start(const plSharedPtr<plGoreCharacterJob>& pJob)
{
  GoreRunningJobs& jobs = GetGoreRunningJobs();
  PL_LOCK(jobs.m_Mutex);

  for (plUInt32 i = jobs.m_Handles.GetCount(); i-- > 0;)
  {
    if (jobs.m_Handles[i].IsFinished())
      jobs.m_Handles.RemoveAtAndSwap(i);
  }

  Plasma::JobHandle handle = Plasma::JobSystem::DispatchTracked([pJob]()
    { pJob->Run(); },
    Plasma::JobLane::Background, Plasma::JobFlags::None, "Gore Job");

  jobs.m_Handles.PushBack(handle);
  return handle;
}

void plGoreCharacterJob::WaitForAll()
{
  GoreRunningJobs& jobs = GetGoreRunningJobs();
  PL_LOCK(jobs.m_Mutex);

  for (const Plasma::JobHandle& handle : jobs.m_Handles)
    handle.Wait();

  jobs.m_Handles.Clear();
  jobs.m_Handles.Compact();
}

void plGoreCharacterJob::Run()
{
  PL_PROFILE_SCOPE("Gore Job");

  const plUInt32 uiMeshes = m_pCharacter->GetMeshes().GetCount();
  m_Cache.SetCount(uiMeshes);
  m_Meshes.SetCount(uiMeshes);

  PlaceNewHits();
  MarkMeshes();

  LoseLimbsWithoutHit();
  LoseWeakLimbs();
  CheckHead();
  ForgetHitsOnLostLimbs();
  MakeStumps();

  if (m_bBuildMeshes)
    BuildMeshes();
}

//////////////////////////////////////////////////////////////////////////
// Hits

void plGoreCharacterJob::PlaceNewHits()
{
  for (const plGoreNewHit& newHit : m_NewHits)
  {
    plGoreHit hit;
    if (PlaceHit(newHit, hit))
      m_State.AddHit(hit);
  }
}

bool plGoreCharacterJob::PlaceHit(const plGoreNewHit& newHit, plGoreHit& out_hit) const
{
  plMemoryUtils::ZeroFill(&out_hit, 1);
  out_hit.m_fWidth = newHit.m_fWidth;
  out_hit.m_fLength = newHit.m_fLength;
  out_hit.m_fDepth = newHit.m_fDepth;
  out_hit.m_uiKind = newHit.m_Kind;
  out_hit.m_bHole = newHit.m_bHole;
  out_hit.m_bBreaksBone = newHit.m_bBreaksBone;

  const plGoreMeshData& mesh = m_pCharacter->GetMeshes()[m_pCharacter->GetMainMesh()];
  const plArrayPtr<const plGoreAnatomy::Joint> joints = m_pCharacter->GetAnatomy().GetJoints();

  for (const plGoreNewHit::Place& place : newHit.m_Places)
  {
    out_hit.m_vBlade = place.m_vBlade;

    const plMat4& mToMesh = mesh.m_JointToMesh[place.m_uiJoint];
    if (FindSkin(place.m_uiJoint, mToMesh.TransformPosition(place.m_vPosition), ToGoreDirection(mToMesh, place.m_vDirection), out_hit))
      return true;
  }

  // a hit that just missed: take the skin between it and the nearest bone
  for (const plGoreNewHit::Place& place : newHit.m_Places)
  {
    out_hit.m_vBlade = place.m_vBlade;

    const plVec3 vPosition = mesh.m_JointToMesh[place.m_uiJoint].TransformPosition(place.m_vPosition);
    const plVec3 vJoint = mesh.m_JointToMesh[place.m_uiJoint].GetTranslationVector();

    plVec3 vNearest = vJoint;
    for (plUInt32 j = 0; j < joints.GetCount(); ++j)
    {
      if (joints[j].m_uiParent != place.m_uiJoint)
        continue;

      const plVec3 vBone = mesh.m_JointToMesh[j].GetTranslationVector() - vJoint;
      const float fAlong = vBone.IsZero(0.0001f) ? 0.0f : plMath::Saturate((vPosition - vJoint).Dot(vBone) / vBone.GetLengthSquared());
      const plVec3 vOnBone = vJoint + vBone * fAlong;
      if ((vOnBone - vPosition).GetLengthSquared() < (vNearest - vPosition).GetLengthSquared())
        vNearest = vOnBone;
    }

    plVec3 vDirection = vNearest - vPosition;
    if (vDirection.NormalizeIfNotZero(plVec3::MakeZero()).Succeeded() && FindSkin(place.m_uiJoint, vPosition, vDirection, out_hit))
      return true;
  }

  return false;
}

/// Position and direction are in the space of the main mesh.
bool plGoreCharacterJob::FindSkin(plUInt16 uiJoint, const plVec3& vPosition, const plVec3& vDirection, plGoreHit& out_hit) const
{
  if (vDirection.IsZero(0.5f))
    return false;

  const plArrayPtr<const plGoreMeshData> meshes = m_pCharacter->GetMeshes();
  const plMat4& mToJoint = meshes[m_pCharacter->GetMainMesh()].m_MeshToJoint[uiJoint];
  const plVec3 vJointPosition = mToJoint.TransformPosition(vPosition);
  const plVec3 vJointDirection = ToGoreDirection(mToJoint, vDirection);

  float fNearest = plMath::MaxValue<float>();
  for (plUInt32 m = 0; m < meshes.GetCount(); ++m)
  {
    if (m_pCharacter->IsCoarse(m))
      continue;

    const plGoreMeshData& mesh = meshes[m];
    const float fTolerance = s_fGoreHitTolerance * mesh.m_pBody->GetScale();
    const plVec3 vMeshDirection = ToGoreDirection(mesh.m_JointToMesh[uiJoint], vJointDirection);
    const plVec3 vMeshPosition = mesh.m_JointToMesh[uiJoint].TransformPosition(vJointPosition) - vMeshDirection * fTolerance;

    plGoreSurfaceIndex::Hit skin;
    if (!CastOnGoreSkin(*mesh.m_pBody, vMeshPosition, vMeshDirection, fTolerance * 2.5f, skin) || skin.m_fDistance >= fNearest || !IsMovedBy(mesh, skin.m_uiTriangle, uiJoint))
      continue;

    const plVec3 vOnSkin = mesh.m_MeshToJoint[uiJoint].TransformPosition(skin.m_vPosition);
    if (GetDistanceBeyondCuts(uiJoint, vOnSkin) > 0.0f)
      continue;

    fNearest = skin.m_fDistance;
    out_hit.m_uiJoint = uiJoint;
    out_hit.m_vPosition = vOnSkin;
    out_hit.m_vDirection = vJointDirection;
  }

  return fNearest < plMath::MaxValue<float>();
}

bool plGoreCharacterJob::IsMovedBy(const plGoreMeshData& mesh, plUInt32 uiTriangle, plUInt16 uiJoint) const
{
  const plGoreBody::Source& source = mesh.m_pBody->GetSource();
  const plGoreAnatomy& anatomy = m_pCharacter->GetAnatomy();
  const plArrayPtr<const plGoreAnatomy::Joint> joints = anatomy.GetJoints();
  const plUInt16 uiLimb = anatomy.FindLimbOfJoint(uiJoint);

  float fShare = 0.0f;
  for (plUInt32 c = 0; c < 3; ++c)
  {
    const plUInt32 uiVertex = source.m_Indices[uiTriangle * 3 + c];
    for (plUInt32 k = 0; k < 4; ++k)
    {
      const float fWeight = source.m_Weights[uiVertex * 4 + k];
      if (fWeight <= 0.0f)
        continue;

      const plUInt16 uiMoving = source.m_BoneToJoint[source.m_Bones[uiVertex * 4 + k]];
      if (uiMoving == plGoreMeshData::NoBone)
        continue;

      if (uiMoving == uiJoint || joints[uiMoving].m_uiParent == uiJoint || joints[uiJoint].m_uiParent == uiMoving || anatomy.FindLimbOfJoint(uiMoving) == uiLimb)
        fShare += fWeight / 3.0f;
    }
  }

  return fShare > 0.2f;
}

void plGoreCharacterJob::MarkMeshes()
{
  for (const plGoreHit& hit : m_State.GetHits())
    m_Hits.ExpandAndGetRef().m_Hit = hit;

  for (const plGoreHit& hit : m_PieceHits)
  {
    MarkedHit& marked = m_Hits.ExpandAndGetRef();
    marked.m_Hit = hit;
    marked.m_bRemains = false;
  }

  for (MarkedHit& hit : m_Hits)
    MarkMeshes(hit);
}

/// Finds the same spot on every mesh. A hole goes through the clothes into the body.
void plGoreCharacterJob::MarkMeshes(MarkedHit& ref_hit) const
{
  const plGoreHit& hit = ref_hit.m_Hit;
  const plArrayPtr<const plGoreMeshData> meshes = m_pCharacter->GetMeshes();
  ref_hit.m_Marks.SetCount(meshes.GetCount());

  plHybridArray<float, 4> distances;
  distances.SetCount(meshes.GetCount(), -1.0f);
  float fOutermost = plMath::MaxValue<float>();

  for (plUInt32 m = 0; m < meshes.GetCount(); ++m)
  {
    const plMat4& mToMesh = meshes[m].m_JointToMesh[hit.m_uiJoint];
    const float fScale = meshes[m].m_pBody->GetScale();
    const float fBehind = s_fGoreLayerDepth * 0.5f * fScale;
    const plVec3 vDirection = ToGoreDirection(mToMesh, hit.m_vDirection);

    plGoreSurfaceIndex::Hit skin;
    if (!CastOnGoreSkin(*meshes[m].m_pBody, mToMesh.TransformPosition(hit.m_vPosition) - vDirection * fBehind, vDirection, fBehind + s_fGoreLayerDepth * fScale, skin))
      continue;

    distances[m] = skin.m_fDistance;
    ref_hit.m_Marks[m].m_vPosition = skin.m_vPosition;
    ref_hit.m_Marks[m].m_vNormal = skin.m_vNormal;

    if (!m_pCharacter->IsCoarse(m))
      fOutermost = plMath::Min(fOutermost, skin.m_fDistance);
  }

  // the body is what lies deepest
  plUInt32 uiDeepest = plInvalidIndex;
  for (plUInt32 m = 0; m < meshes.GetCount(); ++m)
  {
    if (!m_pCharacter->IsCoarse(m) && distances[m] >= 0.0f && (uiDeepest == plInvalidIndex || distances[m] > distances[uiDeepest]))
      uiDeepest = m;
  }

  for (plUInt32 m = 0; m < meshes.GetCount(); ++m)
  {
    Mark& mark = ref_hit.m_Marks[m];
    const plUInt32 uiFull = meshes[m].m_uiFullDetail;
    const plMat4& mToMesh = meshes[m].m_JointToMesh[hit.m_uiJoint];
    const plVec3 vDirection = ToGoreDirection(mToMesh, hit.m_vDirection);
    float fDepth = hit.m_fDepth;

    if (distances[m] < 0.0f || distances[uiFull] < 0.0f)
    {
      mark.m_vPosition = mToMesh.TransformPosition(hit.m_vPosition);
      mark.m_vNormal = -vDirection;
    }

    if (distances[uiFull] >= 0.0f)
    {
      mark.m_bTouched = true;
      mark.m_bOutside = distances[uiFull] < fOutermost + 0.01f * meshes[m].m_pBody->GetScale();
      fDepth += distances[uiDeepest] - distances[uiFull];
    }
    else if (uiFull != m)
    {
      mark.m_bTouched = ref_hit.m_Marks[uiFull].m_bTouched;
      mark.m_bOutside = ref_hit.m_Marks[uiFull].m_bOutside;
    }
    else
    {
      // the middle of the hit misses this mesh, but its edge may reach it
      const float fReach = plMath::Max(hit.m_fWidth, hit.m_fLength) * 0.6f;
      mark.m_bTouched = meshes[m].m_pBody->GetSurface().GetDistance(mark.m_vPosition, fReach) < fReach;
      mark.m_bOutside = mark.m_bTouched;
    }

    if (!mark.m_bTouched)
      continue;

    plGoreField::Hit shape;
    shape.m_vPosition = mark.m_vPosition;
    shape.m_vNormal = mark.m_vNormal;
    shape.m_vDirection = vDirection;
    shape.m_vBlade = ToGoreDirection(mToMesh, hit.m_vBlade);
    shape.m_fWidth = hit.m_fWidth;
    shape.m_fLength = hit.m_fLength;
    shape.m_fDepth = fDepth;
    shape.m_fSeed = GetGoreSeed(hit.m_uiId);
    shape.m_uiId = hit.m_uiId;
    shape.m_bBreaksBone = hit.m_bBreaksBone;
    shape.m_bWall = uiFull == uiDeepest || uiDeepest == plInvalidIndex;
    mark.m_Shape = plGoreField::MakeShape(shape);
  }
}

plGorePaint plGoreCharacterJob::MakePaint(const plGoreHit& hit, plUInt32 uiMesh, const Mark& mark) const
{
  const plMat4& mToMesh = m_pCharacter->GetMeshes()[uiMesh].m_JointToMesh[hit.m_uiJoint];
  const plAngle freeAngle = plAngle::MakeFromRadian(GetGoreSeed(hit.m_uiId));

  plVec3 vU, vV;
  plGoreMath::MakeBasis(mark.m_vNormal, vU, vV);
  const plVec3 vFree = vU * plMath::Cos(freeAngle) + vV * plMath::Sin(freeAngle);
  const plVec3 vBlade = ToGoreDirection(mToMesh, hit.m_vBlade);

  plGorePaint paint;
  plMemoryUtils::ZeroFill(&paint, 1);
  paint.m_vCenter = mark.m_vPosition;
  paint.m_vInto = -mark.m_vNormal;
  paint.m_vAcross = plGoreMath::SafeNormalized(vBlade - mark.m_vNormal * vBlade.Dot(mark.m_vNormal), vFree);
  paint.m_vSide = paint.m_vInto.CrossRH(paint.m_vAcross);
  paint.m_fHalfWidth = hit.m_fWidth * 0.5f;
  paint.m_fHalfLength = plMath::Max(hit.m_fWidth, hit.m_fLength) * 0.5f;
  paint.m_fSeed = plMath::Fraction(static_cast<float>(hit.m_uiId) * 0.6180339887f);

  switch (hit.m_uiKind)
  {
    case plGoreWoundKind::Blade:
      paint.m_uiSurface = plGoreSurface::Slash;
      break;
    case plGoreWoundKind::Blast:
      paint.m_uiSurface = plGoreSurface::Blast;
      break;
    default:
      paint.m_uiSurface = plGoreSurface::Puncture;
      break;
  }

  return paint;
}

//////////////////////////////////////////////////////////////////////////
// Limbs

bool plGoreCharacterJob::IsLimbLost(plUInt32 uiLimb) const
{
  const plGoreAnatomy& anatomy = m_pCharacter->GetAnatomy();
  for (const plGoreLostLimb& lost : m_State.GetLostLimbs())
  {
    if (anatomy.IsBelow(anatomy.GetLimbs()[uiLimb].m_uiJoint, lost.m_uiJoint))
      return true;
  }
  return false;
}

void plGoreCharacterJob::LoseLimbsWithoutHit()
{
  const plGoreAnatomy& anatomy = m_pCharacter->GetAnatomy();

  for (plUInt16 uiJoint : m_NewLostLimbs)
  {
    const plUInt16 uiLimb = anatomy.FindLimbOfJoint(uiJoint);
    if (uiLimb == plGoreLimb::NoJoint || IsLimbLost(uiLimb) || !m_pCharacter->GetLimbCut(uiLimb).m_bClean)
      continue;

    plGoreLostLimb limb;
    plMemoryUtils::ZeroFill(&limb, 1);
    limb.m_uiJoint = anatomy.GetLimbs()[uiLimb].m_uiJoint;
    limb.m_fPosition = m_pCharacter->GetLimbCut(uiLimb).m_fPosition;

    if (m_State.AddLostLimb(limb))
      m_CutOffNow.PushBack(limb.m_uiJoint);
  }
}

void plGoreCharacterJob::LoseWeakLimbs()
{
  if (!m_bLimbsComeOff || m_NewHits.IsEmpty())
    return;

  const plArrayPtr<const plGoreMeshData> meshes = m_pCharacter->GetMeshes();
  const plArrayPtr<const plGoreLimb> limbs = m_pCharacter->GetAnatomy().GetLimbs();

  // painted wounds weaken a limb as much as holes do
  plHybridArray<plDynamicArray<plGoreShape>, 4> shapes;
  shapes.SetCount(meshes.GetCount());
  for (const MarkedHit& hit : m_Hits)
  {
    for (plUInt32 m = 0; m < meshes.GetCount(); ++m)
    {
      if (hit.m_bRemains && hit.m_Marks[m].m_bTouched)
        shapes[m].PushBack(hit.m_Marks[m].m_Shape);
    }
  }

  for (plUInt32 i = 0; i < s_uiGoreMaxWeakLimbs; ++i)
  {
    plGoreHoleSolver::Remaining weakest;
    plUInt32 uiWeakestMesh = 0;

    for (plUInt32 m = 0; m < meshes.GetCount(); ++m)
    {
      if (m_pCharacter->IsCoarse(m))
        continue;

      plUInt64 uiIgnored = 0;
      for (plUInt32 uiLimb = 0; uiLimb < plMath::Min(limbs.GetCount(), 64u); ++uiLimb)
      {
        const plGoreCharacterData::LimbCut& cut = m_pCharacter->GetLimbCut(uiLimb);
        if (!cut.m_bClean || cut.m_uiFleshMesh != m || IsLimbLost(uiLimb))
          uiIgnored |= PL_BIT(uiLimb);
      }

      const plGoreHoleSolver::Remaining remaining = plGoreHoleSolver::FindWeakestLimb(*meshes[m].m_pBody, shapes[m], uiIgnored);
      if (remaining.m_uiLimb < 64 && remaining.m_fShare < weakest.m_fShare)
      {
        weakest = remaining;
        uiWeakestMesh = m;
      }
    }

    if (weakest.m_uiLimb == plInvalidIndex || weakest.m_fShare > s_fLimbHolds)
      return;

    plGoreLostLimb limb;
    plMemoryUtils::ZeroFill(&limb, 1);
    limb.m_uiJoint = limbs[weakest.m_uiLimb].m_uiJoint;
    limb.m_fPosition = plMath::Clamp(weakest.m_fPosition, 0.06f, 0.92f);
    limb.m_vNormal = ToGoreDirection(meshes[uiWeakestMesh].m_MeshToJoint[limb.m_uiJoint], weakest.m_vNormal);

    if (!m_State.AddLostLimb(limb))
      return;
    m_CutOffNow.PushBack(limb.m_uiJoint);
  }
}

void plGoreCharacterJob::CheckHead()
{
  const plArrayPtr<const plGoreMeshData> meshes = m_pCharacter->GetMeshes();

  for (plUInt32 m = 0; m < meshes.GetCount(); ++m)
  {
    if (m_pCharacter->IsCoarse(m))
      continue;

    plHybridArray<plGoreShape, 8> shapes;
    for (const MarkedHit& hit : m_Hits)
    {
      if (hit.m_bRemains && hit.m_Marks[m].m_bTouched)
        shapes.PushBack(hit.m_Marks[m].m_Shape);
    }

    m_bHeadDestroyed |= plGoreHoleSolver::GetRemainingHead(*meshes[m].m_pBody, shapes) < s_fHeadLives;
  }
}

bool plGoreCharacterJob::MakeCut(const plGoreLostLimb& limb, plUInt32 uiMesh, plGoreCut& out_cut) const
{
  const plGoreAnatomy& anatomy = m_pCharacter->GetAnatomy();
  const plUInt16 uiLimb = anatomy.FindLimb(limb.m_uiJoint);
  if (uiLimb == plGoreLimb::NoJoint)
    return false;

  const plGoreMeshData& mesh = m_pCharacter->GetMeshes()[uiMesh];
  const plVec3 vStart = mesh.m_pBody->GetLimbStart(uiLimb);
  const plVec3 vAlong = mesh.m_pBody->GetLimbEnd(uiLimb) - vStart;
  const plVec3 vAxis = plGoreMath::SafeNormalized(vAlong, plVec3(0, 0, 1));
  const plVec3 vNormal = ToGoreDirection(mesh.m_JointToMesh[limb.m_uiJoint], limb.m_vNormal);

  plMemoryUtils::ZeroFill(&out_cut, 1);
  out_cut.m_vPoint = vStart + vAlong * limb.m_fPosition;
  out_cut.m_vAxis = vNormal.Dot(vAxis) > 0.25f ? vNormal : vAxis;
  out_cut.m_uiJoint = limb.m_uiJoint;
  out_cut.m_uiLimb = uiLimb;
  out_cut.m_uiBones = anatomy.GetLimbs()[uiLimb].m_uiBones;
  out_cut.m_bCap = m_pCharacter->GetLimbCut(uiLimb).m_uiFleshMesh == mesh.m_uiFullDetail;
  out_cut.m_fSeed = GetGoreSeed(limb.m_uiId);
  return true;
}

float plGoreCharacterJob::GetDistanceBeyondCuts(plUInt16 uiJoint, const plVec3& vPosition) const
{
  const plUInt32 uiMesh = m_pCharacter->GetMainMesh();
  const plVec3 vOnMesh = m_pCharacter->GetMeshes()[uiMesh].m_JointToMesh[uiJoint].TransformPosition(vPosition);

  float fDistance = -plMath::MaxValue<float>();
  for (const plGoreLostLimb& limb : m_State.GetLostLimbs())
  {
    plGoreCut cut;
    if (m_pCharacter->GetAnatomy().IsBelow(uiJoint, limb.m_uiJoint) && MakeCut(limb, uiMesh, cut))
      fDistance = plMath::Max(fDistance, (vOnMesh - cut.m_vPoint).Dot(cut.m_vAxis));
  }
  return fDistance;
}

/// Hits near a cut stay: they belong to the stump as well.
void plGoreCharacterJob::ForgetHitsOnLostLimbs()
{
  if (m_CutOffNow.IsEmpty())
    return;

  auto IsGone = [this](const plGoreHit& hit)
  { return GetDistanceBeyondCuts(hit.m_uiJoint, hit.m_vPosition) > hit.m_fWidth + hit.m_fLength * 0.5f + hit.m_fDepth + 0.05f; };

  for (MarkedHit& hit : m_Hits)
    hit.m_bRemains = hit.m_bRemains && !IsGone(hit.m_Hit);

  m_State.RemoveHits(IsGone);
}

void plGoreCharacterJob::MakeStumps()
{
  const plGoreAnatomy& anatomy = m_pCharacter->GetAnatomy();
  auto IsNew = [this](plUInt16 uiJoint)
  { return m_CutOffNow.Contains(uiJoint) || m_PiecesOfLostLimbs.Contains(uiJoint); };

  for (const plGoreLostLimb& limb : m_State.GetLostLimbs())
  {
    const plUInt16 uiLimb = anatomy.FindLimb(limb.m_uiJoint);
    if (uiLimb == plGoreLimb::NoJoint)
      continue;

    // a stump that came off with the limb above it bleeds somewhere else
    const plUInt16 uiParentLimb = anatomy.GetLimbs()[uiLimb].m_uiParentLimb;
    if (uiParentLimb != plGoreLimb::NoJoint && IsLimbLost(uiParentLimb))
      continue;

    const plUInt32 uiMesh = m_pCharacter->GetLimbCut(uiLimb).m_uiFleshMesh;
    const plMat4& mToJoint = m_pCharacter->GetMeshes()[uiMesh].m_MeshToJoint[limb.m_uiJoint];

    plGoreCut cut;
    if (!MakeCut(limb, uiMesh, cut))
      continue;

    Stump& stump = m_Stumps.ExpandAndGetRef();
    stump.m_uiJoint = limb.m_uiJoint;
    stump.m_uiKind = anatomy.GetLimbs()[uiLimb].m_Kind;
    stump.m_bNew = IsNew(limb.m_uiJoint);
    stump.m_vPosition = mToJoint.TransformPosition(cut.m_vPoint);
    stump.m_vNormal = ToGoreDirection(mToJoint, cut.m_vAxis);

    stump.m_bWasStump = false;
    for (const plGoreLostLimb& other : m_State.GetLostLimbs())
      stump.m_bWasStump |= other.m_uiJoint != limb.m_uiJoint && !IsNew(other.m_uiJoint) && anatomy.IsBelow(other.m_uiJoint, limb.m_uiJoint);
  }
}

//////////////////////////////////////////////////////////////////////////
// Meshes

void plGoreCharacterJob::BuildMeshes()
{
  if (m_bShowLostLimbs && m_Pose.IsValid(*m_pCharacter))
  {
    auto AddPiece = [&](plUInt16 uiJoint)
    {
      if (m_State.HasLost(uiJoint) && m_pCharacter->GetAnatomy().FindLimb(uiJoint) != plGoreLimb::NoJoint)
        m_Pieces.ExpandAndGetRef().m_uiJoint = uiJoint;
    };

    for (plUInt16 uiJoint : m_CutOffNow)
      AddPiece(uiJoint);
    for (plUInt16 uiJoint : m_PiecesOfLostLimbs)
      AddPiece(uiJoint);
  }

  for (plUInt32 m = 0; m < m_Meshes.GetCount(); ++m)
    BuildMesh(m);

  for (plUInt32 p = m_Pieces.GetCount(); p-- > 0;)
  {
    if (m_Pieces[p].m_Meshes.IsEmpty())
      m_Pieces.RemoveAtAndCopy(p);
    else
      FindOutermostPoints(m_Pieces[p]);
  }
}

void plGoreCharacterJob::BuildMesh(plUInt32 uiMesh)
{
  const plGoreMeshData& mesh = m_pCharacter->GetMeshes()[uiMesh];
  const plUInt32 uiPieces = m_pCharacter->IsCoarse(uiMesh) ? 0 : m_Pieces.GetCount();
  MeshResult& result = m_Meshes[uiMesh];

  plGoreMeshJob job;
  job.m_pBody = mesh.m_pBody;

  plHybridArray<plUInt64, 32> visible;
  for (const MarkedHit& hit : m_Hits)
  {
    const Mark& mark = hit.m_Marks[uiMesh];
    const bool bHole = hit.m_Hit.m_bHole && m_bShowHoles;
    if (!m_bShowWounds || !mark.m_bTouched || (!bHole && !mark.m_bOutside))
      continue;

    if (bHole)
      job.m_Shapes.PushBack(mark.m_Shape);
    else
      job.m_Paints.PushBack(MakePaint(hit.m_Hit, uiMesh, mark));

    if (hit.m_bRemains)
      visible.PushBack(hit.m_Hit.m_uiId | (bHole ? plUInt64(1) << 32 : 0));
  }

  for (const plGoreLostLimb& limb : m_State.GetLostLimbs())
  {
    plGoreCut cut;
    if (!m_bShowLostLimbs || !MakeCut(limb, uiMesh, cut))
      continue;

    job.m_Cuts.PushBack(cut);
    visible.PushBack(limb.m_uiId | plUInt64(limb.m_uiJoint) << 16 | plUInt64(1) << 33);
  }

  const plUInt64 uiKey = visible.IsEmpty() ? 0 : plHashingUtils::xxHash64(visible.GetData(), visible.GetCount() * sizeof(plUInt64));
  if (uiKey == m_Cache[uiMesh].m_uiKey && uiPieces == 0)
    return;

  plGoreMeshSolver::SortCuts(job.m_Cuts);

  plHybridArray<plUInt32, 4> wantedCuts;
  for (plUInt32 p = 0; p < uiPieces; ++p)
  {
    for (plUInt32 c = 0; c < job.m_Cuts.GetCount(); ++c)
    {
      if (job.m_Cuts[c].m_uiJoint == m_Pieces[p].m_uiJoint)
        wantedCuts.PushBack(c);
    }
  }

  job.m_Holes = m_Cache[uiMesh].m_Holes;
  plGoreMeshSolver::Solve(job, wantedCuts);

  m_Cache[uiMesh].m_Holes = job.m_Holes;
  m_Cache[uiMesh].m_uiKey = uiKey;

  // the body
  result.m_bChanged = true;
  result.m_bBodyIsWhole = job.m_Body.m_WholeTriangles.GetCount() == mesh.m_pBody->GetTriangleCount();
  if (!result.m_bBodyIsWhole)
    plGoreMeshBuilder::BuildBody(mesh, job.m_Body, result.m_Body);
  result.m_bHasSkin = plGoreMeshBuilder::BuildSkin(mesh, job.m_Vertices, job.m_Body, result.m_Skin);
  result.m_bHasFlesh = plGoreMeshBuilder::BuildFlesh(mesh, job.m_Vertices, job.m_Body, m_sFleshMaterial, result.m_Flesh);

  // what came off
  for (plUInt32 p = 0; p < uiPieces; ++p)
  {
    const plMat4 mToPiece = m_Pose.GetJointFrame(*m_pCharacter, m_Pieces[p].m_uiJoint).GetAsMat4().GetInverse();

    plDynamicArray<plMat4> bones;
    bones.Reserve(m_Pose.m_Meshes[uiMesh].m_Bones.GetCount());
    for (const plMat4& mBone : m_Pose.m_Meshes[uiMesh].m_Bones)
      bones.PushBack(mToPiece * mBone);

    plGoreFrozenPose pose;
    pose.m_Bones = bones;
    pose.m_MorphWeights = m_Pose.m_Meshes[uiMesh].m_MorphWeights;

    Piece::Mesh skin;
    skin.m_uiCharacterMesh = uiMesh;
    if (plGoreMeshBuilder::BuildLooseSkin(mesh, job.m_Vertices, job.m_Pieces[p], pose, skin.m_Mesh))
      m_Pieces[p].m_Meshes.PushBack(std::move(skin));

    Piece::Mesh flesh;
    flesh.m_uiCharacterMesh = uiMesh;
    flesh.m_bFlesh = true;
    if (plGoreMeshBuilder::BuildLooseFlesh(mesh, job.m_Vertices, job.m_Pieces[p], pose, m_sFleshMaterial, flesh.m_Mesh))
      m_Pieces[p].m_Meshes.PushBack(std::move(flesh));
  }
}

bool plGoreCharacterJob::IsBodyOfPiece(const Piece& piece, const Piece::Mesh& mesh) const
{
  const plGoreAnatomy& anatomy = m_pCharacter->GetAnatomy();
  if (mesh.m_bFlesh)
    return false;

  for (plUInt32 uiLimb = 0; uiLimb < anatomy.GetLimbs().GetCount(); ++uiLimb)
  {
    if (m_pCharacter->GetLimbCut(uiLimb).m_uiFleshMesh == mesh.m_uiCharacterMesh && anatomy.IsBelow(anatomy.GetLimbs()[uiLimb].m_uiJoint, piece.m_uiJoint))
      return true;
  }
  return false;
}

/// The points of the skin that lie farthest out in many directions. The physics shape is as large as what is drawn, no matter
/// how many triangles a hand has compared to the arm.
void plGoreCharacterJob::FindOutermostPoints(Piece& ref_piece) const
{
  // the body gives the shape, not the clothes
  bool bHasBody = false;
  for (const Piece::Mesh& mesh : ref_piece.m_Meshes)
    bHasBody |= IsBodyOfPiece(ref_piece, mesh);

  plHybridArray<plArrayPtr<const plVec3>, 4> meshes;
  plBoundingBox box = plBoundingBox::MakeInvalid();
  for (const Piece::Mesh& mesh : ref_piece.m_Meshes)
  {
    if (bHasBody && !IsBodyOfPiece(ref_piece, mesh))
      continue;

    const plArrayPtr<const plVec3> positions = mesh.m_Mesh.MeshBufferDesc().GetPositionData();
    if (positions.IsEmpty())
      continue;

    meshes.PushBack(positions);
    box.ExpandToInclude(plBoundingBox::MakeFromPoints(positions.GetPtr(), positions.GetCount()));
  }

  const float fRadius = plMath::Max(0.01f, m_pCharacter->GetLimbCut(m_pCharacter->GetAnatomy().FindLimb(ref_piece.m_uiJoint)).m_fRadius);
  const plVec3 vHalf = box.IsValid() ? box.GetHalfExtents() : plVec3::MakeZero();
  if (plMath::Min(vHalf.x, vHalf.y, vHalf.z) < 0.002f)
  {
    // too little is left for a shape of its own
    const plVec3 vCenter = box.IsValid() ? box.GetCenter() : plVec3::MakeZero();
    for (plUInt32 i = 0; i < 8; ++i)
      ref_piece.m_Outermost.PushBack(vCenter + plVec3(i & 1 ? fRadius : -fRadius, i & 2 ? fRadius : -fRadius, i & 4 ? fRadius : -fRadius));
    return;
  }

  // evenly spread over a sphere that is as long as the limb, so that they also find what lies between its ends
  constexpr plUInt32 uiDirections = 48;
  const plVec3 vToSphere = plVec3(1.0f).CompDiv(vHalf);

  for (plUInt32 i = 0; i < uiDirections; ++i)
  {
    const float z = 1.0f - (2.0f * i + 1.0f) / uiDirections;
    const plAngle angle = plAngle::MakeFromRadian(i * 2.39996323f);
    const float r = plMath::Sqrt(1.0f - z * z);
    const plVec3 vDirection = plVec3(plMath::Cos(angle) * r, plMath::Sin(angle) * r, z).CompMul(vToSphere);

    float fFarthest = plMath::MinValue<float>();
    plVec3 vFarthest = plVec3::MakeZero();
    for (const plArrayPtr<const plVec3>& positions : meshes)
    {
      for (const plVec3& vPosition : positions)
      {
        const float fDistance = vPosition.Dot(vDirection);
        if (fDistance > fFarthest)
        {
          fFarthest = fDistance;
          vFarthest = vPosition;
        }
      }
    }

    if (!ref_piece.m_Outermost.Contains(vFarthest))
      ref_piece.m_Outermost.PushBack(vFarthest);
  }
}

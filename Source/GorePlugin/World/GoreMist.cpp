#include <GorePlugin/GorePCH.h>

#include <Core/Graphics/Camera.h>
#include <Core/Graphics/Geometry.h>
#include <Core/ResourceManager/ResourceManager.h>
#include <GorePlugin/GoreMessages.h>
#include <GorePlugin/Kernel/GoreTypes.h>
#include <GorePlugin/World/GoreMist.h>
#include <RendererCore/Meshes/InstancedMeshComponent.h>
#include <RendererCore/Pipeline/View.h>
#include <RendererCore/RenderWorld/RenderWorld.h>

namespace
{
  /// Weaker hits are left to the drops.
  constexpr float s_fGoreMistWeakest = 0.05f;
  constexpr float s_fGoreMistStrongest = 4.0f;

  // of a hit with the strength 1, and the most of one hit
  constexpr float s_fGoreMistPuffs = 13.0f;
  constexpr float s_fGoreMistStreaks = 10.0f;
  constexpr plUInt32 s_uiGoreMistMostPuffs = 20;
  constexpr plUInt32 s_uiGoreMistMostStreaks = 16;

  // how much of its speed is lost per second, and how much of gravity it feels
  constexpr float s_fGoreMistDrag = 5.0f;
  constexpr float s_fGoreMistWeight = 0.08f;
  constexpr float s_fGoreStreakDrag = 2.2f;
  constexpr float s_fGoreStreakWeight = 0.6f;

  const plView* GetGoreMistView(const plWorld& world)
  {
    return plRenderWorld::GetViewByUsageHint(plCameraUsageHint::MainView, plCameraUsageHint::EditorView, &world);
  }
} // namespace

plGoreMist::plGoreMist(plWorld& ref_world)
  : m_World(ref_world)
{
  m_Random.Initialize(0x6D697374);
}

float plGoreMist::GetImpact(const plMsgGoreHit& hit)
{
  // the cut that 100 damage makes, see plMsgGoreHit::SetSizeFromDamage
  constexpr float fDeadly = 0.08f * 0.14f;

  const float fArea = plMath::Max(hit.m_fWidth, hit.m_fLength * 0.7f) * hit.m_fDepth;
  if (!(fArea > 0.0f))
    return 0.0f;

  return plMath::Min(plMath::Pow(fArea / fDeadly, 0.75f), 2.5f);
}

float plGoreMist::GetFalloff(const plGoreLook& look, float fDistance, const plGoreRules& rules)
{
  const float fFull = plMath::Max(0.0f, look.m_fMistFullDistance * rules.m_fMistDistance);
  const float fEnd = plMath::Max(fFull, look.m_fMistEndDistance * rules.m_fMistDistance);

  if (fDistance >= fEnd)
    return 0.0f;
  if (fDistance <= fFull)
    return 1.0f;

  const float fNear = (fEnd - fDistance) / (fEnd - fFull);
  return fNear * fNear * (3.0f - 2.0f * fNear);
}

float plGoreMist::GetStrength(const plGoreLook& look, const plMsgGoreHit& hit, float fDistance, const plGoreRules& rules)
{
  const float fStrength = GetImpact(hit) * GetFalloff(look, fDistance, rules) * plMath::Max(0.0f, look.m_fMistAmount) * rules.m_fMist;
  return fStrength < s_fGoreMistWeakest ? 0.0f : plMath::Min(fStrength, s_fGoreMistStrongest);
}

void plGoreMist::Add(const plGoreLookPtr& pLook, const plMsgGoreHit& hit, const plVec3& vVelocity)
{
  if (pLook == nullptr || pLook->m_fMistAmount <= 0.0f)
    return;

  float fDistance = hit.m_fRange;
  if (fDistance < 0.0f)
  {
    const plView* pView = GetGoreMistView(m_World);
    if (pView == nullptr)
      return;

    fDistance = (pView->GetCullingCamera()->GetPosition() - hit.m_vPosition).GetLength();
  }

  const float fStrength = GetStrength(*pLook, hit, fDistance, plGoreRules::GetCurrent());
  if (fStrength <= 0.0f)
    return;

  const auto count = [&](float fPuffs)
  {
    const plUInt32 uiPuffs = static_cast<plUInt32>(fPuffs);
    return uiPuffs + (m_Random.FloatZeroToOneExclusive() < fPuffs - uiPuffs ? 1 : 0);
  };

  const plUInt32 uiStreaks = plMath::Min(count(fStrength * s_fGoreMistStreaks), s_uiGoreMistMostStreaks);
  const plUInt32 uiPuffs = uiStreaks + plMath::Min(count(fStrength * s_fGoreMistPuffs), s_uiGoreMistMostPuffs);
  if (uiPuffs == 0)
    return;

  MakeRoom(uiPuffs);
  Cloud& cloud = GetCloud(pLook);

  plVec3 vForward = hit.m_vDirection;
  vForward.NormalizeIfNotZero(plVec3::MakeAxisZ()).IgnoreResult();

  // A harder hit doesn't only throw more, but also farther and larger. That goes on when the most puffs are reached.
  const float fScale = 0.8f + 0.3f * fStrength;

  for (plUInt32 i = 0; i < uiPuffs; ++i)
  {
    Puff& puff = cloud.m_Puffs.ExpandAndGetRef();
    puff.m_vPosition = hit.m_vPosition;
    puff.m_fAge = 0.0f;
    puff.m_fSeed = m_Random.FloatZeroToOneExclusive();
    puff.m_Kind = i < uiStreaks ? Kind::Streak : (i % 2 == 0 ? Kind::Haze : Kind::Clump);

    // two thirds go on with the bullet or blade, the rest comes back
    const bool bBack = i % 3 == 2;
    plAngle spread = plAngle::MakeFromDegree(bBack ? 60.0f : 32.0f);
    float fSpeed = 0.0f;

    switch (puff.m_Kind)
    {
      case Kind::Haze:
        fSpeed = m_Random.FloatMinMax(0.8f, 4.2f);
        puff.m_fRadius = m_Random.FloatMinMax(0.3f, 0.5f);
        puff.m_fLife = m_Random.FloatMinMax(0.6f, 1.0f);
        break;

      case Kind::Clump:
        fSpeed = m_Random.FloatMinMax(1.5f, 7.5f);
        puff.m_fRadius = m_Random.FloatMinMax(0.14f, 0.3f);
        puff.m_fLife = m_Random.FloatMinMax(0.4f, 0.8f);
        break;

      case Kind::Streak:
        spread = plAngle::MakeFromDegree(bBack ? 55.0f : 38.0f);
        fSpeed = m_Random.FloatMinMax(4.0f, 9.0f);
        puff.m_fRadius = m_Random.FloatMinMax(0.012f, 0.028f);
        puff.m_fLife = m_Random.FloatMinMax(0.25f, 0.5f);
        break;
    }

    puff.m_fRadius *= fScale;
    puff.m_vVelocity = vVelocity + plVec3::MakeRandomDeviation(m_Random, spread, bBack ? -vForward : vForward) * (fSpeed * (bBack ? 0.55f : 1.0f) * fScale);
  }
}

plGoreMist::Cloud& plGoreMist::GetCloud(const plGoreLookPtr& pLook)
{
  for (Cloud& cloud : m_Clouds)
  {
    if (cloud.m_pLook == pLook)
      return cloud;
  }

  Cloud& cloud = m_Clouds.ExpandAndGetRef();
  cloud.m_pLook = pLook;
  return cloud;
}

void plGoreMist::MakeRoom(plUInt32 uiPuffs)
{
  for (plUInt32 uiCount = GetPuffCount(); uiCount + uiPuffs > s_uiMaxPuffs; --uiCount)
  {
    // new puffs come last, so the oldest of a cloud is its first
    Cloud* pOldest = nullptr;
    for (Cloud& cloud : m_Clouds)
    {
      if (!cloud.m_Puffs.IsEmpty() && (pOldest == nullptr || cloud.m_Puffs[0].m_fAge > pOldest->m_Puffs[0].m_fAge))
        pOldest = &cloud;
    }

    if (pOldest == nullptr)
      return;
    pOldest->m_Puffs.RemoveAtAndCopy(0);
  }
}

void plGoreMist::Update(float fTimeStep, const plVec3& vGravity)
{
  for (plUInt32 i = m_Clouds.GetCount(); i-- > 0;)
  {
    Cloud& cloud = m_Clouds[i];
    Move(cloud, fTimeStep, vGravity);

    if (cloud.m_Puffs.IsEmpty())
    {
      m_World.DeleteObjectDelayed(cloud.m_hObject);
      m_Clouds.RemoveAtAndCopy(i);
    }
    else
    {
      Draw(cloud);
    }
  }
}

void plGoreMist::Clear()
{
  for (const Cloud& cloud : m_Clouds)
    m_World.DeleteObjectDelayed(cloud.m_hObject);
  m_Clouds.Clear();
}

plUInt32 plGoreMist::GetPuffCount() const
{
  plUInt32 uiCount = 0;
  for (const Cloud& cloud : m_Clouds)
    uiCount += cloud.m_Puffs.GetCount();
  return uiCount;
}

float plGoreMist::GetReach(const plVec3& vPosition) const
{
  float fReach = 0.0f;
  for (const Cloud& cloud : m_Clouds)
  {
    for (const Puff& puff : cloud.m_Puffs)
      fReach = plMath::Max(fReach, (puff.m_vPosition - vPosition).GetLength());
  }
  return fReach;
}

void plGoreMist::Move(Cloud& ref_cloud, float fTimeStep, const plVec3& vGravity)
{
  for (plUInt32 i = ref_cloud.m_Puffs.GetCount(); i-- > 0;)
  {
    Puff& puff = ref_cloud.m_Puffs[i];
    puff.m_fAge += fTimeStep;
    if (puff.m_fAge >= puff.m_fLife)
    {
      ref_cloud.m_Puffs.RemoveAtAndCopy(i);
      continue;
    }

    const bool bStreak = puff.m_Kind == Kind::Streak;
    puff.m_vVelocity *= plMath::Exp(-(bStreak ? s_fGoreStreakDrag : s_fGoreMistDrag) * fTimeStep);
    puff.m_vVelocity += vGravity * ((bStreak ? s_fGoreStreakWeight : s_fGoreMistWeight) * fTimeStep);
    puff.m_vPosition += puff.m_vVelocity * fTimeStep;
  }
}

void plGoreMist::Draw(Cloud& ref_cloud)
{
  plGameObject* pObject = nullptr;
  plInstancedMeshComponent* pMesh = nullptr;

  if (!m_World.TryGetObject(ref_cloud.m_hObject, pObject))
  {
    const plMaterialResourceHandle hMaterial = ref_cloud.m_pLook->GetMistMaterial();
    if (!hMaterial.IsValid())
      return;

    plGameObjectDesc god;
    god.m_bDynamic = true;
    god.m_sName.Assign("BloodMist");
    god.m_uiStableRandomSeed = 1; // or the object takes one of the world's random numbers
    ref_cloud.m_hObject = m_World.CreateObject(god, pObject);
    pObject->SetCreatedByPrefab(); // keeps it out of saved games, where it would hang in the air for good

    plInstancedMeshComponent::CreateComponent(pObject, pMesh);
    pMesh->SetMesh(GetMesh());
    pMesh->SetMaterial(0, hMaterial);
    pMesh->SetShadowCastMode(plShadowCastMode::Never);
    pMesh->SetSkipGI(true);
  }
  else if (!pObject->TryGetComponentOfBaseType(pMesh))
  {
    return;
  }

  // the instances are relative to the object, which stays near them to keep the numbers small
  const plVec3 vCenter = ref_cloud.m_Puffs[0].m_vPosition;
  pObject->SetGlobalPosition(vCenter);

  // instances are drawn in their order, and the far ones have to come first
  plHybridArray<const Puff*, s_uiMaxPuffs> puffs;
  for (const Puff& puff : ref_cloud.m_Puffs)
    puffs.PushBack(&puff);

  if (const plView* pView = GetGoreMistView(m_World))
  {
    const plVec3 vCamera = pView->GetCullingCamera()->GetPosition();
    puffs.Sort([&](const Puff* pLeft, const Puff* pRight)
      { return (pLeft->m_vPosition - vCamera).GetLengthSquared() > (pRight->m_vPosition - vCamera).GetLengthSquared(); });
  }

  plDynamicArray<plMeshInstanceData> instances;
  instances.Reserve(puffs.GetCount());

  for (const Puff* pPuff : puffs)
  {
    const float fAge = pPuff->m_fAge / pPuff->m_fLife;
    const float fRest = 1.0f - fAge;

    plVec3 vDirection = pPuff->m_vVelocity;
    const float fSpeed = vDirection.GetLength();
    vDirection.NormalizeIfNotZero(plVec3::MakeAxisX()).IgnoreResult();

    // mist swells fast and then slower, a streak is drawn out by its speed
    const bool bStreak = pPuff->m_Kind == Kind::Streak;
    const float fRadius = pPuff->m_fRadius * (bStreak ? 0.4f + 0.6f * fRest : 1.0f - 0.8f * fRest * fRest * fRest);
    const float fStretch = bStreak ? 4.0f + fSpeed * 1.4f : 1.0f + plMath::Min(fSpeed * 0.12f, 0.6f);

    plMeshInstanceData& instance = instances.ExpandAndGetRef();
    instance.m_transform.m_vPosition = pPuff->m_vPosition - vCenter;
    instance.m_transform.m_qRotation = plQuat::MakeShortestRotation(plVec3::MakeAxisX(), vDirection);
    instance.m_transform.m_vScale.Set(fRadius * fStretch, fRadius, fRadius);

    // what GoreMist.h reads: seed, age, how solid it is, opacity
    const float fSolid = bStreak ? 1.0f : (pPuff->m_Kind == Kind::Clump ? 0.5f : 0.0f);
    instance.m_color = plColor(pPuff->m_fSeed, fAge, fSolid, plMath::Min(1.0f, fRest * 1.6f));
  }

  pMesh->SetInstances(instances);
}

plMeshResourceHandle plGoreMist::GetMesh()
{
  plMeshResourceHandle hMesh = plResourceManager::GetExistingResource<plMeshResource>("GoreMist");
  if (hMesh.IsValid())
    return hMesh;

  // the shader sees a smooth ball inside, so a few triangles are enough
  plGeometry geometry;
  geometry.AddGeodesicSphere(1.0f, 1);

  plMeshResourceDescriptor desc;
  plMeshBufferResourceDescriptor& buffer = desc.MeshBufferDesc();
  buffer.AddStream(plMeshVertexStreamType::Position, true);
  buffer.AddStream(plMeshVertexStreamType::NormalTangentAndTexCoord0, true);
  buffer.AddStream(plMeshVertexStreamType::Color0, true);
  buffer.AllocateStreamsFromGeometry(geometry);

  // the layout GoreFlesh.plShader reads
  for (plUInt32 v = 0; v < buffer.GetVertexCount(); ++v)
  {
    buffer.SetTexCoord0(v, plVec2(plGoreSurface::ToTexCoord(plGoreSurface::Mist), 0.0f));
    buffer.SetColor0(v, plColor::White);
  }

  desc.SetMaterial(0, "");
  desc.AddSubMesh(buffer.GetPrimitiveCount(), 0, 0);
  desc.ComputeBounds();

  return plResourceManager::CreateResource<plMeshResource>("GoreMist", std::move(desc), "Gore");
}

#include <GorePlugin/GorePCH.h>

#include <Core/Graphics/Geometry.h>
#include <Core/Interfaces/PhysicsWorldModule.h>
#include <Core/ResourceManager/ResourceManager.h>
#include <Core/World/World.h>
#include <GorePlugin/Character/GoreCharacterData.h>
#include <GorePlugin/Components/GoreComponent.h>
#include <GorePlugin/Kernel/GoreMath.h>
#include <GorePlugin/World/GoreWorldModule.h>
#include <JoltPlugin/Utilities/JoltLooseLimb.h>
#include <RendererCore/Decals/DecalComponent.h>
#include <RendererCore/Decals/DecalResource.h>
#include <RendererCore/Meshes/InstancedMeshComponent.h>
#include <RendererCore/Meshes/MeshComponent.h>

// clang-format off
PL_IMPLEMENT_WORLD_MODULE(plGoreWorldModule);

PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plGoreWorldModule, 1, plRTTINoAllocator)
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  constexpr plUInt32 s_uiGoreMaxDrops = 256;
  constexpr plUInt32 s_uiGoreMaxPools = 16;

  constexpr float s_fGoreDropLife = 4.0f;
  constexpr float s_fGorePoolSeconds = 12.0f;
  constexpr float s_fGoreLimbBleeds = 1.5f;

  /// A limb nobody looks at goes after this time.
  constexpr double s_fGoreLimbStays = 60.0;

  constexpr plUInt32 s_uiGoreFramesUntilCleanup = 600;

  plVec3 GetMiddle(plArrayPtr<const plVec3> points)
  {
    plVec3 vSum = plVec3::MakeZero();
    for (const plVec3& vPoint : points)
      vSum += vPoint;
    return points.IsEmpty() ? vSum : vSum / static_cast<float>(points.GetCount());
  }
} // namespace

plGoreWorldModule::plGoreWorldModule(plWorld* pWorld)
  : plWorldModule(pWorld)
  , m_Mist(*pWorld)
{
}

plGoreWorldModule::~plGoreWorldModule() = default;

void plGoreWorldModule::Initialize()
{
  SUPER::Initialize();

  m_pPhysics = GetWorld()->GetOrCreateModule<plPhysicsWorldModuleInterface>();

  auto desc = PL_CREATE_MODULE_UPDATE_FUNCTION_DESC(plGoreWorldModule::Update, this);
  desc.m_Phase = UpdateFunctionDesc::Phase::PreAsync;
  desc.m_bOnlyUpdateWhenSimulating = true;
  desc.m_fPriority = 100.0f; // before the characters, so each frame starts with its full number of swaps
  RegisterUpdateFunction(desc);
}

void plGoreWorldModule::Deinitialize()
{
  m_Drops.Clear();
  m_Marks.Clear();
  m_Pools.Clear();
  m_Limbs.Clear();
  m_Mist.Forget();
  m_pPhysics = nullptr;

  SUPER::Deinitialize();
}

void plGoreWorldModule::Clear()
{
  while (!m_Limbs.IsEmpty())
    RemoveLimb(m_Limbs.GetCount() - 1);

  for (const plGameObjectHandle& hMark : m_Marks)
    GetWorld()->DeleteObjectDelayed(hMark);
  m_Marks.Clear();

  for (const Pool& pool : m_Pools)
    GetWorld()->DeleteObjectDelayed(pool.m_hObject);
  m_Pools.Clear();

  m_Mist.Clear();

  // the next update takes them off the screen
  for (Drops& drops : m_Drops)
    drops.m_Drops.Clear();
}

bool plGoreWorldModule::TryTakeSwap()
{
  if (m_uiSwaps >= s_uiSwapsPerFrame)
    return false;

  ++m_uiSwaps;
  return true;
}

void plGoreWorldModule::Update(const UpdateContext& context)
{
  PL_IGNORE_UNUSED(context);
  m_uiSwaps = 0;

  if (++m_uiFrame % s_uiGoreFramesUntilCleanup == 0)
    plGoreCharacterData::FreeUnused(plTime::MakeFromSeconds(60));

  if (m_Drops.IsEmpty() && m_Pools.IsEmpty() && m_Limbs.IsEmpty() && m_Mist.IsEmpty())
    return;

  const plGoreRules rules = plGoreRules::GetCurrent();
  const float fTimeStep = GetWorld()->GetClock().GetTimeDiff().AsFloatInSeconds();

  UpdateLimbs(fTimeStep, rules);
  UpdatePools(fTimeStep);

  for (Drops& drops : m_Drops)
  {
    if (!drops.m_Drops.IsEmpty())
      UpdateDrops(drops, fTimeStep, rules);
    if (!drops.m_Drops.IsEmpty() || drops.m_bDrawn)
      DrawDrops(drops);
  }

  m_Mist.Update(fTimeStep, m_pPhysics != nullptr ? m_pPhysics->GetGravity() : plVec3(0, 0, -9.81f));
}

//////////////////////////////////////////////////////////////////////////
// Loose limbs

plGameObjectHandle plGoreWorldModule::AddLooseLimb(const LooseLimb& limb)
{
  const plGoreRules rules = plGoreRules::GetCurrent();
  while (!m_Limbs.IsEmpty() && m_Limbs.GetCount() >= rules.m_uiMaxLooseLimbs)
    RemoveLimb(0);

  if (rules.m_uiMaxLooseLimbs == 0)
    return {};

  plWorld& world = *GetWorld();

  plTransform start = limb.m_Transform;
  start.m_vPosition += GetWayOutOfFloor(limb);

  plGameObjectDesc god;
  god.m_bDynamic = true;
  god.m_sName.Assign("LooseLimb");
  god.m_LocalPosition = start.m_vPosition;
  god.m_LocalRotation = start.m_qRotation;

  plGameObject* pObject = nullptr;
  const plGameObjectHandle hObject = world.CreateObject(god, pObject);

  for (const LooseLimb::Mesh& mesh : limb.m_Meshes)
  {
    plMeshComponent* pMesh = nullptr;
    plMeshComponent::CreateComponent(pObject, pMesh);
    pMesh->SetMesh(mesh.m_hMesh);
    pMesh->SetSkipGI(mesh.m_bFlesh);
    pMesh->SetColor(mesh.m_Color);

    for (plUInt32 i = 0; i < mesh.m_Materials.GetCount(); ++i)
    {
      if (mesh.m_Materials[i].IsValid())
        pMesh->SetMaterial(i, mesh.m_Materials[i]);
    }
  }

  plJoltLooseLimbDesc desc;
  desc.m_Points = limb.m_Points;
  desc.m_StartTransform = start;
  desc.m_vLinearVelocity = limb.m_vLinearVelocity;
  desc.m_vAngularVelocity = limb.m_vAngularVelocity;
  desc.m_uiCollisionLayer = limb.m_uiCollisionLayer;
  if (plJoltLooseLimb::SetUp(*pObject, desc).Failed())
  {
    // without physics it would hang in the air
    plLog::Error("Gore: a loose limb has no valid shape or place and is left out.");
    world.DeleteObjectDelayed(hObject);
    return {};
  }

  PlacedLimb& placed = m_Limbs.ExpandAndGetRef();
  placed.m_hObject = hObject;
  placed.m_hCharacter = limb.m_hCharacter;
  placed.m_pLook = limb.m_pLook;
  placed.m_vWound = limb.m_vWound;
  placed.m_vWoundNormal = limb.m_vWoundNormal;
  placed.m_vMiddle = start.TransformPosition(GetMiddle(limb.m_Points));
  placed.m_Created = world.GetClock().GetAccumulatedTime();
  return hObject;
}

plVec3 plGoreWorldModule::GetWayOutOfFloor(const LooseLimb& limb) const
{
  // deeper than a body sinks in, and too short to reach the top of a table above it
  constexpr float fDeepest = 0.2f;

  if (m_pPhysics == nullptr)
    return plVec3::MakeZero();

  plVec3 vDown = m_pPhysics->GetGravity();
  if (vDown.NormalizeIfNotZero(plVec3::MakeZero()).Failed())
    return plVec3::MakeZero();

  plPhysicsQueryParameters query(limb.m_uiCollisionLayer, plPhysicsShapeType::Static);
  query.m_bIgnoreInitialOverlap = true;

  const plVec3 vMiddle = limb.m_Transform.TransformPosition(GetMiddle(limb.m_Points));

  float fUp = 0.0f;
  for (const plVec3& vPoint : limb.m_Points)
  {
    const plVec3 vPosition = limb.m_Transform.TransformPosition(vPoint);
    if ((vPosition - vMiddle).Dot(vDown) < 0.0f)
      continue;

    plPhysicsCastResult floor;
    if (m_pPhysics->Raycast(floor, vPosition - vDown * fDeepest, vDown, fDeepest, query) && floor.m_vNormal.Dot(vDown) < -0.5f)
      fUp = plMath::Max(fUp, fDeepest - floor.m_fDistance);
  }
  return vDown * -fUp;
}

void plGoreWorldModule::RemoveLimb(plUInt32 uiIndex)
{
  const PlacedLimb limb = m_Limbs[uiIndex];
  m_Limbs.RemoveAtAndCopy(uiIndex);

  // a weapon in the hand of a limb belongs to the character
  plGoreComponent* pCharacter = nullptr;
  if (GetWorld()->TryGetComponent(limb.m_hCharacter, pCharacter))
    pCharacter->TakeBackAttachments(limb.m_hObject);

  GetWorld()->DeleteObjectDelayed(limb.m_hObject);
}

void plGoreWorldModule::UpdateLimbs(float fTimeStep, const plGoreRules& rules)
{
  const plTime tNow = GetWorld()->GetClock().GetAccumulatedTime();

  for (plUInt32 i = m_Limbs.GetCount(); i-- > 0;)
  {
    plGameObject* pObject = nullptr;
    if (!GetWorld()->TryGetObject(m_Limbs[i].m_hObject, pObject))
    {
      m_Limbs.RemoveAtAndCopy(i);
      continue;
    }

    // an explosion presses a limb into the floor harder than the floor pushes back
    plJoltLooseLimb::KeepOutside(*pObject, m_Limbs[i].m_vMiddle);

    const double fAge = (tNow - m_Limbs[i].m_Created).GetSeconds();

    if (fAge < s_fGoreLimbBleeds && rules.m_fBlood > 0.0f)
    {
      const plTransform transform = pObject->GetGlobalTransform();

      Spray spray;
      spray.m_vPosition = transform.TransformPosition(m_Limbs[i].m_vWound);
      spray.m_vDirection = transform.TransformDirection(m_Limbs[i].m_vWoundNormal);
      spray.m_vVelocity = pObject->GetLinearVelocity();
      spray.m_fDrops = 14.0f * fTimeStep;
      spray.m_fSpeed = 0.8f;
      AddSpray(m_Limbs[i].m_pLook, spray);
    }

    if (m_Limbs.GetCount() > rules.m_uiMaxLooseLimbs || (fAge > s_fGoreLimbStays && pObject->GetVisibilityState() == plVisibilityState::Invisible))
      RemoveLimb(i);
  }
}

//////////////////////////////////////////////////////////////////////////
// Blood

void plGoreWorldModule::AddSpray(const plGoreLookPtr& pLook, const Spray& spray)
{
  const float fAmount = plGoreRules::GetCurrent().m_fBlood;
  if (pLook == nullptr || fAmount <= 0.0f || pLook->m_fBloodAmount <= 0.0f)
    return;

  plRandom& random = GetWorld()->GetRandomNumberGenerator();

  const float fDrops = spray.m_fDrops * fAmount * pLook->m_fBloodAmount;
  plUInt32 uiDrops = static_cast<plUInt32>(fDrops);
  if (random.FloatZeroToOneExclusive() < fDrops - uiDrops)
    ++uiDrops;

  Drops* pDrops = nullptr;
  plUInt32 uiExisting = 0;
  for (Drops& drops : m_Drops)
  {
    uiExisting += drops.m_Drops.GetCount();
    if (drops.m_pLook == pLook)
      pDrops = &drops;
  }
  if (pDrops == nullptr)
  {
    pDrops = &m_Drops.ExpandAndGetRef();
    pDrops->m_pLook = pLook;
  }

  uiDrops = plMath::Min(uiDrops, s_uiGoreMaxDrops - plMath::Min(uiExisting, s_uiGoreMaxDrops));

  plVec3 vDirection = spray.m_vDirection;
  vDirection.NormalizeIfNotZero(plVec3::MakeAxisZ()).IgnoreResult();

  for (plUInt32 i = 0; i < uiDrops; ++i)
  {
    Drop& drop = pDrops->m_Drops.ExpandAndGetRef();
    drop.m_vPosition = spray.m_vPosition;
    drop.m_vChecked = spray.m_vPosition;
    drop.m_vVelocity = spray.m_vVelocity + plVec3::MakeRandomDeviation(random, spray.m_Spread, vDirection) * spray.m_fSpeed * random.FloatMinMax(0.35f, 1.2f);
    drop.m_fRadius = random.FloatMinMax(0.0025f, 0.008f);
    drop.m_fLife = s_fGoreDropLife;
  }
}

void plGoreWorldModule::UpdateDrops(Drops& ref_drops, float fTimeStep, const plGoreRules& rules)
{
  const plVec3 vGravity = m_pPhysics != nullptr ? m_pPhysics->GetGravity() : plVec3(0, 0, -9.81f);
  const plPhysicsQueryParameters query(0, plPhysicsShapeType::Static);

  for (plUInt32 i = ref_drops.m_Drops.GetCount(); i-- > 0;)
  {
    Drop& drop = ref_drops.m_Drops[i];
    drop.m_vVelocity += vGravity * fTimeStep;
    drop.m_vVelocity *= plMath::Max(0.0f, 1.0f - 0.4f * fTimeStep);
    drop.m_vPosition += drop.m_vVelocity * fTimeStep;
    drop.m_fLife -= fTimeStep;

    // half of the drops look for a wall in one frame, the others in the next
    bool bLanded = false;
    if (m_pPhysics != nullptr && ((i + m_uiFrame) & 1) == 0)
    {
      plVec3 vWay = drop.m_vPosition - drop.m_vChecked;
      const float fWay = vWay.GetLength();
      if (fWay > 0.001f)
      {
        plPhysicsCastResult hit;
        bLanded = m_pPhysics->Raycast(hit, drop.m_vChecked, vWay / fWay, fWay, query);
        if (bLanded)
          AddMark(*ref_drops.m_pLook, hit.m_vPosition, hit.m_vNormal, drop.m_vVelocity, drop.m_fRadius, rules);
        drop.m_vChecked = drop.m_vPosition;
      }
    }

    if (bLanded || drop.m_fLife <= 0.0f)
      ref_drops.m_Drops.RemoveAtAndSwap(i);
  }
}

void plGoreWorldModule::DrawDrops(Drops& ref_drops)
{
  plWorld& world = *GetWorld();

  plGameObject* pObject = nullptr;
  plInstancedMeshComponent* pMesh = nullptr;

  if (!world.TryGetObject(ref_drops.m_hObject, pObject))
  {
    plGameObjectDesc god;
    god.m_bDynamic = true;
    god.m_sName.Assign("BloodDrops");
    ref_drops.m_hObject = world.CreateObject(god, pObject);

    plInstancedMeshComponent::CreateComponent(pObject, pMesh);
    pMesh->SetMesh(GetDropMesh());
    pMesh->SetMaterial(0, ref_drops.m_pLook->m_hFlesh);
    pMesh->SetShadowCastMode(plShadowCastMode::Never);
    pMesh->SetSkipGI(true);
  }
  else if (!pObject->TryGetComponentOfBaseType(pMesh))
  {
    return;
  }

  // the instances are relative to the object, which stays near them to keep the numbers small
  plVec3 vCenter = plVec3::MakeZero();
  if (!ref_drops.m_Drops.IsEmpty())
  {
    vCenter = ref_drops.m_Drops[0].m_vPosition;
    pObject->SetGlobalPosition(vCenter);
  }

  plDynamicArray<plMeshInstanceData> instances;
  instances.Reserve(ref_drops.m_Drops.GetCount());

  for (const Drop& drop : ref_drops.m_Drops)
  {
    plVec3 vDirection = drop.m_vVelocity;
    const float fSpeed = vDirection.GetLength();
    vDirection.NormalizeIfNotZero(plVec3::MakeAxisX()).IgnoreResult();
    const float fStretch = plMath::Min(1.0f + fSpeed * 0.4f, 4.0f);

    plMeshInstanceData& instance = instances.ExpandAndGetRef();
    instance.m_transform.m_vPosition = drop.m_vPosition - vCenter;
    instance.m_transform.m_qRotation = plQuat::MakeShortestRotation(plVec3::MakeAxisX(), vDirection);
    instance.m_transform.m_vScale.Set(drop.m_fRadius * fStretch, drop.m_fRadius, drop.m_fRadius);
    instance.m_color = plColor::White;
  }

  pMesh->SetInstances(instances);
  ref_drops.m_bDrawn = !instances.IsEmpty();
}

plMeshResourceHandle plGoreWorldModule::GetDropMesh()
{
  if (m_hDropMesh.IsValid())
    return m_hDropMesh;

  m_hDropMesh = plResourceManager::GetExistingResource<plMeshResource>("GoreDrop");
  if (m_hDropMesh.IsValid())
    return m_hDropMesh;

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
    const plVec3 vPosition = buffer.GetPosition(v);
    buffer.SetTexCoord0(v, plVec2(plGoreSurface::ToTexCoord(plGoreSurface::Drop), 0.5f));
    buffer.SetColor0(v, plColor(vPosition.x, vPosition.y, vPosition.z, 1.0f));
  }

  desc.SetMaterial(0, "");
  desc.AddSubMesh(buffer.GetPrimitiveCount(), 0, 0);
  desc.ComputeBounds();

  m_hDropMesh = plResourceManager::CreateResource<plMeshResource>("GoreDrop", std::move(desc), "Gore");
  return m_hDropMesh;
}

void plGoreWorldModule::AddMark(const plGoreLook& look, const plVec3& vPosition, const plVec3& vNormal, const plVec3& vVelocity, float fRadius, const plGoreRules& rules)
{
  if (look.m_BloodMarks.IsEmpty() || rules.m_uiMaxBloodMarks == 0)
    return;

  plRandom& random = GetWorld()->GetRandomNumberGenerator();

  // many small drops land in the same place, a third of them is enough
  if (random.FloatZeroToOneExclusive() > 0.35f)
    return;

  const float fSize = plMath::Clamp(fRadius * 28.0f * (0.7f + vVelocity.GetLength() * 0.12f), 0.06f, 0.4f);

  while (m_Marks.GetCount() >= rules.m_uiMaxBloodMarks)
  {
    GetWorld()->DeleteObjectDelayed(m_Marks.PeekFront());
    m_Marks.PopFront();
  }

  const plDecalResourceHandle& hDecal = look.m_BloodMarks[random.UIntInRange(look.m_BloodMarks.GetCount())];
  m_Marks.PushBack(AddDecal(hDecal, look.m_BloodColor, vPosition, vNormal, vVelocity, plVec3(0.12f, fSize, fSize), 0.0f));
}

plGameObjectHandle plGoreWorldModule::AddDecal(const plDecalResourceHandle& hDecal, const plColorGammaUB& color, const plVec3& vPosition, const plVec3& vNormal, const plVec3& vVelocity, const plVec3& vExtents, float fSortOrder)
{
  plRandom& random = GetWorld()->GetRandomNumberGenerator();

  // decals look along X, into the surface, and a splash in the texture flies toward Z
  const plQuat qSurface = plQuat::MakeShortestRotation(plVec3::MakeAxisX(), -vNormal);
  plAngle turn = plAngle::MakeFromDegree(random.FloatMinMax(0.0f, 360.0f));

  const plVec3 vSplash = qSurface.GetInverse() * vVelocity;
  if (plVec2(vSplash.y, vSplash.z).GetLength() > 0.35f * plMath::Abs(vSplash.x) + 0.01f)
    turn = plMath::ATan2(-vSplash.y, vSplash.z) + plAngle::MakeFromDegree(random.FloatMinMax(-12.0f, 12.0f));

  plGameObjectDesc god;
  god.m_bDynamic = true;
  god.m_sName.Assign("BloodMark");
  god.m_LocalPosition = vPosition;
  god.m_LocalRotation = qSurface * plQuat::MakeFromAxisAndAngle(plVec3::MakeAxisX(), turn);

  plGameObject* pObject = nullptr;
  const plGameObjectHandle hObject = GetWorld()->CreateObject(god, pObject);

  plDecalComponent* pDecal = nullptr;
  plDecalComponent::CreateComponent(pObject, pDecal);
  pDecal->SetDecal(0, hDecal);
  pDecal->SetColor(color);
  pDecal->SetExtents(vExtents);
  pDecal->SetSortOrder(fSortOrder);
  return hObject;
}

bool plGoreWorldModule::AddPool(const plGoreLookPtr& pLook, const plVec3& vPosition, float fRadius)
{
  if (pLook == nullptr || !pLook->m_hBloodPool.IsValid() || pLook->m_fBloodAmount <= 0.0f || plGoreRules::GetCurrent().m_fBlood < 1.0f || m_pPhysics == nullptr)
    return false;

  plVec3 vDown = m_pPhysics->GetGravity();
  if (vDown.NormalizeIfNotZero(plVec3(0, 0, -1)).Failed())
    return false;

  plPhysicsCastResult ground;
  if (!m_pPhysics->Raycast(ground, vPosition - vDown * 0.1f, vDown, 1.5f, plPhysicsQueryParameters(0, plPhysicsShapeType::Static)))
    return false;

  // blood runs off a slope
  if (ground.m_vNormal.Dot(-vDown) < 0.85f)
    return false;

  while (m_Pools.GetCount() >= s_uiGoreMaxPools)
  {
    GetWorld()->DeleteObjectDelayed(m_Pools.PeekFront().m_hObject);
    m_Pools.PopFront();
  }

  Pool& pool = m_Pools.ExpandAndGetRef();
  pool.m_fRadius = fRadius * plMath::Clamp(pLook->m_fBloodAmount, 0.5f, 1.5f);
  pool.m_hObject = AddDecal(pLook->m_hBloodPool, pLook->m_BloodColor, ground.m_vPosition, ground.m_vNormal, plVec3::MakeZero(), plVec3(0.1f, 0.05f, 0.05f), -1.0f);
  return true;
}

void plGoreWorldModule::UpdatePools(float fTimeStep)
{
  for (Pool& pool : m_Pools)
  {
    if (pool.m_fAge >= s_fGorePoolSeconds)
      continue;

    pool.m_fAge += fTimeStep;

    plGameObject* pObject = nullptr;
    plDecalComponent* pDecal = nullptr;
    if (!GetWorld()->TryGetObject(pool.m_hObject, pObject) || !pObject->TryGetComponentOfBaseType(pDecal))
      continue;

    // fast at first, then slower and slower
    const float fRest = 1.0f - plMath::Min(pool.m_fAge / s_fGorePoolSeconds, 1.0f);
    const float fSize = pool.m_fRadius * 2.0f * (0.05f + 0.95f * (1.0f - fRest * fRest));
    pDecal->SetExtents(plVec3(0.1f, fSize, fSize));
  }
}

#include <GorePlugin/GorePCH.h>

#include <Core/GameApplication/GameApplicationBase.h>
#include <Core/Graphics/Camera.h>
#include <Core/ResourceManager/ResourceManager.h>
#include <Core/WorldSerializer/WorldReader.h>
#include <Core/WorldSerializer/WorldWriter.h>
#include <GameEngine/Animation/Skeletal/AnimatedMeshComponent.h>
#include <GameEngine/Animation/Skeletal/JointAttachmentComponent.h>
#include <GameEngine/Messages/DamageMessage.h>
#include <GorePlugin/Components/GoreComponent.h>
#include <GorePlugin/Components/GoreSurfaceComponent.h>
#include <GorePlugin/Kernel/GoreMath.h>
#include <GorePlugin/World/GoreWorldModule.h>
#include <JoltPlugin/Components/JoltHitboxComponent.h>
#include <JoltPlugin/Components/JoltRagdollComponent.h>
#include <RendererCore/AnimationSystem/Declarations.h>
#include <RendererCore/AnimationSystem/SkeletonResource.h>
#include <RendererCore/Hair/HairComponent.h>
#include <RendererCore/Pipeline/View.h>
#include <RendererCore/RenderWorld/RenderWorld.h>

// clang-format off
PL_BEGIN_COMPONENT_TYPE(plGoreComponent, 1, plComponentMode::Dynamic)
{
  PL_BEGIN_PROPERTIES
  {
    PL_ACCESSOR_PROPERTY("Profile", GetProfileFile, SetProfileFile)->AddAttributes(new plAssetBrowserAttribute("CompatibleAsset_CustomData", "plGoreProfile"), new plDefaultValueAttribute("{ e3e4e97f-dfec-48ac-b181-e89dfe5044c5 }")),
    PL_MEMBER_PROPERTY("ImportantCharacter", m_bImportantCharacter),
    PL_ACCESSOR_PROPERTY("State", GetState, SetState)->AddAttributes(new plHiddenAttribute()),
  }
  PL_END_PROPERTIES;
  PL_BEGIN_MESSAGEHANDLERS
  {
    PL_MESSAGE_HANDLER(plMsgDamage, OnMsgDamage),
    PL_MESSAGE_HANDLER(plMsgGoreHit, OnMsgGoreHit),
  }
  PL_END_MESSAGEHANDLERS;
  PL_BEGIN_MESSAGESENDERS
  {
    PL_MESSAGE_SENDER(m_LimbLostSender),
    PL_MESSAGE_SENDER(m_LimbsRestoredSender),
  }
  PL_END_MESSAGESENDERS;
  PL_BEGIN_FUNCTIONS
  {
    PL_SCRIPT_FUNCTION_PROPERTY(Wound, In, "Position", In, "Direction", In, "Blade", In, "Width", In, "Length", In, "Depth"),
    PL_SCRIPT_FUNCTION_PROPERTY(LoseLimb, In, "Joint"),
    PL_SCRIPT_FUNCTION_PROPERTY(LoseLimbAt, In, "Position"),
    PL_SCRIPT_FUNCTION_PROPERTY(HasLostLimb, In, "Joint"),
    PL_SCRIPT_FUNCTION_PROPERTY(SetDead, In, "Dead"),
    PL_SCRIPT_FUNCTION_PROPERTY(IsDead),
    PL_SCRIPT_FUNCTION_PROPERTY(Reset),
    PL_SCRIPT_FUNCTION_PROPERTY(SetShared, In, "Shared"),
  }
  PL_END_FUNCTIONS;
  PL_BEGIN_ATTRIBUTES
  {
    new plCategoryAttribute("Gore"),
  }
  PL_END_ATTRIBUTES;
}
PL_END_COMPONENT_TYPE;
// clang-format on

namespace
{
  /// Assets/Gore/GoreHuman.plCustomDataAsset
  constexpr const char* s_szGoreDefaultProfile = "{ e3e4e97f-dfec-48ac-b181-e89dfe5044c5 }";

  constexpr plUInt32 s_uiGoreMaxWaitingHits = 16;

  /// Smaller holes would cost as much as big ones and look no better than painted wounds.
  constexpr float s_fGoreSmallestHole = 0.03f;

  /// A character that dies from a hit still shows it, also when dead bodies can't be hurt.
  constexpr double s_fGoreDeathGrace = 0.35;

  constexpr double s_fGoreEarlyHitLives = 2.0;

  /// Seconds between two looks at what the character wears, and at one that is still loading and has no wounds.
  constexpr double s_fGoreCheckInterval = 0.5;
  constexpr double s_fGoreLoadInterval = 0.1;

  constexpr float s_fGoreStumpBleeds = 5.0f;
  constexpr double s_fGoreFatalDamage = 1000000.0;

  /// A hit further away from every bone belongs to no part of the body.
  constexpr float s_fGoreFarFromBody = 0.6f;

  /// How much faster than the body a limb can move when it comes off, in meters and radians per second.
  constexpr float s_fGoreLimbSpeed = 5.0f;
  constexpr float s_fGoreLimbSpin = 12.0f;

  plVec3 LimitGoreSpeed(const plVec3& vVelocity, float fFastest)
  {
    const float fSpeed = vVelocity.GetLength();
    return fSpeed > fFastest ? vVelocity * (fFastest / fSpeed) : vVelocity;
  }

  float GetGoreSegmentDistance(const plVec3& a0, const plVec3& a1, const plVec3& b0, const plVec3& b1)
  {
    const plVec3 a = a1 - a0, b = b1 - b0, r = a0 - b0;
    const float aa = a.GetLengthSquared(), bb = b.GetLengthSquared(), ab = a.Dot(b), ar = a.Dot(r), br = b.Dot(r);
    const float fDenominator = aa * bb - ab * ab;

    float s = fDenominator > 1e-9f ? plMath::Saturate((ab * br - ar * bb) / fDenominator) : 0.0f;
    const float t = bb > 1e-9f ? plMath::Saturate((ab * s + br) / bb) : 0.0f;
    s = aa > 1e-9f ? plMath::Saturate((ab * t - ar) / aa) : 0.0f;

    return (a0 + a * s - b0 - b * t).GetLength();
  }

  /// Calls the function for an object and everything below it. Another character below has its own gore component.
  template <typename Function>
  void ForEachGoreObject(plGameObject& ref_object, const plGoreComponent* pCharacter, Function function)
  {
    plGoreComponent* pOther = nullptr;
    if (ref_object.TryGetComponentOfBaseType(pOther) && pOther != pCharacter)
      return;

    function(ref_object);

    for (auto it = ref_object.GetChildren(); it.IsValid(); ++it)
      ForEachGoreObject(*it, pCharacter, function);
  }

  /// Is this mesh moved by the skeleton? A gun in the character's hand has a skeleton of its own.
  bool BelongsToGoreSkeleton(const plMeshResource& mesh, const plSkeleton& skeleton)
  {
    plUInt32 uiKnown = 0;
    for (auto it : mesh.m_Bones)
      uiKnown += skeleton.FindJointByName(it.Key()) != plInvalidJointIndex ? 1 : 0;

    return uiKnown > 0 && uiKnown * 2 >= mesh.m_Bones.GetCount();
  }

  plUInt32 GetGoreVisibleRules(const plGoreRules& rules)
  {
    return (rules.m_bWounds ? 1 : 0) | (rules.m_bHoles ? 2 : 0) | (rules.m_bLimbs ? 4 : 0);
  }
} // namespace

plGoreComponent::plGoreComponent()
{
  m_hProfile = plResourceManager::LoadResource<plGoreProfileResource>(s_szGoreDefaultProfile);
}

plGoreComponent::~plGoreComponent() = default;

void plGoreComponent::SerializeComponent(plWorldWriter& inout_stream) const
{
  SUPER::SerializeComponent(inout_stream);
  auto& s = inout_stream.GetStream();

  s << m_hProfile;
  s << m_bImportantCharacter;
  s << m_bDead;

  const plDataBuffer state = GetState();
  s.WriteArray(state).IgnoreResult();
}

void plGoreComponent::DeserializeComponent(plWorldReader& inout_stream)
{
  SUPER::DeserializeComponent(inout_stream);
  auto& s = inout_stream.GetStream();

  s >> m_hProfile;
  s >> m_bImportantCharacter;
  s >> m_bDead;

  plDataBuffer state;
  if (s.ReadArray(state).Succeeded())
    SetState(state);
}

void plGoreComponent::OnActivated()
{
  SUPER::OnActivated();
  m_bRebuild = !m_State.IsEmpty();
  m_NextCheck = plTime::MakeZero();
}

void plGoreComponent::OnDeactivated()
{
  RemoveVisuals();
  ForgetParts();

  // both may be different when the character comes back
  m_pLook = nullptr;
  m_bFailed = false;

  SUPER::OnDeactivated();
}

void plGoreComponent::OnSimulationStarted()
{
  SUPER::OnSimulationStarted();

  // prepared ahead, so the first hit shows at once
  if (GetStateRules().m_bWounds)
    PrepareCharacter();

  // characters that enter the world together take turns
  m_NextCheck = GetWorld()->GetClock().GetAccumulatedTime() + plTime::MakeFromSeconds(GetWorld()->GetRandomNumberGenerator().DoubleMinMax(0.0, s_fGoreLoadInterval));
}

void plGoreComponent::SetProfile(const plGoreProfileResourceHandle& hProfile)
{
  m_hProfile = hProfile;
  m_pLook = nullptr;
  m_bFailed = false;
}

//////////////////////////////////////////////////////////////////////////
// Hits

void plGoreComponent::OnMsgDamage(plMsgDamage& ref_msg)
{
  if (m_bWoundsFromDamage && !m_bKilling && !ref_msg.m_vGlobalPosition.IsZero() && ref_msg.m_fDamage > 0.0)
  {
    plMsgGoreHit hit;
    hit.m_vPosition = ref_msg.m_vGlobalPosition;
    hit.m_vDirection = ref_msg.m_vImpactDirection;
    hit.m_sHitObjectName = ref_msg.m_sHitObjectName;
    hit.SetSizeFromDamage(static_cast<float>(ref_msg.m_fDamage));
    AddHit(hit);
  }

  // An event stops at the first object that handles it. That must not be this one, just because of the wounds.
  for (const plComponent* pComponent : GetOwner()->GetComponents())
  {
    if (pComponent != this && pComponent->IsActive() && pComponent->HandlesMessage(ref_msg))
      return;
  }

  if (plGameObject* pParent = GetOwner()->GetParent())
    pParent->SendEventMessage(ref_msg, this);
}

void plGoreComponent::OnMsgGoreHit(plMsgGoreHit& ref_msg)
{
  AddHit(ref_msg);
}

void plGoreComponent::Wound(const plVec3& vPosition, const plVec3& vDirection, const plVec3& vBlade, float fWidth, float fLength, float fDepth)
{
  plMsgGoreHit hit;
  hit.m_vPosition = vPosition;
  hit.m_vDirection = vDirection;
  hit.m_vBlade = vBlade;
  hit.m_Kind = fLength > fWidth ? plGoreWoundKind::Blade : plGoreWoundKind::Bullet;
  hit.m_fWidth = fWidth;
  hit.m_fLength = fLength;
  hit.m_fDepth = fDepth;
  hit.m_bBreaksBone = fWidth >= 0.06f || fLength > fWidth;
  AddHit(hit);
}

bool plGoreComponent::CanBeHurt() const
{
  const plGoreRules rules = GetStateRules();
  if (!rules.m_bWounds || !IsActiveAndSimulating())
    return false;

  return !m_bDead || rules.m_bDamageAfterDeath || (GetWorld()->GetClock().GetAccumulatedTime() - m_TimeOfDeath).GetSeconds() < s_fGoreDeathGrace;
}

bool plGoreComponent::WantsRealHole(const plMsgGoreHit& hit) const
{
  const plGoreRules rules = GetStateRules();
  if (!rules.m_bHoles || plMath::Max(hit.m_fWidth, hit.m_fLength) < s_fGoreSmallestHole)
    return false;

  // how far away the other players are is not known here
  if (m_bImportantCharacter || m_bShared)
    return true;

  const plView* pView = plRenderWorld::GetViewByUsageHint(plCameraUsageHint::MainView, plCameraUsageHint::EditorView, GetWorld());
  if (pView == nullptr)
    return true;

  return (pView->GetCullingCamera()->GetPosition() - hit.m_vPosition).GetLengthSquared() < plMath::Square(rules.m_fHoleDistance);
}

void plGoreComponent::AddHit(const plMsgGoreHit& hit)
{
  if (!CanBeHurt() || !hit.m_vPosition.IsValid() || !hit.m_vDirection.IsValid() || !hit.m_vBlade.IsValid())
    return;
  if (!(hit.m_fWidth > 0.0f) || !(hit.m_fDepth > 0.0f))
    return;

  if (!PrepareCharacter())
  {
    if (!m_bFailed)
      AddEarlyHit(hit);
    return;
  }

  if (QueueHit(hit, WantsRealHole(hit)).Failed())
  {
    // a piece of clothing may be gone, so look at once
    AddEarlyHit(hit);
    m_NextCheck = plTime::MakeZero();
  }

  // most of the blood goes on with the bullet or blade, some of it comes back
  plGoreWorldModule* pModule = GetWorld()->GetOrCreateModule<plGoreWorldModule>();
  const float fDrops = plMath::Clamp(plMath::Max(hit.m_fWidth, hit.m_fLength * 0.7f) * 200.0f, 3.0f, 24.0f);

  plGoreWorldModule::Spray spray;
  spray.m_vPosition = hit.m_vPosition;
  spray.m_vDirection = hit.m_vDirection.IsZero() ? plVec3::MakeAxisZ() : hit.m_vDirection;
  spray.m_vVelocity = GetOwner()->GetLinearVelocity();
  spray.m_fDrops = fDrops * 0.7f;
  spray.m_fSpeed = 3.5f;
  spray.m_Spread = plAngle::MakeFromDegree(30.0f);
  pModule->AddSpray(m_pLook, spray);

  spray.m_vDirection = -spray.m_vDirection;
  spray.m_fDrops = fDrops * 0.3f;
  spray.m_fSpeed = 1.5f;
  spray.m_Spread = plAngle::MakeFromDegree(50.0f);
  pModule->AddSpray(m_pLook, spray);

  pModule->GetMist().Add(m_pLook, hit, GetOwner()->GetLinearVelocity());
}

/// Keeps the hit relative to the character, because the pose it belongs to is gone by the time it can be used.
void plGoreComponent::AddEarlyHit(const plMsgGoreHit& hit)
{
  if (m_EarlyHits.GetCount() >= s_uiGoreMaxWaitingHits)
    return;

  const plTransform toCharacter = GetCharacterFrame().GetInverse();

  EarlyHit& early = m_EarlyHits.ExpandAndGetRef();
  early.m_Hit = hit;
  early.m_Hit.m_vPosition = toCharacter.TransformPosition(hit.m_vPosition);
  early.m_Hit.m_vDirection = toCharacter.TransformDirection(hit.m_vDirection);
  early.m_Hit.m_vBlade = toCharacter.TransformDirection(hit.m_vBlade);
  early.m_bHole = WantsRealHole(hit);
  early.m_Time = GetWorld()->GetClock().GetAccumulatedTime();
}

/// \a hit is in world space.
plResult plGoreComponent::QueueHit(const plMsgGoreHit& hit, bool bHole)
{
  if (m_NewHits.GetCount() >= s_uiGoreMaxWaitingHits)
    return PL_SUCCESS;

  plGorePose pose;
  if (!CapturePose(pose))
    return PL_FAILURE;

  const plTransform frame = GetCharacterFrame();
  const plTransform toCharacter = frame.GetInverse();

  plMsgGoreHit local = hit;
  local.m_vPosition = toCharacter.TransformPosition(hit.m_vPosition);
  local.m_vDirection = toCharacter.TransformDirection(hit.m_vDirection);
  local.m_vBlade = toCharacter.TransformDirection(hit.m_vBlade);

  plGoreNewHit newHit;
  FindPlaces(local, pose, newHit);
  if (newHit.m_Places.IsEmpty())
    return PL_SUCCESS;

  // from metres in the world to metres of the mesh
  const plGoreMeshSource body = GetSource(m_Parts[m_pCharacter->GetMainMesh()]);
  const plVec3 vScale = body.IsValid() ? body.GetOwner().GetGlobalTransform().m_vScale.CompMul(body.GetRootTransform().m_vScale) : plVec3(1.0f);
  const float fSize = 1.0f / (m_pLook->m_fToughness * plMath::Max(0.01f, (plMath::Abs(vScale.x) + plMath::Abs(vScale.y) + plMath::Abs(vScale.z)) / 3.0f));

  newHit.m_fWidth = hit.m_fWidth * fSize;
  newHit.m_fLength = hit.m_fLength * fSize;
  newHit.m_fDepth = hit.m_fDepth * fSize;
  newHit.m_Kind = hit.m_Kind;
  newHit.m_bBreaksBone = hit.m_bBreaksBone;
  newHit.m_bHole = bHole;
  m_NewHits.PushBack(std::move(newHit));
  return PL_SUCCESS;
}

void plGoreComponent::QueueEarlyHits()
{
  const plTransform frame = GetCharacterFrame();
  const plTime tNow = GetWorld()->GetClock().GetAccumulatedTime();

  plDynamicArray<EarlyHit> hits;
  hits.Swap(m_EarlyHits);

  for (const EarlyHit& early : hits)
  {
    if ((tNow - early.m_Time).GetSeconds() > s_fGoreEarlyHitLives)
      continue;

    plMsgGoreHit hit = early.m_Hit;
    hit.m_vPosition = frame.TransformPosition(hit.m_vPosition);
    hit.m_vDirection = frame.TransformDirection(hit.m_vDirection);
    hit.m_vBlade = frame.TransformDirection(hit.m_vBlade);

    if (QueueHit(hit, early.m_bHole).Failed())
      m_EarlyHits.PushBack(early);
  }
}

/// Measures how far every joint and its bones are from the path of a hit, in character space.
/// The joints of a lost limb still move along with the body: only the stump is measured, the rest is infinitely far away.
void plGoreComponent::MeasureJoints(const plVec3& vPathStart, const plVec3& vPathEnd, const plGorePose& pose, plDynamicArray<plVec3>& out_positions, plDynamicArray<float>& out_distances) const
{
  const plGoreAnatomy& anatomy = m_pCharacter->GetAnatomy();
  const plArrayPtr<const plGoreAnatomy::Joint> joints = anatomy.GetJoints();

  out_positions.SetCountUninitialized(joints.GetCount());
  out_distances.Clear();
  out_distances.SetCount(joints.GetCount(), plMath::MaxValue<float>());

  auto HasVertices = [&](plUInt32 uiJoint)
  {
    for (const plGoreMeshData& mesh : m_pCharacter->GetMeshes())
    {
      if (mesh.m_JointToBone[uiJoint] != plGoreMeshData::NoBone)
        return true;
    }
    return false;
  };

  // how much of the bones that hang on a joint is left
  auto GetRemainingLength = [&](plUInt16 uiJoint)
  {
    float fLength = 1.0f;
    for (const plGoreLostLimb& limb : m_State.GetLostLimbs())
    {
      if (limb.m_uiJoint == uiJoint)
        fLength = plMath::Min(fLength, limb.m_fPosition);
      else if (anatomy.IsBelow(uiJoint, limb.m_uiJoint))
        return -1.0f;
    }
    return fLength;
  };

  for (plUInt32 j = 0; j < joints.GetCount(); ++j)
  {
    out_positions[j] = pose.GetJoint(*m_pCharacter, static_cast<plUInt16>(j)).GetTranslationVector();

    if (HasVertices(j) && GetRemainingLength(static_cast<plUInt16>(j)) >= 0.0f)
      out_distances[j] = plMath::Min(out_distances[j], plGoreMath::SegmentDistance(out_positions[j], vPathStart, vPathEnd));

    // the bone between two joints is moved by the upper one
    const plUInt16 uiParent = joints[j].m_uiParent;
    if (uiParent == plGoreLimb::NoJoint || !HasVertices(uiParent))
      continue;

    const float fRemains = GetRemainingLength(uiParent);
    if (fRemains < 0.0f)
      continue;

    const plVec3 vEnd = plMath::Lerp(out_positions[uiParent], out_positions[j], fRemains);
    out_distances[uiParent] = plMath::Min(out_distances[uiParent], GetGoreSegmentDistance(vPathStart, vPathEnd, out_positions[uiParent], vEnd));
  }
}

/// Finds the joints a hit may belong to: the one of the hitbox, then those nearest to its path. All in character space.
void plGoreComponent::FindPlaces(const plMsgGoreHit& hit, const plGorePose& pose, plGoreNewHit& out_hit) const
{
  constexpr float fPathLength = 0.4f;
  constexpr plUInt32 uiMaxPlaces = 4;

  plVec3 vDirection = hit.m_vDirection;
  const bool bHasDirection = vDirection.NormalizeIfNotZero(plVec3::MakeZero()).Succeeded();

  plDynamicArray<plVec3> positions;
  plDynamicArray<float> distances;
  MeasureJoints(hit.m_vPosition, hit.m_vPosition + vDirection * fPathLength, pose, positions, distances);

  if (!hit.m_sHitObjectName.IsEmpty())
  {
    const plUInt16 uiJoint = m_pCharacter->GetAnatomy().FindJoint(plTempHashedString(hit.m_sHitObjectName));
    if (uiJoint != plGoreLimb::NoJoint)
      distances[uiJoint] = -1.0f;
  }

  for (plUInt32 i = 0; i < uiMaxPlaces; ++i)
  {
    plUInt32 uiNearest = 0;
    for (plUInt32 j = 1; j < distances.GetCount(); ++j)
      uiNearest = distances[j] < distances[uiNearest] ? j : uiNearest;

    if (distances[uiNearest] > s_fGoreFarFromBody)
      return;
    distances[uiNearest] = plMath::MaxValue<float>();

    const plMat4 mToJoint = pose.GetJoint(*m_pCharacter, static_cast<plUInt16>(uiNearest)).GetInverse();
    const plVec3 vToBone = positions[uiNearest] - hit.m_vPosition;

    plGoreNewHit::Place& place = out_hit.m_Places.ExpandAndGetRef();
    place.m_uiJoint = static_cast<plUInt16>(uiNearest);
    place.m_vPosition = mToJoint.TransformPosition(hit.m_vPosition);
    place.m_vDirection = plGoreMath::SafeNormalized(mToJoint.TransformDirection(bHasDirection ? vDirection : vToBone), plVec3::MakeZero());
    place.m_vBlade = plGoreMath::SafeNormalized(mToJoint.TransformDirection(hit.m_vBlade), plVec3::MakeZero());
  }
}

//////////////////////////////////////////////////////////////////////////
// Limbs and state

void plGoreComponent::LoseLimb(plStringView sJoint)
{
  if (!CanBeHurt() || !GetStateRules().m_bLimbs)
    return;

  plHashedString sName;
  sName.Assign(sJoint);
  if (!m_NewLostLimbs.Contains(sName))
    m_NewLostLimbs.PushBack(sName);
}

void plGoreComponent::LoseLimbAt(const plVec3& vPosition)
{
  plGorePose pose;
  if (!vPosition.IsValid() || !CanBeHurt() || !PrepareCharacter() || !CapturePose(pose))
    return;

  const plVec3 vInCharacter = GetCharacterFrame().GetInverse().TransformPosition(vPosition);

  plDynamicArray<plVec3> positions;
  plDynamicArray<float> distances;
  MeasureJoints(vInCharacter, vInCharacter, pose, positions, distances);

  const plArrayPtr<const plGoreAnatomy::Joint> joints = m_pCharacter->GetAnatomy().GetJoints();

  float fNearest = s_fGoreFarFromBody;
  plStringView sNearest;
  for (plUInt32 j = 0; j < joints.GetCount(); ++j)
  {
    // a stump can't come off once more
    const plStringView sJoint = joints[j].m_sName.GetView();
    if (distances[j] >= fNearest || HasLostLimb(sJoint))
      continue;

    fNearest = distances[j];
    sNearest = sJoint;
  }

  if (!sNearest.IsEmpty())
    LoseLimb(sNearest);
}

bool plGoreComponent::HasLostLimb(plStringView sJoint) const
{
  if (m_pCharacter == nullptr || !m_pCharacter->IsReady())
    return false;

  const plGoreAnatomy& anatomy = m_pCharacter->GetAnatomy();
  const plUInt16 uiJoint = anatomy.FindJoint(plTempHashedString(sJoint));
  if (uiJoint == plGoreLimb::NoJoint)
    return false;

  for (const plGoreLostLimb& limb : m_State.GetLostLimbs())
  {
    if (anatomy.IsBelow(uiJoint, limb.m_uiJoint))
      return true;
  }
  return false;
}

void plGoreComponent::SetDead(bool bDead)
{
  if (m_bDead == bDead)
    return;

  m_bDead = bDead;
  m_bMadePool = false;
  m_fLyingStill = 0.0f;
  if (IsActiveAndInitialized())
    m_TimeOfDeath = GetWorld()->GetClock().GetAccumulatedTime();
}

void plGoreComponent::Reset()
{
  m_State.Clear();
  m_NewHits.Clear();
  m_EarlyHits.Clear();
  m_NewLostLimbs.Clear();
  m_PiecesOfLostLimbs.Clear();
  m_PieceHits.Clear();
  m_bRebuild = false;
  SetDead(false);

  CancelJob();
  RemoveVisuals();
  TellLimbsRestored();
}

plDataBuffer plGoreComponent::GetState() const
{
  plDataBuffer data;
  if (!m_State.IsEmpty())
    m_State.Save(data);
  return data;
}

void plGoreComponent::SetState(plDataBuffer data)
{
  plGoreState state;
  if (!data.IsEmpty() && state.Load(data).Failed())
  {
    plLog::Warning("Gore: ignored wounds that this version can't read.");
    return;
  }

  if (m_bStarted)
    state.RemoveUnknownJoints(m_pCharacter->GetAnatomy().GetJoints().GetCount());
  else
    m_uiSkeleton = 0;

  if (state == m_State && (m_pJob == nullptr || !m_pJob->m_bHasNews))
    return;

  // limbs that another machine cut off just now fall off here as well
  if (m_bStarted && IsActiveAndSimulating())
  {
    for (plUInt32 i = m_PiecesOfLostLimbs.GetCount(); i-- > 0;)
    {
      if (!state.HasLost(m_PiecesOfLostLimbs[i]))
        m_PiecesOfLostLimbs.RemoveAtAndCopy(i);
    }

    for (const plGoreLostLimb& limb : state.GetLostLimbs())
    {
      if (!m_State.HasLost(limb.m_uiJoint) && !m_PiecesOfLostLimbs.Contains(limb.m_uiJoint))
        m_PiecesOfLostLimbs.PushBack(limb.m_uiJoint);
    }

    for (const plGoreHit& hit : m_State.GetHits())
    {
      bool bRemains = false;
      for (const plGoreHit& other : state.GetHits())
        bRemains |= other.m_uiId == hit.m_uiId;

      if (!bRemains && !m_PiecesOfLostLimbs.IsEmpty())
        m_PieceHits.PushBack(hit);
    }
  }

  // meshes and holes are recognized by the numbers of their wounds
  if (!state.HasSameNumbersAs(m_State))
  {
    for (plGoreCharacterJob::MeshCache& cache : m_Cache)
    {
      cache.m_uiKey = plGoreCharacterJob::MeshCache::UnknownKey;
      cache.m_Holes.Clear();
    }
  }

  CancelJob();
  m_State = state;
  m_bRebuild = true;
}

//////////////////////////////////////////////////////////////////////////
// Character

void plGoreComponent::CollectAnimatedMeshes(plDynamicArray<Part>& out_parts)
{
  auto AddPart = [&](const plComponent& component, plUInt32 uiLod, const plMeshResourceHandle& hMesh)
  {
    Part& part = out_parts.ExpandAndGetRef();
    part.m_hAnimatedMesh = component.GetHandle();
    part.m_uiLod = uiLod;
    part.m_hMesh = hMesh;
  };

  ForEachGoreObject(*GetOwner(), this, [&](plGameObject& ref_object)
    {
      plHybridArray<plAnimatedMeshComponent*, 4> meshes;
      ref_object.TryGetComponentsOfBaseType(meshes);
      for (const plAnimatedMeshComponent* pMesh : meshes)
      {
        if (pMesh->IsActive() && pMesh->GetMesh().IsValid())
          AddPart(*pMesh, 0, pMesh->GetMesh());
      }

      plHybridArray<plLodAnimatedMeshComponent*, 4> lodMeshes;
      ref_object.TryGetComponentsOfBaseType(lodMeshes);
      for (const plLodAnimatedMeshComponent* pMesh : lodMeshes)
      {
        for (plUInt32 uiLod = 0; uiLod < pMesh->GetLodCount() && pMesh->IsActive(); ++uiLod)
        {
          if (pMesh->GetLodMesh(uiLod).IsValid())
            AddPart(*pMesh, uiLod, pMesh->GetLodMesh(uiLod));
        }
      } });
}

bool plGoreComponent::FindParts(plSkeletonResourceHandle& out_hSkeleton)
{
  m_Parts.Clear();

  plHybridArray<Part, 8> found;
  CollectAnimatedMeshes(found);

  // the mesh with the most bones is the body
  plUInt32 uiMostBones = 0;
  const Part* pBody = nullptr;
  for (const Part& part : found)
  {
    plResourceLock<plMeshResource> pMesh(part.m_hMesh, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    if (pMesh.GetAcquireResult() == plResourceAcquireResult::Loading || pMesh.GetAcquireResult() == plResourceAcquireResult::LoadingFallback)
      return false;

    if (pMesh.GetAcquireResult() == plResourceAcquireResult::Final && pMesh->m_Bones.GetCount() > uiMostBones)
    {
      uiMostBones = pMesh->m_Bones.GetCount();
      pBody = &part;
    }
  }
  if (pBody == nullptr)
    return false;

  plComponent* pBodyComponent = nullptr;
  if (!GetWorld()->TryGetComponent(pBody->m_hAnimatedMesh, pBodyComponent))
    return false;

  plMsgQueryAnimationSkeleton query;
  pBodyComponent->GetOwner()->SendMessage(query);
  if (!query.m_hSkeleton.IsValid())
    return false;

  plResourceLock<plSkeletonResource> pSkeleton(query.m_hSkeleton, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
  if (pSkeleton.GetAcquireResult() != plResourceAcquireResult::Final)
    return false;

  for (const Part& part : found)
  {
    plResourceLock<plMeshResource> pMesh(part.m_hMesh, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    if (pMesh.GetAcquireResult() != plResourceAcquireResult::Final || !BelongsToGoreSkeleton(*pMesh.GetPointer(), pSkeleton->GetDescriptor().m_Skeleton))
      continue;

    // coarser levels follow the finest one
    if (part.m_uiLod == 0 || (!m_Parts.IsEmpty() && m_Parts.PeekBack().m_hAnimatedMesh == part.m_hAnimatedMesh))
      m_Parts.PushBack(part);
  }

  out_hSkeleton = query.m_hSkeleton;
  return !m_Parts.IsEmpty();
}

bool plGoreComponent::HavePartsChanged()
{
  for (const Part& part : m_Parts)
  {
    const plGoreMeshSource source = GetSource(part);
    if (!source.IsValid() || !source.GetComponent().IsActive() || source.GetMesh() != part.m_hMesh)
      return true;
  }

  // something new that moves with the same skeleton
  plHybridArray<Part, 8> found;
  CollectAnimatedMeshes(found);
  if (found.GetCount() == m_Parts.GetCount())
    return false;

  plResourceLock<plSkeletonResource> pSkeleton(m_pCharacter->GetSkeleton(), plResourceAcquireMode::AllowLoadingFallback_NeverFail);
  if (pSkeleton.GetAcquireResult() != plResourceAcquireResult::Final)
    return false;

  for (const Part& candidate : found)
  {
    bool bKnown = candidate.m_uiLod > 0;
    for (const Part& part : m_Parts)
      bKnown |= part.m_hAnimatedMesh == candidate.m_hAnimatedMesh;
    if (bKnown)
      continue;

    plResourceLock<plMeshResource> pMesh(candidate.m_hMesh, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    if (pMesh.GetAcquireResult() == plResourceAcquireResult::Final && BelongsToGoreSkeleton(*pMesh.GetPointer(), pSkeleton->GetDescriptor().m_Skeleton))
      return true;
  }
  return false;
}

void plGoreComponent::ForgetParts()
{
  PostponeJob();
  m_Parts.Clear();
  m_Cache.Clear();
  m_pCharacter = nullptr;
  m_bStarted = false;
}

/// Moves the preparation on. Returns true once the character can be wounded.
bool plGoreComponent::PrepareCharacter()
{
  if (m_bFailed)
    return false;

  if (m_pLook == nullptr)
  {
    m_pLook = plGoreLook::Get(m_hProfile, m_bFailed);
    if (m_bFailed)
      plLog::Warning("Gore: '{}' has no profile that can be used.", GetOwner()->GetName());
    if (m_pLook == nullptr)
      return false;
  }

  if (m_pCharacter == nullptr)
  {
    plSkeletonResourceHandle hSkeleton;
    if (!FindParts(hSkeleton))
      return false;

    plHybridArray<plGoreCharacterData::MeshFile, 8> meshes;
    for (const Part& part : m_Parts)
    {
      const plUInt32 uiFullDetail = part.m_uiLod == 0 ? meshes.GetCount() : meshes.PeekBack().m_uiFullDetail;

      plGoreCharacterData::MeshFile& mesh = meshes.ExpandAndGetRef();
      mesh.m_hMesh = part.m_hMesh;
      mesh.m_uiFullDetail = uiFullDetail;
    }

    m_pCharacter = plGoreCharacterData::Get(meshes, hSkeleton);
    if (m_pCharacter == nullptr)
    {
      m_bFailed = true;
      return false;
    }
  }

  switch (m_pCharacter->Update())
  {
    case plGoreCharacterData::State::Ready:
      if (!m_bStarted)
        StartWithCharacter();
      return true;

    case plGoreCharacterData::State::Failed:
      m_bFailed = true;
      return false;

    default:
      return false;
  }
}

void plGoreComponent::StartWithCharacter()
{
  m_bStarted = true;
  ForgetWoundsOfOtherSkeleton();
  UsePhysicsSkeleton();
}

/// Wounds are stored by joint. On a character that turned into something else they would be anywhere.
void plGoreComponent::ForgetWoundsOfOtherSkeleton()
{
  const plArrayPtr<const plGoreAnatomy::Joint> joints = m_pCharacter->GetAnatomy().GetJoints();

  plHybridArray<plUInt64, 128> names;
  for (const plGoreAnatomy::Joint& joint : joints)
    names.PushBack(joint.m_sName.GetHash());

  const plUInt64 uiSkeleton = plHashingUtils::xxHash64(names.GetData(), names.GetCount() * sizeof(plUInt64));
  if (m_uiSkeleton != 0 && m_uiSkeleton != uiSkeleton)
  {
    m_State.Clear();
    m_NewHits.Clear();
    m_NewLostLimbs.Clear();
    m_PiecesOfLostLimbs.Clear();
    m_PieceHits.Clear();
    SeverPhysics();
    GiveBackAttachments();
    ShowHair(true);
  }

  m_uiSkeleton = uiSkeleton;
  m_State.RemoveUnknownJoints(joints.GetCount());
}

/// Hitboxes and ragdoll of a character without physics shapes get the fitted ones.
void plGoreComponent::UsePhysicsSkeleton()
{
  const plSkeletonResourceHandle hSkeleton = m_pCharacter->GetPhysicsSkeleton();
  if (!hSkeleton.IsValid() || hSkeleton == m_pCharacter->GetSkeleton())
    return;

  plGorePose pose;
  const bool bHasPose = CapturePose(pose);

  ForEachGoreObject(*GetOwner(), this, [&](plGameObject& ref_part)
    {
      plJoltRagdollComponent* pRagdoll = nullptr;
      if (ref_part.TryGetComponentOfBaseType(pRagdoll) && !pRagdoll->IsActiveAndSimulating())
        pRagdoll->SetSkeleton(hSkeleton);

      plJoltHitboxComponent* pHitboxes = nullptr;
      if (ref_part.TryGetComponentOfBaseType(pHitboxes))
      {
        pHitboxes->SetSkeleton(hSkeleton);
        if (pHitboxes->IsActiveAndSimulating())
        {
          pHitboxes->RecreatePhysicsShapes();
          if (bHasPose)
            SetHitboxPose(*pHitboxes, pose);
        }
      } });
}

/// New hitboxes would stay at the character's feet until its next pose, which only comes once it can be seen.
void plGoreComponent::SetHitboxPose(plJoltHitboxComponent& ref_hitboxes, const plGorePose& pose) const
{
  const plMat4 mFromCharacter = ref_hitboxes.GetOwner()->GetGlobalTransform().GetAsMat4().GetInverse() * GetCharacterFrame().GetAsMat4();

  plDynamicArray<plMat4> joints;
  joints.SetCountUninitialized(m_pCharacter->GetAnatomy().GetJoints().GetCount());
  for (plUInt32 j = 0; j < joints.GetCount(); ++j)
    joints[j] = mFromCharacter * pose.GetJoint(*m_pCharacter, static_cast<plUInt16>(j));

  const plTransform root = plTransform::MakeIdentity();

  plMsgAnimationPoseUpdated msg;
  msg.m_pRootTransform = &root;
  msg.m_ModelTransforms = joints;
  ref_hitboxes.SendMessage(msg);
}

plGoreMeshSource plGoreComponent::GetSource(const Part& part) const
{
  return plGoreMeshSource(*GetWorld(), part.m_hAnimatedMesh, part.m_uiLod);
}

plTransform plGoreComponent::GetCharacterFrame() const
{
  plTransform frame = GetOwner()->GetGlobalTransform();
  frame.m_vScale.Set(1.0f);
  return frame;
}

bool plGoreComponent::CapturePose(plGorePose& out_pose) const
{
  const plMat4 mToCharacter = GetCharacterFrame().GetAsMat4().GetInverse();
  const plArrayPtr<const plGoreMeshData> meshes = m_pCharacter->GetMeshes();
  out_pose.m_Meshes.SetCount(m_Parts.GetCount());

  for (plUInt32 i = 0; i < m_Parts.GetCount(); ++i)
  {
    const plGoreMeshSource source = GetSource(m_Parts[i]);
    if (!source.IsValid())
      return false;

    const plArrayPtr<const plShaderTransform> bones = source.GetBones();
    if (bones.GetCount() < meshes[i].m_uiBoneCount)
      return false;

    const plMat4 mMesh = mToCharacter * source.GetGlobalTransform().GetAsMat4();

    plGorePose::Mesh& pose = out_pose.m_Meshes[i];
    pose.m_Bones.Reserve(bones.GetCount());
    for (const plShaderTransform& bone : bones)
      pose.m_Bones.PushBack(mMesh * bone.GetAsMat4());

    // no pieces are made of coarse meshes
    if (m_pCharacter->IsCoarse(i))
      continue;

    plResourceLock<plMeshResource> pMesh(m_Parts[i].m_hMesh, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    if (pMesh.GetAcquireResult() == plResourceAcquireResult::Final)
    {
      const plSharedPtr<plMeshDeformation> pDeformation = pMesh->GetDeformation();
      if (pDeformation == nullptr || !source.GetMorphWeights().GetWeightsFor(*pDeformation, pose.m_MorphWeights))
        pose.m_MorphWeights.Clear();
    }
  }

  return out_pose.IsValid(*m_pCharacter);
}

bool plGoreComponent::GetJointInWorld(plUInt16 uiJoint, plMat4& out_transform) const
{
  const plArrayPtr<const plGoreMeshData> meshes = m_pCharacter->GetMeshes();
  const plArrayPtr<const plGoreAnatomy::Joint> joints = m_pCharacter->GetAnatomy().GetJoints();
  if (uiJoint >= joints.GetCount())
    return false;

  for (plUInt16 uiMoving = uiJoint; uiMoving != plGoreLimb::NoJoint; uiMoving = joints[uiMoving].m_uiParent)
  {
    for (plUInt32 i = 0; i < meshes.GetCount(); ++i)
    {
      const plUInt32 uiMesh = (m_pCharacter->GetMainMesh() + i) % meshes.GetCount();
      const plUInt16 uiBone = meshes[uiMesh].m_JointToBone[uiMoving];
      if (uiBone == plGoreMeshData::NoBone)
        continue;

      const plGoreMeshSource source = GetSource(m_Parts[uiMesh]);
      if (!source.IsValid() || uiBone >= source.GetBones().GetCount())
        return false;

      out_transform = source.GetGlobalTransform().GetAsMat4() * source.GetBones()[uiBone].GetAsMat4() * meshes[uiMesh].m_JointToMesh[uiJoint];
      return true;
    }
  }
  return false;
}

plJoltRagdollComponent* plGoreComponent::FindRagdoll()
{
  plJoltRagdollComponent* pFound = nullptr;
  ForEachGoreObject(*GetOwner(), this, [&](plGameObject& ref_part)
    {
      if (pFound == nullptr)
        ref_part.TryGetComponentOfBaseType(pFound); });
  return pFound;
}

bool plGoreComponent::IsLimp()
{
  const plJoltRagdollComponent* pRagdoll = FindRagdoll();
  return pRagdoll != nullptr && pRagdoll->IsActiveAndSimulating() && pRagdoll->GetAnimMode() == plJoltRagdollAnimMode::Limp;
}

//////////////////////////////////////////////////////////////////////////
// Work

bool plGoreComponent::HasWork() const
{
  return m_bRebuild || !m_NewHits.IsEmpty() || !m_NewLostLimbs.IsEmpty();
}

/// Whether a look at the meshes can wait for m_NextCheck: they are still loading or hidden, and no hit needs them.
bool plGoreComponent::IsWaitingForMeshes() const
{
  return m_pCharacter == nullptr && m_EarlyHits.IsEmpty() && m_NewHits.IsEmpty();
}

/// Without a usable profile or mesh nothing comes of the hits, but the character may change its clothes.
void plGoreComponent::LookForOtherClothes()
{
  m_EarlyHits.Clear();
  m_NewHits.Clear();
  m_NewLostLimbs.Clear();
  m_bRebuild = false;

  const plTime tNow = GetWorld()->GetClock().GetAccumulatedTime();
  if (tNow < m_NextCheck)
    return;

  m_NextCheck = tNow + plTime::MakeFromSeconds(s_fGoreCheckInterval);

  if (m_pCharacter != nullptr && HavePartsChanged())
  {
    ForgetParts();
    m_bFailed = false;
    m_bRebuild = !m_State.IsEmpty();
    m_NextCheck = tNow;
  }
}

void plGoreComponent::Update()
{
  const plTime tNow = GetWorld()->GetClock().GetAccumulatedTime();
  const bool bIdle = m_State.IsEmpty() && !HasWork() && m_EarlyHits.IsEmpty() && m_pJob == nullptr;

  if (tNow < m_NextCheck && (bIdle || IsWaitingForMeshes()))
    return;
  if (bIdle && !GetStateRules().m_bWounds)
    return;

  if (!PrepareCharacter())
  {
    if (m_bFailed)
      LookForOtherClothes();
    else
      m_NextCheck = tNow + plTime::MakeFromSeconds(s_fGoreLoadInterval);
    return;
  }

  if (tNow >= m_NextCheck)
  {
    m_NextCheck = tNow + plTime::MakeFromSeconds(s_fGoreCheckInterval);

    // new clothes need the same cuts
    if (HavePartsChanged() || m_pCharacter->IsOutdated())
    {
      RemoveVisuals();
      ForgetParts();
      m_bRebuild = !m_State.IsEmpty();
      m_NextCheck = tNow;
      return;
    }

    // An edited profile counts from the next hit on. While it loads, or if it is broken now, the old one stays.
    bool bBroken = false;
    if (const plGoreLookPtr pLook = plGoreLook::Get(m_hProfile, bBroken))
      m_pLook = pLook;

    if (!m_State.IsEmpty() && GetGoreVisibleRules(plGoreRules::GetCurrent()) != m_uiVisibleRules)
      m_bRebuild = true;

    if (!m_bDead && IsLimp())
      SetDead(true);
  }

  const float fTimeStep = GetWorld()->GetClock().GetTimeDiff().AsFloatInSeconds();

  if (!m_EarlyHits.IsEmpty())
    QueueEarlyHits();

  Outcome outcome;
  if (m_pJob != nullptr)
    FinishJob(outcome);
  if (m_pJob == nullptr && HasWork())
    StartJob();

  Bleed(fTimeStep);
  MakePool(fTimeStep);

  TellOutcome(outcome);
}

void plGoreComponent::StartJob()
{
  const plGoreRules rules = plGoreRules::GetCurrent();

  plSharedPtr<plGoreCharacterJob> pJob = PL_DEFAULT_NEW(plGoreCharacterJob);
  pJob->m_pCharacter = m_pCharacter;
  pJob->m_State = m_State;
  pJob->m_Cache = m_Cache;
  pJob->m_sFleshMaterial = m_pLook->m_hFlesh.GetResourceID();
  pJob->m_bLimbsComeOff = GetStateRules().m_bLimbs && m_pLook->m_bLosesLimbs;
  pJob->m_bShowWounds = rules.m_bWounds;
  pJob->m_bShowHoles = rules.m_bHoles;
  pJob->m_bShowLostLimbs = rules.m_bLimbs;
  pJob->m_bBuildMeshes = !plGameApplicationBase::IsHeadless();

  // without a pose there are no loose limbs, everything else doesn't need one
  if (!CapturePose(pJob->m_Pose))
    pJob->m_Pose.m_Meshes.Clear();

  pJob->m_bHasNews = !m_NewHits.IsEmpty() || !m_NewLostLimbs.IsEmpty();
  pJob->m_NewHits = m_NewHits;
  pJob->m_PieceHits = m_PieceHits;
  pJob->m_PiecesOfLostLimbs = m_PiecesOfLostLimbs;

  for (const plHashedString& sJoint : m_NewLostLimbs)
  {
    const plUInt16 uiJoint = m_pCharacter->GetAnatomy().FindJoint(sJoint);
    if (uiJoint != plGoreLimb::NoJoint)
      pJob->m_NewLostLimbs.PushBack(uiJoint);
    else
      plLog::Warning("Gore: '{}' has no joint '{}' to lose.", GetOwner()->GetName(), sJoint);
  }

  m_JobHits = m_NewHits;
  m_JobLostLimbs = m_NewLostLimbs;
  m_NewHits.Clear();
  m_NewLostLimbs.Clear();
  m_bRebuild = false;
  m_uiVisibleRules = GetGoreVisibleRules(rules);

  m_pJob = pJob;
  m_JobHandle = plGoreCharacterJob::Start(pJob);
}

void plGoreComponent::CancelJob()
{
  m_pJob = nullptr;
  m_JobHandle.Reset();
  m_JobHits.Clear();
  m_JobLostLimbs.Clear();
}

void plGoreComponent::PostponeJob()
{
  m_JobHits.PushBackRange(m_NewHits);
  m_NewHits = m_JobHits;

  m_JobLostLimbs.PushBackRange(m_NewLostLimbs);
  m_NewLostLimbs = m_JobLostLimbs;

  CancelJob();
}

/// The cut meshes are made for the full mesh. While a coarser one is drawn, they have to wait.
bool plGoreComponent::CanSwap() const
{
  for (plUInt32 i = 0; i < m_Parts.GetCount(); ++i)
  {
    plResourceLock<plMeshResource> pMesh(m_Parts[i].m_hMesh, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    if (pMesh.GetAcquireResult() != plResourceAcquireResult::Final)
      return false;

    plResourceLock<plMeshBufferResource> pBuffer(pMesh->GetMeshBuffer(), plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    if (pBuffer.GetAcquireResult() != plResourceAcquireResult::Final || pBuffer->GetVertexCount() != m_pCharacter->GetMeshes()[i].m_Vertices.GetVertexCount())
      return false;
  }
  return true;
}

void plGoreComponent::FinishJob(Outcome& out_outcome)
{
  if (!m_JobHandle.IsFinished())
    return;

  if (m_pJob->m_bBuildMeshes && (!CanSwap() || !GetWorld()->GetOrCreateModule<plGoreWorldModule>()->TryTakeSwap()))
    return;

  plSharedPtr<plGoreCharacterJob> pJob = m_pJob;
  CancelJob();
  m_PiecesOfLostLimbs.Clear();
  m_PieceHits.Clear();

  m_State = pJob->m_State;
  m_Cache = pJob->m_Cache;

  if (pJob->m_bBuildMeshes)
    SwapMeshes(*pJob);

  // before the ragdoll forgets how fast the limb was
  LoseLimbs(*pJob, out_outcome);
  SeverPhysics();
}

/// Has to be the last thing in an update, see Outcome.
void plGoreComponent::TellOutcome(Outcome& ref_outcome)
{
  for (plMsgGoreLimbLost& msg : ref_outcome.m_LostLimbs)
  {
    if (IsActive() && !m_State.GetLostLimbs().IsEmpty())
      m_LimbLostSender.SendEventMessage(msg, this, GetOwner());
  }

  // someone may have made the character whole again just now
  if (ref_outcome.m_bFatal && !m_bDead && IsActive() && !m_State.IsEmpty())
    Kill();

  // a state from another machine can bring the limbs back
  if (m_State.GetLostLimbs().IsEmpty() && m_pJob == nullptr && !HasWork())
    TellLimbsRestored();
}

void plGoreComponent::TellLimbsRestored()
{
  if (!m_bToldLimbLost || !IsActive())
    return;

  m_bToldLimbLost = false;

  plMsgGoreLimbsRestored msg;
  m_LimbsRestoredSender.SendEventMessage(msg, this, GetOwner());
}

void plGoreComponent::SwapMeshes(plGoreCharacterJob& ref_job)
{
  for (plUInt32 i = 0; i < m_Parts.GetCount(); ++i)
  {
    plGoreCharacterJob::MeshResult& result = ref_job.m_Meshes[i];
    if (!result.m_bChanged)
      continue;

    if (!result.m_bBodyIsWhole)
      SetBody(m_Parts[i], m_pCharacter->GetMeshes()[i], result.m_Body);
    else if (m_Parts[i].m_bOverridden)
      SetDrawnMesh(m_Parts[i], {});

    SetSurface(m_Parts[i].m_hSkin, m_Parts[i], false, result.m_bHasSkin, result.m_Skin);
    SetSurface(m_Parts[i].m_hFlesh, m_Parts[i], true, result.m_bHasFlesh, result.m_Flesh);
  }
}

void plGoreComponent::SetDrawnMesh(Part& ref_part, const plMeshResourceHandle& hMesh)
{
  ref_part.m_bOverridden = hMesh.IsValid();

  plAnimatedMeshComponent* pMesh = nullptr;
  plLodAnimatedMeshComponent* pLods = nullptr;
  if (GetWorld()->TryGetComponent(ref_part.m_hAnimatedMesh, pMesh))
    pMesh->SetRenderMeshOverride(hMesh);
  else if (GetWorld()->TryGetComponent(ref_part.m_hAnimatedMesh, pLods))
    pLods->SetRenderMeshOverride(ref_part.m_uiLod, hMesh);
}

void plGoreComponent::SetBody(Part& ref_part, const plGoreMeshData& data, plGoreMeshBuilder::BodyTriangles& ref_triangles)
{
  // a mesh that is gone completely, for example a glove, keeps one triangle without area
  if (ref_triangles.m_Indices.IsEmpty())
  {
    ref_triangles.m_Indices.SetCount(3, 0);
    ref_triangles.m_SubMeshes[0].m_uiPrimitiveCount = 1;
  }

  const plString sName = plResourceManager::GenerateUniqueResourceID("GoreBody");

  plMeshResourceDescriptor desc;
  {
    plResourceLock<plMeshResource> pMesh(ref_part.m_hMesh, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    if (pMesh.GetAcquireResult() != plResourceAcquireResult::Final)
      return;

    const plMeshBufferResourceHandle hBuffer = plMeshBufferResource::CreateWithSharedVertices(sName, pMesh->GetMeshBuffer(), ref_triangles.m_Indices, data.m_Bounds);
    if (!hBuffer.IsValid())
      return;
    desc.UseExistingMeshBuffer(hBuffer);
  }

  for (plUInt32 i = 0; i < data.m_Materials.GetCount(); ++i)
    desc.SetMaterial(i, data.m_Materials[i]);
  for (const auto& subMesh : ref_triangles.m_SubMeshes)
    desc.AddSubMesh(subMesh.m_uiPrimitiveCount, subMesh.m_uiFirstPrimitive, subMesh.m_uiMaterialIndex);
  for (plUInt32 i = 0; i < ref_triangles.m_SubMeshes.GetCount(); ++i)
    desc.GetSubMeshes()[i].m_Bounds = ref_triangles.m_SubMeshes[i].m_Bounds;

  desc.m_Bones = data.m_Bones;
  desc.m_hDefaultSkeleton = data.m_hDefaultSkeleton;
  desc.m_fMaxBoneVertexOffset = data.m_fMaxBoneVertexOffset;
  desc.SetBounds(data.m_Bounds);

  SetDrawnMesh(ref_part, plResourceManager::CreateResource<plMeshResource>(sName, std::move(desc), "Gore"));
}

void plGoreComponent::SetSurface(plComponentHandle& inout_hSurface, const Part& part, bool bFlesh, bool bVisible, plMeshResourceDescriptor& ref_mesh)
{
  plGoreSurfaceComponent* pSurface = nullptr;
  const bool bExists = GetWorld()->TryGetComponent(inout_hSurface, pSurface);

  if (!bVisible)
  {
    if (bExists)
      pSurface->DeleteComponent();
    inout_hSurface.Invalidate();
    return;
  }

  if (!bExists)
  {
    plComponent* pSource = nullptr;
    if (!GetWorld()->TryGetComponent(part.m_hAnimatedMesh, pSource))
      return;
    inout_hSurface = plGoreSurfaceComponent::CreateComponent(pSource->GetOwner(), pSurface);
  }

  pSurface->Follow(part.m_hAnimatedMesh, part.m_uiLod, bFlesh);
  pSurface->SetMesh(plResourceManager::CreateResource<plMeshResource>(plResourceManager::GenerateUniqueResourceID("GoreSurface"), std::move(ref_mesh), "Gore"));
}

void plGoreComponent::RemoveVisuals()
{
  for (Part& part : m_Parts)
  {
    if (part.m_bOverridden)
      SetDrawnMesh(part, {});

    for (plComponentHandle* pHandle : {&part.m_hSkin, &part.m_hFlesh})
    {
      plGoreSurfaceComponent* pSurface = nullptr;
      if (GetWorld()->TryGetComponent(*pHandle, pSurface))
        pSurface->DeleteComponent();
      pHandle->Invalidate();
    }
  }

  PostponeJob();
  m_Cache.Clear();
  m_Stumps.Clear();

  if (m_State.IsEmpty())
  {
    SeverPhysics();
    GiveBackAttachments();
    ShowHair(true);
  }
}

void plGoreComponent::SeverPhysics()
{
  plHybridArray<plHashedString, 8> joints;
  if (m_pCharacter != nullptr && m_pCharacter->IsReady() && GetStateRules().m_bLimbs)
  {
    for (const plGoreLostLimb& limb : m_State.GetLostLimbs())
    {
      if (limb.m_uiJoint < m_pCharacter->GetAnatomy().GetJoints().GetCount())
        joints.PushBack(m_pCharacter->GetAnatomy().GetJoints()[limb.m_uiJoint].m_sName);
    }
  }

  ForEachGoreObject(*GetOwner(), this, [&](plGameObject& ref_part)
    {
      plJoltRagdollComponent* pRagdoll = nullptr;
      if (ref_part.TryGetComponentOfBaseType(pRagdoll))
        pRagdoll->SetSeveredJoints(joints);

      plJoltHitboxComponent* pHitboxes = nullptr;
      if (ref_part.TryGetComponentOfBaseType(pHitboxes))
        pHitboxes->SetSeveredJoints(joints); });
}

//////////////////////////////////////////////////////////////////////////
// Lost limbs

void plGoreComponent::LoseLimbs(plGoreCharacterJob& ref_job, Outcome& out_outcome)
{
  // the machine that made the wounds decides about life and death
  out_outcome.m_bFatal = ref_job.m_bHasNews && ref_job.m_bHeadDestroyed && m_pLook->m_bDiesWithoutHead;
  const plUInt32 uiOldStumps = m_Stumps.GetCount();

  // a player who doesn't want to see it gets the consequences only
  const bool bShow = ref_job.m_bShowLostLimbs;

  bool bHeadGone = ref_job.m_bHeadDestroyed && ref_job.m_bShowWounds;
  for (const plGoreCharacterJob::Stump& stump : ref_job.m_Stumps)
    bHeadGone |= bShow && stump.m_uiKind == plGoreLimbKind::Head;
  ShowHair(!bHeadGone);

  if (!bShow || ref_job.m_Stumps.IsEmpty())
    GiveBackAttachments();

  for (const plGoreCharacterJob::Stump& stump : ref_job.m_Stumps)
  {
    plGameObjectHandle hLooseLimb;
    for (plGoreCharacterJob::Piece& piece : ref_job.m_Pieces)
    {
      if (stump.m_bNew && piece.m_uiJoint == stump.m_uiJoint)
        hLooseLimb = DropPiece(piece, stump);
    }

    if (bShow)
      MoveAttachments(stump, hLooseLimb);

    if (!stump.m_bNew)
      continue;

    if (bShow)
    {
      BleedingStump& bleeding = m_Stumps.ExpandAndGetRef();
      bleeding.m_uiJoint = stump.m_uiJoint;
      bleeding.m_vPosition = stump.m_vPosition;
      bleeding.m_vNormal = stump.m_vNormal;
    }

    if (!ref_job.m_PiecesOfLostLimbs.Contains(stump.m_uiJoint))
    {
      out_outcome.m_bFatal |= stump.m_uiKind == plGoreLimbKind::Head && m_pLook->m_bDiesWithoutHead;
      out_outcome.m_bFatal |= stump.m_uiKind == plGoreLimbKind::Leg && m_pLook->m_bDiesWithoutLeg;
    }

    plMat4 mJoint = plMat4::MakeIdentity();
    GetJointInWorld(stump.m_uiJoint, mJoint);

    plMsgGoreLimbLost& msg = out_outcome.m_LostLimbs.ExpandAndGetRef();
    msg.m_sJoint = m_pCharacter->GetAnatomy().GetJoints()[stump.m_uiJoint].m_sName.GetView();
    msg.m_Limb = static_cast<plGoreLimbType::Enum>(stump.m_uiKind);
    msg.m_vPosition = mJoint.TransformPosition(stump.m_vPosition);
    msg.m_hLooseLimb = hLooseLimb;
    msg.m_bWasStump = stump.m_bWasStump;
    m_bToldLimbLost = true;
  }

  // an old stump on a limb that is gone now bleeds no more
  for (plUInt32 i = uiOldStumps; i-- > 0;)
  {
    bool bRemains = false;
    for (const plGoreCharacterJob::Stump& stump : ref_job.m_Stumps)
      bRemains |= bShow && stump.m_uiJoint == m_Stumps[i].m_uiJoint;

    if (!bRemains)
      m_Stumps.RemoveAtAndCopy(i);
  }
}

plGameObjectHandle plGoreComponent::DropPiece(plGoreCharacterJob::Piece& ref_piece, const plGoreCharacterJob::Stump& stump)
{
  plMat4 mJoint;
  if (!GetJointInWorld(ref_piece.m_uiJoint, mJoint))
    return {};

  const plTransform frame = plGorePose::MakeFrame(mJoint);
  const plMat4 mToFrame = frame.GetAsMat4().GetInverse() * mJoint;

  plGoreWorldModule::LooseLimb limb;
  limb.m_pLook = m_pLook;
  limb.m_Points = ref_piece.m_Outermost;
  limb.m_Transform = frame;
  limb.m_hCharacter = GetHandle();
  limb.m_vWound = mToFrame.TransformPosition(stump.m_vPosition);
  limb.m_vWoundNormal = -plGoreMath::SafeNormalized(mToFrame.TransformDirection(stump.m_vNormal), plVec3::MakeAxisX());

  for (plGoreCharacterJob::Piece::Mesh& mesh : ref_piece.m_Meshes)
  {
    plGoreWorldModule::LooseLimb::Mesh& target = limb.m_Meshes.ExpandAndGetRef();
    target.m_bFlesh = mesh.m_bFlesh;
    target.m_hMesh = plResourceManager::CreateResource<plMeshResource>(plResourceManager::GenerateUniqueResourceID("GoreLimb"), std::move(mesh.m_Mesh), "Gore");

    const plGoreMeshSource source = GetSource(m_Parts[mesh.m_uiCharacterMesh]);
    if (mesh.m_bFlesh || !source.IsValid())
      continue;

    target.m_Color = source.GetColor();
    for (plUInt32 i = 0; i < source.GetMaterialOverrideCount(); ++i)
      target.m_Materials.PushBack(source.GetMaterialOverride(i));
  }

  // it goes on the way it moved, a little away from the body, and turns
  plRandom& random = GetWorld()->GetRandomNumberGenerator();
  const plHashedString& sJoint = m_pCharacter->GetAnatomy().GetJoints()[ref_piece.m_uiJoint].m_sName;

  const plJoltRagdollComponent* pRagdoll = FindRagdoll();
  if (pRagdoll == nullptr || pRagdoll->GetJointVelocity(sJoint, limb.m_vLinearVelocity, limb.m_vAngularVelocity).Failed())
  {
    limb.m_vLinearVelocity = GetOwner()->GetLinearVelocity();
    limb.m_vAngularVelocity.SetZero();
  }
  else
  {
    // A hit on a body pushes one part of it first. The joints would have spread that over the whole body.
    const plVec3 vBody = pRagdoll->GetBodyVelocity();
    limb.m_vLinearVelocity = vBody + LimitGoreSpeed(limb.m_vLinearVelocity - vBody, s_fGoreLimbSpeed);
    limb.m_vAngularVelocity = LimitGoreSpeed(limb.m_vAngularVelocity, s_fGoreLimbSpin);
  }
  limb.m_vLinearVelocity += frame.TransformDirection(-limb.m_vWoundNormal) * random.FloatMinMax(0.6f, 1.4f);

  // around a horizontal axis, so that a leg topples over and doesn't land on its foot
  const plAngle axis = plAngle::MakeFromDegree(random.FloatMinMax(0.0f, 360.0f));
  limb.m_vAngularVelocity += plVec3(plMath::Cos(axis), plMath::Sin(axis), 0.0f) * random.FloatMinMax(1.5f, 4.0f);

  return GetWorld()->GetOrCreateModule<plGoreWorldModule>()->AddLooseLimb(limb);
}

/// What hangs beyond the cut falls with the limb: a weapon in the hand, a helmet, a watch. It is hidden when there is no loose
/// limb, because the limb was lost before this character appeared here.
void plGoreComponent::MoveAttachments(const plGoreCharacterJob::Stump& stump, const plGameObjectHandle& hLooseLimb)
{
  const plGoreAnatomy& anatomy = m_pCharacter->GetAnatomy();

  // before the first pose the joint alone has to decide
  plMat4 mJoint = plMat4::MakeIdentity();
  const bool bHasPose = GetJointInWorld(stump.m_uiJoint, mJoint);
  const plVec3 vStump = mJoint.TransformPosition(stump.m_vPosition);
  const plVec3 vBeyond = mJoint.TransformDirection(stump.m_vNormal);

  plHybridArray<plGameObject*, 4> objects;
  ForEachGoreObject(*GetOwner(), this, [&](plGameObject& ref_part)
    {
      const plJointAttachmentComponent* pAttachment = nullptr;
      if (!ref_part.GetActiveFlag() || !ref_part.TryGetComponentOfBaseType(pAttachment))
        return;

      const plUInt16 uiJoint = anatomy.FindJoint(plTempHashedString(pAttachment->GetJointName()));
      if (uiJoint == plGoreLimb::NoJoint || !anatomy.IsBelow(uiJoint, stump.m_uiJoint))
        return;

      if (bHasPose ? (ref_part.GetGlobalPosition() - vStump).Dot(vBeyond) > 0.0f : uiJoint != stump.m_uiJoint)
        objects.PushBack(&ref_part); });

  for (plGameObject* pObject : objects)
  {
    Attachment& attachment = m_Attachments.ExpandAndGetRef();
    attachment.m_hObject = pObject->GetHandle();
    attachment.m_hOldParent = pObject->GetParent() != nullptr ? pObject->GetParent()->GetHandle() : plGameObjectHandle();
    attachment.m_OldLocalTransform = pObject->GetLocalTransform();
    attachment.m_hLooseLimb = hLooseLimb;

    if (hLooseLimb.IsInvalidated())
    {
      pObject->SetActiveFlag(false);
      attachment.m_bTakenBack = true;
    }
    else
    {
      pObject->SetParent(hLooseLimb, plTransformPreservation::PreserveGlobal);
    }
  }
}

/// Strands grow on the skin of the animated mesh, so they can't go with a loose head. Hair on an object that is attached to a
/// joint does, like everything else that is attached.
void plGoreComponent::ShowHair(bool bShow)
{
  if (bShow)
  {
    for (const plComponentHandle& hHair : m_HiddenHair)
    {
      plHairComponent* pHair = nullptr;
      if (GetWorld()->TryGetComponent(hHair, pHair))
        pHair->SetActiveFlag(true);
    }
    m_HiddenHair.Clear();
    return;
  }

  ForEachGoreObject(*GetOwner(), this, [&](plGameObject& ref_part)
    {
      const plJointAttachmentComponent* pAttachment = nullptr;
      if (ref_part.TryGetComponentOfBaseType(pAttachment))
        return;

      plHybridArray<plHairComponent*, 4> hair;
      ref_part.TryGetComponentsOfBaseType(hair);
      for (plHairComponent* pHair : hair)
      {
        if (!pHair->GetActiveFlag())
          continue;

        pHair->SetActiveFlag(false);
        m_HiddenHair.PushBack(pHair->GetHandle());
      } });
}

void plGoreComponent::TakeBackAttachments(const plGameObjectHandle& hLooseLimb)
{
  for (Attachment& attachment : m_Attachments)
  {
    if (attachment.m_hLooseLimb == hLooseLimb)
      TakeBack(attachment);
  }
}

void plGoreComponent::TakeBackAttachment(const plGameObject& object)
{
  for (Attachment& attachment : m_Attachments)
  {
    for (const plGameObject* pObject = &object; pObject != nullptr; pObject = pObject->GetParent())
    {
      if (pObject->GetHandle() == attachment.m_hObject)
      {
        TakeBack(attachment);
        return;
      }
    }
  }
}

void plGoreComponent::TakeBack(Attachment& ref_attachment)
{
  plGameObject* pObject = nullptr;
  if (ref_attachment.m_bTakenBack || !GetWorld()->TryGetObject(ref_attachment.m_hObject, pObject))
    return;

  // someone else may have picked it up
  if (pObject->GetParent() == nullptr || pObject->GetParent()->GetHandle() != ref_attachment.m_hLooseLimb)
    return;

  pObject->SetActiveFlag(false);
  pObject->SetParent(ref_attachment.m_hOldParent, plTransformPreservation::PreserveLocal);
  pObject->SetLocalPosition(ref_attachment.m_OldLocalTransform.m_vPosition);
  pObject->SetLocalRotation(ref_attachment.m_OldLocalTransform.m_qRotation);
  pObject->SetLocalScaling(ref_attachment.m_OldLocalTransform.m_vScale);
  ref_attachment.m_bTakenBack = true;
}

void plGoreComponent::GiveBackAttachments()
{
  for (Attachment& attachment : m_Attachments)
  {
    if (!attachment.m_bTakenBack)
      TakeBackAttachments(attachment.m_hLooseLimb);

    plGameObject* pObject = nullptr;
    if (attachment.m_bTakenBack && GetWorld()->TryGetObject(attachment.m_hObject, pObject))
      pObject->SetActiveFlag(true);
  }
  m_Attachments.Clear();
}

void plGoreComponent::Kill()
{
  plMsgDamage damage;
  damage.m_fDamage = s_fGoreFatalDamage;
  damage.m_vGlobalPosition = GetOwner()->GetGlobalPosition();
  damage.m_vImpactDirection.SetZero();

  m_bKilling = true;
  GetOwner()->SendEventMessage(damage, this);
  m_bKilling = false;
}

//////////////////////////////////////////////////////////////////////////
// Blood

void plGoreComponent::Bleed(float fTimeStep)
{
  for (plUInt32 i = m_Stumps.GetCount(); i-- > 0;)
  {
    BleedingStump& stump = m_Stumps[i];
    stump.m_fAge += fTimeStep;
    if (stump.m_fAge > s_fGoreStumpBleeds)
    {
      m_Stumps.RemoveAtAndCopy(i);
      continue;
    }

    plMat4 mJoint;
    if (!GetJointInWorld(stump.m_uiJoint, mJoint))
      continue;

    // in beats while the heart does
    const float fBeat = m_bDead ? 0.3f : 0.55f + 0.45f * plMath::Sin(plAngle::MakeFromDegree(stump.m_fAge * 360.0f * 1.7f));
    const float fRest = 1.0f - stump.m_fAge / s_fGoreStumpBleeds;

    plGoreWorldModule::Spray spray;
    spray.m_vPosition = mJoint.TransformPosition(stump.m_vPosition);
    spray.m_vDirection = mJoint.TransformDirection(stump.m_vNormal);
    spray.m_vVelocity = GetOwner()->GetLinearVelocity();
    spray.m_fDrops = 55.0f * fBeat * fRest * fTimeStep;
    spray.m_fSpeed = 0.5f + 2.0f * fBeat * fRest;
    spray.m_Spread = plAngle::MakeFromDegree(18.0f);
    GetWorld()->GetOrCreateModule<plGoreWorldModule>()->AddSpray(m_pLook, spray);
  }
}

/// Once a dead body lies still, blood spreads below its wounds.
void plGoreComponent::MakePool(float fTimeStep)
{
  if (!m_bDead || m_bMadePool || m_State.IsEmpty())
    return;

  plUInt16 uiJoint = 0;
  plVec3 vPosition = plVec3::MakeZero();
  if (!m_State.GetLostLimbs().IsEmpty())
  {
    uiJoint = m_State.GetLostLimbs()[0].m_uiJoint;
  }
  else
  {
    uiJoint = m_State.GetHits()[0].m_uiJoint;
    vPosition = m_State.GetHits()[0].m_vPosition;
  }

  plVec3 vLinear = plVec3::MakeZero(), vAngular = plVec3::MakeZero();
  const plJoltRagdollComponent* pRagdoll = FindRagdoll();
  if (pRagdoll != nullptr && uiJoint < m_pCharacter->GetAnatomy().GetJoints().GetCount())
    pRagdoll->GetJointVelocity(m_pCharacter->GetAnatomy().GetJoints()[uiJoint].m_sName, vLinear, vAngular).IgnoreResult();

  m_fLyingStill = vLinear.GetLengthSquared() < plMath::Square(0.2f) ? m_fLyingStill + fTimeStep : 0.0f;
  if (m_fLyingStill < 1.5f)
    return;

  m_bMadePool = true;

  plMat4 mJoint;
  if (!GetJointInWorld(uiJoint, mJoint))
    return;

  const float fRadius = plMath::Min(0.25f + 0.04f * m_State.GetHits().GetCount() + 0.2f * m_State.GetLostLimbs().GetCount(), 0.8f);
  GetWorld()->GetOrCreateModule<plGoreWorldModule>()->AddPool(m_pLook, mJoint.TransformPosition(vPosition), fRadius);
}

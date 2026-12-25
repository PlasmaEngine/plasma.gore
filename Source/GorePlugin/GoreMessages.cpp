#include <GorePlugin/GorePCH.h>

#include <GorePlugin/GoreMessages.h>

// clang-format off
PL_BEGIN_STATIC_REFLECTED_ENUM(plGoreWoundKind, 1)
  PL_ENUM_CONSTANTS(plGoreWoundKind::Bullet, plGoreWoundKind::Blade, plGoreWoundKind::Blast)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_STATIC_REFLECTED_ENUM(plGoreLimbType, 1)
  PL_ENUM_CONSTANTS(plGoreLimbType::Arm, plGoreLimbType::Leg, plGoreLimbType::Head, plGoreLimbType::Other)
PL_END_STATIC_REFLECTED_ENUM;

PL_IMPLEMENT_MESSAGE_TYPE(plMsgGoreHit);
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plMsgGoreHit, 1, plRTTIDefaultAllocator<plMsgGoreHit>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("Position", m_vPosition),
    PL_MEMBER_PROPERTY("Direction", m_vDirection),
    PL_MEMBER_PROPERTY("Blade", m_vBlade),
    PL_MEMBER_PROPERTY("HitObjectName", m_sHitObjectName),
    PL_ENUM_MEMBER_PROPERTY("Kind", plGoreWoundKind, m_Kind),
    PL_MEMBER_PROPERTY("Width", m_fWidth)->AddAttributes(new plDefaultValueAttribute(0.05f)),
    PL_MEMBER_PROPERTY("Length", m_fLength),
    PL_MEMBER_PROPERTY("Depth", m_fDepth)->AddAttributes(new plDefaultValueAttribute(0.05f)),
    PL_MEMBER_PROPERTY("BreaksBone", m_bBreaksBone),
    PL_MEMBER_PROPERTY("Range", m_fRange)->AddAttributes(new plDefaultValueAttribute(-1.0f)),
  }
  PL_END_PROPERTIES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;

PL_IMPLEMENT_MESSAGE_TYPE(plMsgGoreLimbLost);
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plMsgGoreLimbLost, 1, plRTTIDefaultAllocator<plMsgGoreLimbLost>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("Joint", m_sJoint),
    PL_ENUM_MEMBER_PROPERTY("Limb", plGoreLimbType, m_Limb),
    PL_MEMBER_PROPERTY("Position", m_vPosition),
    PL_MEMBER_PROPERTY("LooseLimb", m_hLooseLimb),
    PL_MEMBER_PROPERTY("WasStump", m_bWasStump),
  }
  PL_END_PROPERTIES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;

PL_IMPLEMENT_MESSAGE_TYPE(plMsgGoreLimbsRestored);
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plMsgGoreLimbsRestored, 1, plRTTIDefaultAllocator<plMsgGoreLimbsRestored>)
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

void plMsgGoreHit::SetSizeFromDamage(float fDamage)
{
  const float fStrength = plMath::Clamp(fDamage / 100.0f, 0.0f, 1.0f);

  m_fWidth = plMath::Lerp(0.03f, 0.08f, fStrength);
  m_fLength = 0.0f;
  m_fDepth = plMath::Lerp(0.045f, 0.14f, fStrength);
  m_bBreaksBone = fDamage >= 60.0f;
}

#pragma once

#include <GorePlugin/GoreDLL.h>

#include <Core/Messages/EventMessage.h>
#include <Foundation/Reflection/Reflection.h>

struct plGoreWoundKind
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Bullet,
    Blade,
    Blast,

    Default = Bullet
  };
};

PL_DECLARE_REFLECTABLE_TYPE(PL_GOREPLUGIN_DLL, plGoreWoundKind);

/// \brief Wounds a character that has a plGoreComponent. Does no damage by itself.
///
/// For weapons that know more than plMsgDamage can say: the size of the cut and the angle of the blade.
struct PL_GOREPLUGIN_DLL plMsgGoreHit : public plEventMessage
{
  PL_DECLARE_MESSAGE_TYPE(plMsgGoreHit, plEventMessage);

  plVec3 m_vPosition = plVec3::MakeZero();
  plVec3 m_vDirection = plVec3::MakeZero(); ///< The way the bullet or blade went.
  plVec3 m_vBlade = plVec3::MakeZero();     ///< Along the edge of the blade. Zero picks an angle.
  plString m_sHitObjectName;                ///< Name of the hitbox, if one was hit.

  plEnum<plGoreWoundKind> m_Kind;
  float m_fWidth = 0.05f;  ///< metres
  float m_fLength = 0.0f;  ///< metres, along the blade. Zero for a round wound.
  float m_fDepth = 0.05f;  ///< metres
  bool m_bBreaksBone = false;
  float m_fRange = -1.0f; ///< Metres the shot travelled, for the mist. Below zero, the distance to the camera counts instead.

  /// \brief A round wound for a weapon of which only the damage is known. 100 is enough to kill a person.
  void SetSizeFromDamage(float fDamage);
};

struct plGoreLimbType
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Arm,
    Leg,
    Head,
    Other,

    Default = Other
  };
};

PL_DECLARE_REFLECTABLE_TYPE(PL_GOREPLUGIN_DLL, plGoreLimbType);

/// \brief Sent by plGoreComponent as an event when a limb comes off, starting at its own object.
struct PL_GOREPLUGIN_DLL plMsgGoreLimbLost : public plEventMessage
{
  PL_DECLARE_MESSAGE_TYPE(plMsgGoreLimbLost, plEventMessage);

  plString m_sJoint; ///< The joint at the near end of the limb. Everything that hangs on it is gone.
  plEnum<plGoreLimbType> m_Limb;
  plVec3 m_vPosition = plVec3::MakeZero();
  plGameObjectHandle m_hLooseLimb; ///< Invalid when none was made, for example on a dedicated server.

  /// The rest of a limb that had lost its end before, for example an upper arm without a forearm.
  bool m_bWasStump = false;
};

/// \brief Sent by plGoreComponent as an event when a character that lost limbs has all of them back, starting at its own object.
struct PL_GOREPLUGIN_DLL plMsgGoreLimbsRestored : public plEventMessage
{
  PL_DECLARE_MESSAGE_TYPE(plMsgGoreLimbsRestored, plEventMessage);
};

#pragma once

#include <GorePlugin/Kernel/GoreTypes.h>

#include <Foundation/Types/RefCounted.h>
#include <Foundation/Types/SharedPtr.h>

/// The part of a body a joint moves, read from its name.
struct plGoreRole
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    None,
    Pelvis,
    Spine,
    Neck,
    Head,
    UpperArm,
    Forearm,
    Hand,
    Thigh,
    Shin,
    Foot,
    Other, ///< a limb found by its shape, without a name that says what it is

    Default = None
  };
};

/// What losing a limb means.
struct plGoreLimbKind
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

/// A stretch of the body between two joints that can be cut through.
struct plGoreLimb
{
  static constexpr plUInt16 NoJoint = 0xFFFF;

  plHashedString m_sJoint; ///< the joint at its near end; the limb and all below it hang on this one
  plUInt16 m_uiJoint = NoJoint;
  plUInt16 m_uiEndJoint = NoJoint;
  plUInt16 m_uiParentLimb = 0xFFFF;
  plGoreLimbKind::Enum m_Kind = plGoreLimbKind::Other;
  plGoreRole::Enum m_Role = plGoreRole::Other;
  plUInt8 m_uiBones = 1; ///< forearms and shins have two
};

/// \brief The limbs of a skeleton, found from joint names and, where those say nothing, from the shape of the joint tree.
class PL_GOREPLUGIN_DLL plGoreAnatomy : public plRefCounted
{
public:
  struct Joint
  {
    plHashedString m_sName;
    plUInt16 m_uiParent = 0xFFFF;
    plGoreRole::Enum m_Role = plGoreRole::None;
  };

  /// \param positions the joints in the bind pose of the mesh that covers most of them
  /// \param vertexShare how much of the mesh each joint moves, all together 1
  void Build(plArrayPtr<const Joint> joints, plArrayPtr<const plVec3> positions, plArrayPtr<const float> vertexShare);

  plArrayPtr<const Joint> GetJoints() const { return m_Joints; }
  plArrayPtr<const plGoreLimb> GetLimbs() const { return m_Limbs; }

  /// True for the joint itself and everything that hangs on it.
  bool IsBelow(plUInt16 uiJoint, plUInt16 uiAncestor) const;

  plUInt16 FindJoint(const plTempHashedString& sName) const;
  plUInt16 FindLimb(plUInt16 uiJoint) const;

  /// The limb a joint belongs to: the nearest one at or above it. 0xFFFF for the torso.
  plUInt16 FindLimbOfJoint(plUInt16 uiJoint) const;

  static plGoreRole::Enum GetRoleFromName(plStringView sName);

private:
  void AddNamedLimbs(plArrayPtr<const plVec3> positions);
  void AddLimbsByShape(plArrayPtr<const plVec3> positions, plArrayPtr<const float> subtreeShare);
  void AddLimb(plUInt16 uiJoint, plUInt16 uiEndJoint, plGoreRole::Enum role, plGoreLimbKind::Enum kind);
  plUInt16 FindBelow(plUInt16 uiJoint, plGoreRole::Enum role) const;

  plDynamicArray<Joint> m_Joints;
  plDynamicArray<plGoreLimb> m_Limbs; ///< a limb always comes after the one it hangs on
};

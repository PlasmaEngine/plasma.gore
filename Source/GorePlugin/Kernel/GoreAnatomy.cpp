#include <GorePlugin/GorePCH.h>

#include <Foundation/Math/BoundingBox.h>
#include <Foundation/Strings/StringBuilder.h>
#include <GorePlugin/Kernel/GoreAnatomy.h>

namespace
{
  constexpr plUInt16 s_uiGoreNone = 0xFFFF;

  bool GoreContainsAny(plStringView sName, plArrayPtr<const char* const> words)
  {
    for (const char* szWord : words)
    {
      if (sName.FindSubString(szWord) != nullptr)
        return true;
    }

    return false;
  }

  plGoreLimbKind::Enum GoreKindOfRole(plGoreRole::Enum role)
  {
    switch (role)
    {
      case plGoreRole::UpperArm:
      case plGoreRole::Forearm:
      case plGoreRole::Hand:
        return plGoreLimbKind::Arm;
      case plGoreRole::Thigh:
      case plGoreRole::Shin:
      case plGoreRole::Foot:
        return plGoreLimbKind::Leg;
      case plGoreRole::Neck:
      case plGoreRole::Head:
        return plGoreLimbKind::Head;
      default:
        return plGoreLimbKind::Other;
    }
  }
} // namespace

plGoreRole::Enum plGoreAnatomy::GetRoleFromName(plStringView sName)
{
  // Letters only, so "Bip01 L UpperArm", "upper_arm.L" and "mixamorig:LeftUpLeg" read alike.
  plStringBuilder s;
  for (auto it : sName)
  {
    if ((it >= 'a' && it <= 'z') || (it >= 'A' && it <= 'Z'))
      s.Append(it);
  }
  s.ToLower();

  constexpr const char* helpers[] = {"twist", "roll", "helper", "pole", "target", "socket", "weapon", "prop", "attach", "cloth", "skirt", "hair", "jiggle", "correct", "metacarpal", "finger", "thumb", "index", "pinky", "middle", "ring", "toe", "clav", "shoulder", "armor", "armour", "headtop", "headset", "end", "nub", "ik"};
  constexpr const char* forearms[] = {"forearm", "lowerarm", "lowarm", "armlower", "elbow"};
  constexpr const char* hands[] = {"hand", "wrist"};
  constexpr const char* thighs[] = {"thigh", "upleg", "upperleg", "legupper"};
  constexpr const char* shins[] = {"calf", "shin", "lowerleg", "lowleg", "leglower", "knee"};
  constexpr const char* feet[] = {"foot", "ankle"};
  constexpr const char* pelvis[] = {"pelvis", "hips"};
  constexpr const char* spines[] = {"spine", "chest", "torso", "abdomen"};

  if (GoreContainsAny(s, helpers))
    return plGoreRole::None;
  if (GoreContainsAny(s, forearms))
    return plGoreRole::Forearm;
  if (GoreContainsAny(s, hands))
    return plGoreRole::Hand;
  if (GoreContainsAny(s, thighs))
    return plGoreRole::Thigh;
  if (GoreContainsAny(s, shins))
    return plGoreRole::Shin;
  if (GoreContainsAny(s, feet))
    return plGoreRole::Foot;
  if (s.FindSubString("neck") != nullptr)
    return plGoreRole::Neck;
  if (s.FindSubString("head") != nullptr)
    return plGoreRole::Head;
  if (GoreContainsAny(s, pelvis))
    return plGoreRole::Pelvis;
  if (GoreContainsAny(s, spines))
    return plGoreRole::Spine;
  if (s.FindSubString("arm") != nullptr && s.FindSubString("armature") == nullptr)
    return plGoreRole::UpperArm;
  if (s.FindSubString("leg") != nullptr)
    return plGoreRole::Shin;

  return plGoreRole::None;
}

void plGoreAnatomy::Build(plArrayPtr<const Joint> joints, plArrayPtr<const plVec3> positions, plArrayPtr<const float> vertexShare)
{
  m_Joints = joints;
  m_Limbs.Clear();

  for (Joint& joint : m_Joints)
  {
    joint.m_Role = GetRoleFromName(joint.m_sName.GetView());
  }

  AddNamedLimbs(positions);

  if (m_Limbs.GetCount() < 2)
  {
    m_Limbs.Clear();

    // joints come after their parents, so one pass from the end sums up each subtree
    plDynamicArray<float> subtreeShare;
    subtreeShare = vertexShare;
    for (plUInt32 i = m_Joints.GetCount(); i-- > 0;)
    {
      if (m_Joints[i].m_uiParent != s_uiGoreNone)
        subtreeShare[m_Joints[i].m_uiParent] += subtreeShare[i];
    }

    AddLimbsByShape(positions, subtreeShare);
  }

  for (plUInt32 uiLimb = 0; uiLimb < m_Limbs.GetCount(); ++uiLimb)
  {
    for (plUInt32 uiOther = 0; uiOther < uiLimb; ++uiOther)
    {
      if (IsBelow(m_Limbs[uiLimb].m_uiJoint, m_Limbs[uiOther].m_uiJoint))
        m_Limbs[uiLimb].m_uiParentLimb = static_cast<plUInt16>(uiOther);
    }
  }
}

bool plGoreAnatomy::IsBelow(plUInt16 uiJoint, plUInt16 uiAncestor) const
{
  while (uiJoint != s_uiGoreNone)
  {
    if (uiJoint == uiAncestor)
      return true;

    uiJoint = m_Joints[uiJoint].m_uiParent;
  }

  return false;
}

plUInt16 plGoreAnatomy::FindJoint(const plTempHashedString& sName) const
{
  for (plUInt32 i = 0; i < m_Joints.GetCount(); ++i)
  {
    if (m_Joints[i].m_sName == sName)
      return static_cast<plUInt16>(i);
  }

  return s_uiGoreNone;
}

plUInt16 plGoreAnatomy::FindLimb(plUInt16 uiJoint) const
{
  for (plUInt32 i = 0; i < m_Limbs.GetCount(); ++i)
  {
    if (m_Limbs[i].m_uiJoint == uiJoint)
      return static_cast<plUInt16>(i);
  }

  return s_uiGoreNone;
}

plUInt16 plGoreAnatomy::FindLimbOfJoint(plUInt16 uiJoint) const
{
  while (uiJoint != s_uiGoreNone)
  {
    const plUInt16 uiLimb = FindLimb(uiJoint);
    if (uiLimb != s_uiGoreNone)
      return uiLimb;

    uiJoint = m_Joints[uiJoint].m_uiParent;
  }

  return s_uiGoreNone;
}

plUInt16 plGoreAnatomy::FindBelow(plUInt16 uiJoint, plGoreRole::Enum role) const
{
  for (plUInt32 i = uiJoint + 1u; i < m_Joints.GetCount(); ++i)
  {
    if (m_Joints[i].m_Role == role && IsBelow(static_cast<plUInt16>(i), uiJoint))
      return static_cast<plUInt16>(i);
  }

  return s_uiGoreNone;
}

void plGoreAnatomy::AddLimb(plUInt16 uiJoint, plUInt16 uiEndJoint, plGoreRole::Enum role, plGoreLimbKind::Enum kind)
{
  plGoreLimb& limb = m_Limbs.ExpandAndGetRef();
  limb.m_sJoint = m_Joints[uiJoint].m_sName;
  limb.m_uiJoint = uiJoint;
  limb.m_uiEndJoint = uiEndJoint;
  limb.m_Role = role;
  limb.m_Kind = kind;
  limb.m_uiBones = (role == plGoreRole::Forearm || role == plGoreRole::Shin) ? 2 : 1;
}

void plGoreAnatomy::AddNamedLimbs(plArrayPtr<const plVec3> positions)
{
  for (plUInt32 i = 0; i < m_Joints.GetCount(); ++i)
  {
    const plUInt16 uiJoint = static_cast<plUInt16>(i);
    const plGoreRole::Enum role = m_Joints[i].m_Role;

    plGoreRole::Enum endRole = plGoreRole::None;
    switch (role)
    {
      case plGoreRole::Neck:
        endRole = plGoreRole::Head;
        break;
      case plGoreRole::UpperArm:
        endRole = plGoreRole::Forearm;
        break;
      case plGoreRole::Forearm:
        endRole = plGoreRole::Hand;
        break;
      case plGoreRole::Thigh:
        endRole = plGoreRole::Shin;
        break;
      case plGoreRole::Shin:
        endRole = plGoreRole::Foot;
        break;
      default:
        break;
    }

    if (endRole == plGoreRole::None)
      continue;

    // only the first of several joints with one role, such as neck_01 and neck_02
    bool bFirst = true;
    for (plUInt16 uiParent = m_Joints[i].m_uiParent; uiParent != s_uiGoreNone; uiParent = m_Joints[uiParent].m_uiParent)
    {
      if (m_Joints[uiParent].m_Role == role)
        bFirst = false;
    }

    const plUInt16 uiEnd = FindBelow(uiJoint, endRole);
    if (!bFirst || uiEnd == s_uiGoreNone || (positions[uiEnd] - positions[i]).GetLength() < 0.001f)
      continue;

    AddLimb(uiJoint, uiEnd, role, GoreKindOfRole(role));
  }
}

void plGoreAnatomy::AddLimbsByShape(plArrayPtr<const plVec3> positions, plArrayPtr<const float> subtreeShare)
{
  plBoundingBox bounds = plBoundingBox::MakeInvalid();
  for (const plVec3& vPosition : positions)
  {
    bounds.ExpandToInclude(vPosition);
  }

  if (!bounds.IsValid())
    return;

  const plVec3 vExtents = bounds.GetExtents();
  const float fSize = plMath::Max(vExtents.x, vExtents.y, vExtents.z);

  for (plUInt32 i = 0; i < m_Joints.GetCount(); ++i)
  {
    if (m_Joints[i].m_uiParent == s_uiGoreNone || subtreeShare[i] < 0.01f || subtreeShare[i] > 0.30f)
      continue;

    // the child that carries most of the rest
    plUInt16 uiEnd = s_uiGoreNone;
    for (plUInt32 c = i + 1; c < m_Joints.GetCount(); ++c)
    {
      if (m_Joints[c].m_uiParent == i && (uiEnd == s_uiGoreNone || subtreeShare[c] > subtreeShare[uiEnd]))
        uiEnd = static_cast<plUInt16>(c);
    }

    if (uiEnd == s_uiGoreNone || (positions[uiEnd] - positions[i]).GetLength() < fSize * 0.06f)
      continue;

    float fLowest = positions[i].z;
    for (plUInt32 c = i + 1; c < m_Joints.GetCount(); ++c)
    {
      if (IsBelow(static_cast<plUInt16>(c), static_cast<plUInt16>(i)))
        fLowest = plMath::Min(fLowest, positions[c].z);
    }

    const bool bReachesGround = fLowest < bounds.m_vMin.z + vExtents.z * 0.12f;
    AddLimb(static_cast<plUInt16>(i), uiEnd, plGoreRole::Other, bReachesGround ? plGoreLimbKind::Leg : plGoreLimbKind::Other);
  }
}

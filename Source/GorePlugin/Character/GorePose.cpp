#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Character/GoreCharacterData.h>
#include <GorePlugin/Character/GorePose.h>
#include <GorePlugin/Kernel/GoreMath.h>

bool plGorePose::IsValid(const plGoreCharacterData& character) const
{
  const plArrayPtr<const plGoreMeshData> meshes = character.GetMeshes();
  if (m_Meshes.GetCount() != meshes.GetCount())
    return false;

  for (plUInt32 i = 0; i < meshes.GetCount(); ++i)
  {
    if (m_Meshes[i].m_Bones.GetCount() < meshes[i].m_uiBoneCount)
      return false;
  }
  return true;
}

plMat4 plGorePose::GetJoint(const plGoreCharacterData& character, plUInt16 uiJoint) const
{
  const plArrayPtr<const plGoreMeshData> meshes = character.GetMeshes();
  const plArrayPtr<const plGoreAnatomy::Joint> joints = character.GetAnatomy().GetJoints();

  for (plUInt16 uiMoving = uiJoint; uiMoving != plGoreLimb::NoJoint; uiMoving = joints[uiMoving].m_uiParent)
  {
    for (plUInt32 i = 0; i < meshes.GetCount(); ++i)
    {
      const plUInt32 uiMesh = (character.GetMainMesh() + i) % meshes.GetCount();
      const plUInt16 uiBone = meshes[uiMesh].m_JointToBone[uiMoving];
      if (uiBone != plGoreMeshData::NoBone)
        return m_Meshes[uiMesh].m_Bones[uiBone] * meshes[uiMesh].m_JointToMesh[uiJoint];
    }
  }

  return meshes[character.GetMainMesh()].m_JointToMesh[uiJoint];
}

plTransform plGorePose::GetJointFrame(const plGoreCharacterData& character, plUInt16 uiJoint) const
{
  return MakeFrame(GetJoint(character, uiJoint));
}

plTransform plGorePose::MakeFrame(const plMat4& mJoint)
{
  const plVec3 vX = plGoreMath::SafeNormalized(mJoint.TransformDirection(plVec3(1, 0, 0)), plVec3(1, 0, 0));
  const plVec3 vAlongY = mJoint.TransformDirection(plVec3(0, 1, 0));
  const plVec3 vY = plGoreMath::SafeNormalized(vAlongY - vX * vX.Dot(vAlongY), vX.GetOrthogonalVector().GetNormalized());

  plMat3 mRotation;
  mRotation.SetColumn(0, vX);
  mRotation.SetColumn(1, vY);
  mRotation.SetColumn(2, vX.CrossRH(vY));

  plQuat qRotation = plQuat::MakeFromMat3(mRotation);
  qRotation.Normalize();
  return plTransform(mJoint.GetTranslationVector(), qRotation);
}

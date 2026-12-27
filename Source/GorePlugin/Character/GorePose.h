#pragma once

#include <GorePlugin/GoreDLL.h>

#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Math/Mat4.h>
#include <Foundation/Math/Transform.h>

class plGoreCharacterData;

/// \brief The pose of a character at one moment.
///
/// In character space: the character's object without its scale. The scale is part of the matrices, so distances are metres
/// and numbers stay small far away from the world's origin.
struct PL_GOREPLUGIN_DLL plGorePose
{
  struct Mesh
  {
    plDynamicArray<plMat4> m_Bones; ///< one per bone, from the bind pose of the mesh into character space
    plDynamicArray<float> m_MorphWeights;
  };

  plHybridArray<Mesh, 4> m_Meshes; ///< parallel to plGoreCharacterData::GetMeshes()

  bool IsValid(const plGoreCharacterData& character) const;

  /// From the space of a joint into character space. Joints without vertices follow their parent.
  plMat4 GetJoint(const plGoreCharacterData& character, plUInt16 uiJoint) const;

  /// Position and rotation of a joint, without scale.
  plTransform GetJointFrame(const plGoreCharacterData& character, plUInt16 uiJoint) const;

  /// The frame of any joint matrix. The joints of mirrored characters are mirrored as well, which no rotation can express:
  /// the frame then has their x and y axes, and the mirroring stays in what is converted into it.
  static plTransform MakeFrame(const plMat4& mJoint);
};

#pragma once

#include <GorePlugin/Kernel/GoreMeshSolver.h>

/// \brief A human made from a distance field, so the checks need no character asset.
///
/// 1.8 m tall, Z up, facing +X, with a 17-joint skeleton and four skin weights per vertex.
struct TestCharacter
{
  plSharedPtr<plGoreAnatomy> m_pAnatomy;
  plSharedPtr<plGoreBody> m_pBody;
  plDynamicArray<const char*> m_JointNames;
  plGoreBody::Source m_Source; ///< what m_pBody was built from

  /// \param fCell edge length of the triangles
  /// \param bFlipped stores the triangles the other way round
  /// \param bShirt adds a separate layer from the hips to the elbows around the body as sub-mesh 1
  /// \param bClothShirt the shirt is moved by a cloth simulation
  void Create(float fCell, bool bFlipped = false, bool bShirt = false, bool bClothShirt = false);

  plUInt32 FindLimb(const char* szJoint) const;
};

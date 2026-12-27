#pragma once

#include <GorePlugin/Kernel/GoreTypes.h>

#include <Foundation/Math/BoundingBox.h>

/// \brief The removed volume of a set of hits as a distance: negative inside a hole, positive in what is left.
///
/// The border is ragged. Bones stick out of it unless the hit was strong enough to break them.
class PL_GOREPLUGIN_DLL plGoreField
{
public:
  plGoreField() = default;
  plGoreField(plArrayPtr<const plGoreShape> shapes, plArrayPtr<const plGoreInnerBone> bones);

  bool IsEmpty() const { return m_Shapes.IsEmpty(); }

  float Evaluate(const plVec3& vPosition) const;

  /// What one hit looks like, in metres and in the bind pose of the mesh.
  struct Hit
  {
    plVec3 m_vPosition;                   ///< on the skin
    plVec3 m_vNormal;                     ///< of the skin, unit
    plVec3 m_vDirection;                  ///< the way the bullet or blade went, unit
    plVec3 m_vBlade = plVec3::MakeZero(); ///< along the edge of a blade. Zero lets a long cut take its angle from the seed.

    float m_fWidth = 0.05f;
    float m_fLength = 0.0f; ///< longer than the width for a slash
    float m_fDepth = 0.05f;
    float m_fSeed = 0.0f;

    plUInt32 m_uiId = 0;
    bool m_bBreaksBone = false;
    bool m_bWall = true;
  };

  static plGoreShape MakeShape(const Hit& hit);

  /// Distance to a hit's plain shape, without the ragged border.
  static float GetShapeDistance(const plVec3& vPosition, const plGoreShape& shape);

  /// The box that holds everything a hit changes on the mesh.
  static plBoundingBox GetReach(const plGoreShape& shape);

  /// Distance to the nearest bone, negative inside.
  static float GetBoneDistance(const plVec3& vPosition, plArrayPtr<const plGoreInnerBone> bones);

  /// True when a bigger hit already removed everything this one would.
  static bool IsSwallowed(const plGoreShape& shape, plArrayPtr<const plGoreShape> shapes);

private:
  plHybridArray<plGoreShape, 8> m_Shapes;
  plHybridArray<plGoreInnerBone, 8> m_Bones;
};

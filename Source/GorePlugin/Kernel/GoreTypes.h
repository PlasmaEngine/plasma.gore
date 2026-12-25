#pragma once

#include <GorePlugin/GoreDLL.h>

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Math/Vec3.h>
#include <Foundation/Strings/HashedString.h>

/// What a vertex of the flesh mesh shows. The flesh shader reads it from TexCoord0.x, see ToTexCoord().
struct plGoreSurface
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Puncture, ///< painted bullet hole on the skin
    Slash,    ///< painted cut on the skin
    Blast,    ///< painted burn and tear on the skin
    Soak,     ///< blood-soaked band around a hole or a stump
    Flesh,    ///< the wall of a hole or the face of a stump
    Bone,
    Drop, ///< loose blood
    Mist, ///< a puff of blood in the air

    Default = Flesh
  };

  /// Offset by GORE_KIND_BASE of the shader's GoreTypes.h, so the shader doesn't mistake the texture coordinates of an ordinary
  /// mesh, such as the ball of the material preview, for a wound.
  static float ToTexCoord(plUInt32 uiSurface) { return 16.0f + uiSurface; }
};

/// \brief A vertex the cutter made or copied.
///
/// It is a weighted mix of up to three vertices of the source mesh, so every vertex stream, influence and morph target
/// can be interpolated from the source. Vertices of hole walls and stumps carry their own position and skin weights;
/// their mix is the nearest point of the skin's edge.
struct plGoreVertex
{
  PL_DECLARE_POD_TYPE();

  plVec3 m_vPosition;
  plVec3 m_vNormal;
  plUInt32 m_uiSource[3];
  float m_fSourceWeight[3];
  plUInt16 m_uiBone[4];
  float m_fBoneWeight[4];
  plVec3 m_vLocal; ///< wound-space position, see plGoreSurface
  float m_fValue;  ///< flesh: 1 at the skin, 0 deep inside
};

/// One corner of a triangle: a vertex of the source mesh, or one of the vertices the cutter made.
struct plGoreIndex
{
  static constexpr plUInt32 MadeBit = 0x80000000u;

  PL_ALWAYS_INLINE static bool IsMade(plUInt32 uiIndex) { return (uiIndex & MadeBit) != 0; }
  PL_ALWAYS_INLINE static plUInt32 Made(plUInt32 uiIndex) { return uiIndex | MadeBit; }
  PL_ALWAYS_INLINE static plUInt32 Raw(plUInt32 uiIndex) { return uiIndex & ~MadeBit; }
};

/// A triangle of the cutter. Its corners are plGoreIndex values.
struct plGoreTriangle
{
  PL_DECLARE_POD_TYPE();

  static constexpr plUInt16 NoSubMesh = 0xFFFF;

  plUInt32 m_uiIndex[3];
  plUInt32 m_uiSourceTriangle; ///< plInvalidIndex for flesh
  plUInt16 m_uiSubMesh;        ///< NoSubMesh for everything drawn with the flesh material
  plUInt8 m_uiSurface;         ///< plGoreSurface, only for flesh
  plUInt8 m_uiPadding;
};

/// \brief The volume one hit removes, in the mesh's bind pose.
///
/// A rounded bar from the skin into the body. A cut by a blade is also stretched along m_vHalfLength and thins out
/// toward both ends.
struct plGoreShape
{
  PL_DECLARE_POD_TYPE();

  plVec3 m_vStart;
  plVec3 m_vEnd;
  plVec3 m_vHalfLength; ///< zero for a round hole
  float m_fRadius;
  float m_fRoughness; ///< how far the ragged border strays, never enough to close a shallow hole
  float m_fSeed;
  plUInt32 m_uiId;
  bool m_bBreaksBone;
  bool m_bWall; ///< builds the inside; false for clothes that lie over the body

  bool IsSlash() const { return !m_vHalfLength.IsZero(0.0001f); }
};

/// A wound drawn on the skin without removing anything, in the mesh's bind pose.
struct plGorePaint
{
  PL_DECLARE_POD_TYPE();

  plVec3 m_vCenter;
  plVec3 m_vAcross; ///< unit, along the blade for a cut
  plVec3 m_vSide;   ///< unit
  plVec3 m_vInto;   ///< unit, into the body
  float m_fHalfLength;
  float m_fHalfWidth;
  float m_fSeed;
  plUInt8 m_uiSurface; ///< plGoreSurface Puncture, Slash or Blast
};

/// A plane through a limb. Everything beyond it that hangs on the joint comes off.
struct plGoreCut
{
  PL_DECLARE_POD_TYPE();

  plVec3 m_vPoint;
  plVec3 m_vAxis;       ///< unit, toward the end of the limb
  plUInt16 m_uiJoint;   ///< index into plGoreAnatomy::m_Joints
  plUInt16 m_uiLimb;    ///< index into plGoreAnatomy::m_Limbs
  plUInt8 m_uiBones;    ///< bone ends shown on the stump
  bool m_bCap;          ///< flesh on the stump; false for clothes over the body, which only get a soaked edge
  float m_fSeed;
};

/// A rounded bone inside the body: seen in holes and on stumps.
struct plGoreInnerBone
{
  PL_DECLARE_POD_TYPE();

  plVec3 m_vA;
  plVec3 m_vB;
  float m_fRadius;
};

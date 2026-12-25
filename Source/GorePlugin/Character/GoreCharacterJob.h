#pragma once

#include <GorePlugin/Character/GoreCharacterData.h>
#include <GorePlugin/Character/GoreMeshBuilder.h>
#include <GorePlugin/Character/GorePose.h>
#include <GorePlugin/Character/GoreState.h>

/// \brief A hit that has not been placed on the skin yet.
struct plGoreNewHit
{
  /// Where the hit is if this joint moves the skin there. In the space of the joint, since the pose changes until a worker
  /// thread looks at it.
  struct Place
  {
    PL_DECLARE_POD_TYPE();

    plUInt16 m_uiJoint;
    plVec3 m_vPosition;
    plVec3 m_vDirection;
    plVec3 m_vBlade;
  };

  plHybridArray<Place, 4> m_Places; ///< the most likely one first

  // in metres of the mesh
  float m_fWidth = 0.05f;
  float m_fLength = 0.0f;
  float m_fDepth = 0.05f;

  plGoreWoundKind::Enum m_Kind = plGoreWoundKind::Bullet;
  bool m_bHole = true;
  bool m_bBreaksBone = false;
};

/// \brief Adds hits to a character, finds out which limbs come off, and builds the meshes. Runs on a worker thread.
class PL_GOREPLUGIN_DLL plGoreCharacterJob : public plRefCounted
{
public:
  /// A limb comes off when less than this share of it is left at its thinnest place.
  static constexpr float s_fLimbHolds = 0.36f;

  /// Nobody lives with less of the head than this.
  static constexpr float s_fHeadLives = 0.6f;

  /// Runs the job in the background.
  static Plasma::JobHandle Start(const plSharedPtr<plGoreCharacterJob>& pJob);

  /// Waits for every job, also for those that nobody needs any more.
  static void WaitForAll();

  // what to do

  plSharedPtr<const plGoreCharacterData> m_pCharacter;
  plGorePose m_Pose;
  plString m_sFleshMaterial;

  plGoreState m_State; ///< before the new hits on input, after them on output
  plDynamicArray<plGoreNewHit> m_NewHits;
  plHybridArray<plUInt16, 4> m_NewLostLimbs; ///< joints of limbs that come off without a hit
  bool m_bHasNews = false;                   ///< there are new hits or lost limbs, so this machine decides what comes of them

  /// Limbs that are gone in m_State already and need their loose piece, because another machine cut them off.
  plHybridArray<plUInt16, 4> m_PiecesOfLostLimbs;

  /// Wounds of these pieces that m_State doesn't have any more.
  plDynamicArray<plGoreHit> m_PieceHits;

  bool m_bLimbsComeOff = true;
  bool m_bBuildMeshes = true; ///< false on a machine without a screen

  // What the player wants to see. The state is the same for everyone.
  bool m_bShowWounds = true;
  bool m_bShowHoles = true; ///< otherwise all wounds are painted
  bool m_bShowLostLimbs = true;

  /// What a mesh looked like after the last job. Handed on from job to job.
  struct MeshCache
  {
    /// Fits nothing, so the mesh is built again.
    static constexpr plUInt64 UnknownKey = ~plUInt64(0);

    plUInt64 m_uiKey = 0; ///< of all that is visible on this mesh, 0 for an untouched one
    plDynamicArray<plGoreHoleGroupPtr> m_Holes;
  };
  plHybridArray<MeshCache, 4> m_Cache; ///< parallel to the meshes of the character

  // what came out

  struct MeshResult
  {
    bool m_bChanged = false;    ///< false: what is drawn now stays
    bool m_bBodyIsWhole = true; ///< all triangles of the asset are still there
    plGoreMeshBuilder::BodyTriangles m_Body;
    bool m_bHasSkin = false;
    bool m_bHasFlesh = false;
    plMeshResourceDescriptor m_Skin;
    plMeshResourceDescriptor m_Flesh;
  };
  plHybridArray<MeshResult, 4> m_Meshes; ///< parallel to the meshes of the character

  struct Piece
  {
    struct Mesh
    {
      plUInt32 m_uiCharacterMesh = 0;
      bool m_bFlesh = false;
      plMeshResourceDescriptor m_Mesh;
    };

    plUInt16 m_uiJoint = 0;
    plHybridArray<Mesh, 4> m_Meshes; ///< in the frame of the joint, see plGorePose::GetJointFrame
    plHybridArray<plVec3, 48> m_Outermost; ///< of its skin, in the same frame. For the physics shape.
  };
  plDynamicArray<Piece> m_Pieces;

  /// A cut surface on the body.
  struct Stump
  {
    PL_DECLARE_POD_TYPE();

    plVec3 m_vPosition; ///< in the space of the joint
    plVec3 m_vNormal;   ///< unit, away from the body
    plUInt16 m_uiJoint;
    plUInt8 m_uiKind; ///< plGoreLimbKind
    bool m_bNew;      ///< since this job
    bool m_bWasStump; ///< an end of the limb was gone before this job
  };
  plHybridArray<Stump, 4> m_Stumps;

  bool m_bHeadDestroyed = false;

  void Run();

private:
  /// A hit on one mesh of the character.
  struct Mark
  {
    bool m_bTouched = false;
    bool m_bOutside = false; ///< nothing lies over the mesh here
    plVec3 m_vPosition = plVec3::MakeZero();
    plVec3 m_vNormal = plVec3::MakeZero();
    plGoreShape m_Shape;
  };

  struct MarkedHit
  {
    plGoreHit m_Hit;
    bool m_bRemains = true;         ///< part of the state after this job
    plHybridArray<Mark, 4> m_Marks; ///< parallel to the meshes of the character
  };

  // hits

  void PlaceNewHits();
  bool PlaceHit(const plGoreNewHit& newHit, plGoreHit& out_hit) const;
  bool FindSkin(plUInt16 uiJoint, const plVec3& vPosition, const plVec3& vDirection, plGoreHit& out_hit) const;
  bool IsMovedBy(const plGoreMeshData& mesh, plUInt32 uiTriangle, plUInt16 uiJoint) const;
  void MarkMeshes();
  void MarkMeshes(MarkedHit& ref_hit) const;
  plGorePaint MakePaint(const plGoreHit& hit, plUInt32 uiMesh, const Mark& mark) const;

  // limbs

  void LoseLimbsWithoutHit();
  void LoseWeakLimbs();
  void CheckHead();
  void ForgetHitsOnLostLimbs();
  bool MakeCut(const plGoreLostLimb& limb, plUInt32 uiMesh, plGoreCut& out_cut) const;
  void MakeStumps();

  /// How far a point of a joint lies beyond the nearest cut, in metres of the mesh. Negative on the body.
  float GetDistanceBeyondCuts(plUInt16 uiJoint, const plVec3& vPosition) const;

  bool IsLimbLost(plUInt32 uiLimb) const;

  // meshes

  void BuildMeshes();
  void BuildMesh(plUInt32 uiMesh);
  bool IsBodyOfPiece(const Piece& piece, const Piece::Mesh& mesh) const;
  void FindOutermostPoints(Piece& ref_piece) const;

  plDynamicArray<MarkedHit> m_Hits;
  plHybridArray<plUInt16, 4> m_CutOffNow; ///< joints
};

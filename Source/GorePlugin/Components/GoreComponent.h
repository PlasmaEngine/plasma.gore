#pragma once

#include <GorePlugin/Character/GoreCharacterJob.h>
#include <GorePlugin/Components/GoreMeshSource.h>
#include <GorePlugin/Profile/GoreRules.h>
#include <GorePlugin/World/GoreLook.h>

#include <Core/World/World.h>

class plGoreWorldModule;
class plJoltHitboxComponent;
class plJoltRagdollComponent;
struct plMsgDamage;

using plGoreComponentManager = plComponentManagerSimple<class plGoreComponent, plComponentUpdateType::WhenSimulating>;

/// \brief Lets a character be wounded, lose limbs and bleed.
///
/// Add it to the object that has the character's health. It finds the character's animated meshes, hitboxes and ragdoll on
/// that object and below it, so nothing has to be prepared or set up: where limbs can be cut and what is inside follows from
/// the skeleton and the skin.
///
/// Every plMsgDamage with a position leaves a wound. Weapons that know more about their cut send plMsgGoreHit instead.
/// Sends plMsgGoreLimbLost when a limb comes off and plMsgGoreLimbsRestored when all of them are back.
class PL_GOREPLUGIN_DLL plGoreComponent : public plComponent
{
  PL_DECLARE_COMPONENT_TYPE(plGoreComponent, plComponent, plGoreComponentManager);

  //////////////////////////////////////////////////////////////////////////
  // plComponent

public:
  virtual void SerializeComponent(plWorldWriter& inout_stream) const override;
  virtual void DeserializeComponent(plWorldReader& inout_stream) override;

protected:
  virtual void OnActivated() override;
  virtual void OnDeactivated() override;
  virtual void OnSimulationStarted() override;

  //////////////////////////////////////////////////////////////////////////
  // plGoreComponent

public:
  plGoreComponent();
  ~plGoreComponent();

  /// \brief What the character looks like inside and how much it takes to cut it up.
  void SetProfile(const plGoreProfileResourceHandle& hProfile);                       // [ property ]
  const plGoreProfileResourceHandle& GetProfile() const { return m_hProfile; }        // [ property ]
  PL_ADD_RESOURCEHANDLE_ACCESSORS_WITH_SETTER(Profile, m_hProfile, SetProfile);

  /// \brief Hits leave real holes at any distance, for bosses and characters in close-ups. Others get painted wounds when
  /// they are far away.
  bool m_bImportantCharacter = false; // [ property ]

  /// \brief Wounds the character without damaging it.
  void AddHit(const plMsgGoreHit& hit);

  /// \brief The same for scripts. Sizes are in metres. A length of zero makes a round wound.
  void Wound(const plVec3& vPosition, const plVec3& vDirection, const plVec3& vBlade, float fWidth, float fLength, float fDepth); // [ scriptable ]

  /// \brief Takes a limb off, given by its joint or any joint below it. Does nothing if the character can't lose it.
  void LoseLimb(plStringView sJoint); // [ scriptable ]

  /// \brief The same for the body part nearest to a place in the world, so nothing comes off when that is the torso.
  /// For hits that don't tell the joint, like those on a ragdoll.
  void LoseLimbAt(const plVec3& vPosition); // [ scriptable ]

  /// \brief Whether the joint is on a limb that came off.
  bool HasLostLimb(plStringView sJoint) const; // [ scriptable ]

  /// \brief Makes the character whole again. Loose limbs stay where they are.
  void Reset(); // [ scriptable ]

  /// \brief Tells the component that the character died or lives again. A limp ragdoll counts as dead anyway.
  void SetDead(bool bDead); // [ scriptable ]
  bool IsDead() const { return m_bDead; }

  /// \brief Whether a hit or a lost limb can't be seen yet, because its meshes are still being made.
  bool IsWorking() const { return HasWork() || m_pJob != nullptr || !m_EarlyHits.IsEmpty(); }

  /// \brief All wounds and lost limbs. Setting it makes the character look the same as the one it comes from, for save games
  /// and for other players.
  void SetState(plDataBuffer state); // [ property ]
  plDataBuffer GetState() const;     // [ property ]

  /// \brief For a character that several players see. What happens to it then doesn't depend on the Gore setting of the player
  /// at this machine, only what is drawn here does.
  void SetShared(bool bShared) { m_bShared = bShared; } // [ scriptable ]
  bool IsShared() const { return m_bShared; }

  /// \brief Whether plMsgDamage leaves wounds. Turn it off when something else sends a plMsgGoreHit for each hit.
  void SetWoundsFromDamage(bool bEnable) { m_bWoundsFromDamage = bEnable; }

  /// \brief Gives the objects that hang on a loose limb back to the character, inactive, until Reset(). For plGoreWorldModule.
  void TakeBackAttachments(const plGameObjectHandle& hLooseLimb);

  /// \brief The same for one object, or for the one it is part of. For a weapon that is dropped in another way.
  void TakeBackAttachment(const plGameObject& object);

protected:
  void OnMsgDamage(plMsgDamage& ref_msg);   // [ msg handler ]
  void OnMsgGoreHit(plMsgGoreHit& ref_msg); // [ msg handler ]

  void Update();

private:
  /// One animated mesh of the character, or one level of detail of it, and what is drawn with it.
  struct Part
  {
    plComponentHandle m_hAnimatedMesh;
    plUInt32 m_uiLod = 0;
    plMeshResourceHandle m_hMesh;
    plComponentHandle m_hSkin;  ///< plGoreSurfaceComponent
    plComponentHandle m_hFlesh; ///< plGoreSurfaceComponent
    bool m_bOverridden = false;
  };

  /// Something the character carried on a limb that came off.
  struct Attachment
  {
    plGameObjectHandle m_hObject;
    plGameObjectHandle m_hOldParent;
    plTransform m_OldLocalTransform;
    plGameObjectHandle m_hLooseLimb;
    bool m_bTakenBack = false;
  };

  struct BleedingStump
  {
    plUInt16 m_uiJoint;
    plVec3 m_vPosition; ///< in the space of the joint
    plVec3 m_vNormal;
    float m_fAge = 0.0f;
  };

  /// A hit that came before the character was ready for it, relative to the owner.
  struct EarlyHit
  {
    plMsgGoreHit m_Hit;
    bool m_bHole = true;
    plTime m_Time;
  };

  /// What others are told at the end of an update. They may do anything then: reset the character, change it or switch it off.
  struct Outcome
  {
    plHybridArray<plMsgGoreLimbLost, 2> m_LostLimbs;
    bool m_bFatal = false; ///< the character can't live like this
  };

  // character
  /// Every level of every active mesh below the owner. The levels of a mesh follow each other, the finest one first.
  void CollectAnimatedMeshes(plDynamicArray<Part>& out_parts);

  /// Finds the meshes that move with the character's skeleton. Returns false while one of them loads.
  bool FindParts(plSkeletonResourceHandle& out_hSkeleton);
  bool HavePartsChanged();
  void ForgetParts();
  bool PrepareCharacter();

  /// Called once for a character that got ready.
  void StartWithCharacter();
  void ForgetWoundsOfOtherSkeleton();
  void UsePhysicsSkeleton();
  void SetHitboxPose(plJoltHitboxComponent& ref_hitboxes, const plGorePose& pose) const;
  plGoreMeshSource GetSource(const Part& part) const;

  /// The owner without its scale, see plGorePose.
  plTransform GetCharacterFrame() const;
  bool CapturePose(plGorePose& out_pose) const;

  /// Like plGorePose::GetJoint, but in world space and without copying the pose.
  bool GetJointInWorld(plUInt16 uiJoint, plMat4& out_transform) const;

  /// What may happen to the character. What is drawn of it follows from plGoreRules::GetCurrent().
  plGoreRules GetStateRules() const { return m_bShared ? plGoreRules::GetForAllPlayers() : plGoreRules::GetCurrent(); }

  // hits
  /// Fails while the character has no pose.
  plResult QueueHit(const plMsgGoreHit& hit, bool bHole);
  void AddEarlyHit(const plMsgGoreHit& hit);
  void QueueEarlyHits();
  void MeasureJoints(const plVec3& vPathStart, const plVec3& vPathEnd, const plGorePose& pose, plDynamicArray<plVec3>& out_positions, plDynamicArray<float>& out_distances) const;
  void FindPlaces(const plMsgGoreHit& hit, const plGorePose& pose, plGoreNewHit& out_hit) const;
  bool CanBeHurt() const;
  bool WantsRealHole(const plMsgGoreHit& hit) const;

  // work
  bool HasWork() const;
  bool IsWaitingForMeshes() const;
  void LookForOtherClothes();
  void StartJob();
  void FinishJob(Outcome& out_outcome);

  /// Forgets a running job and everything that came with it.
  void CancelJob();

  /// Forgets a running job. The next one gets its hits.
  void PostponeJob();
  bool CanSwap() const;
  void SwapMeshes(plGoreCharacterJob& ref_job);
  void SetBody(Part& ref_part, const plGoreMeshData& data, plGoreMeshBuilder::BodyTriangles& ref_triangles);
  void SetSurface(plComponentHandle& inout_hSurface, const Part& part, bool bFlesh, bool bVisible, plMeshResourceDescriptor& ref_mesh);

  /// Draws this instead of the part's mesh, or the mesh itself for an invalid handle.
  void SetDrawnMesh(Part& ref_part, const plMeshResourceHandle& hMesh);
  void RemoveVisuals();
  void SeverPhysics();

  /// Drops the limbs that came off in this job.
  void LoseLimbs(plGoreCharacterJob& ref_job, Outcome& out_outcome);
  void TellOutcome(Outcome& ref_outcome);
  void TellLimbsRestored();
  plGameObjectHandle DropPiece(plGoreCharacterJob::Piece& ref_piece, const plGoreCharacterJob::Stump& stump);
  void MoveAttachments(const plGoreCharacterJob::Stump& stump, const plGameObjectHandle& hLooseLimb);
  void TakeBack(Attachment& ref_attachment);
  void GiveBackAttachments();
  void ShowHair(bool bShow);
  void Kill();

  // blood
  void Bleed(float fTimeStep);
  void MakePool(float fTimeStep);

  plJoltRagdollComponent* FindRagdoll();

  /// Whether the body is a ragdoll without any strength left.
  bool IsLimp();

  plEventMessageSender<plMsgGoreLimbLost> m_LimbLostSender;           // [ event ]
  plEventMessageSender<plMsgGoreLimbsRestored> m_LimbsRestoredSender; // [ event ]

  plGoreProfileResourceHandle m_hProfile;
  plGoreState m_State;

  plGoreLookPtr m_pLook;
  plSharedPtr<plGoreCharacterData> m_pCharacter;
  plHybridArray<Part, 4> m_Parts; ///< parallel to the meshes of m_pCharacter once it is ready
  plTime m_NextCheck;
  plUInt32 m_uiVisibleRules = 0; ///< which kinds of gore the last job was allowed to show
  plUInt64 m_uiSkeleton = 0;     ///< of the names of the joints that the wounds are on
  bool m_bFailed = false;
  bool m_bStarted = false; ///< StartWithCharacter() was called for m_pCharacter

  // waiting for the next job
  plDynamicArray<EarlyHit> m_EarlyHits;
  plDynamicArray<plGoreNewHit> m_NewHits;
  plHybridArray<plHashedString, 2> m_NewLostLimbs;
  bool m_bRebuild = false;

  // for the next job, and kept until it is finished
  plHybridArray<plUInt16, 4> m_PiecesOfLostLimbs;
  plDynamicArray<plGoreHit> m_PieceHits;

  // what the running job works on
  plDynamicArray<plGoreNewHit> m_JobHits;
  plHybridArray<plHashedString, 2> m_JobLostLimbs;

  plSharedPtr<plGoreCharacterJob> m_pJob;
  Plasma::JobHandle m_JobHandle;
  plHybridArray<plGoreCharacterJob::MeshCache, 4> m_Cache;

  plHybridArray<Attachment, 2> m_Attachments;
  plHybridArray<plComponentHandle, 1> m_HiddenHair;
  plHybridArray<BleedingStump, 2> m_Stumps;

  bool m_bDead = false;
  bool m_bMadePool = false;
  bool m_bToldLimbLost = false; ///< plMsgGoreLimbLost was sent, and no plMsgGoreLimbsRestored since
  bool m_bShared = false;
  bool m_bWoundsFromDamage = true;
  bool m_bKilling = false; ///< the damage that arrives right now is our own
  plTime m_TimeOfDeath;
  float m_fLyingStill = 0.0f;
};

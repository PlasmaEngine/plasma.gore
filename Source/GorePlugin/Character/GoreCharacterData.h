#pragma once

#include <GorePlugin/Kernel/GoreBody.h>

#include <Core/ResourceManager/ResourceHandle.h>
#include <Foundation/Containers/HashTable.h>
#include <Foundation/Threading/AtomicInteger.h>
#include <Foundation/Threading/JobSystem.h>
#include <RendererCore/Meshes/CpuMeshResource.h>
#include <RendererCore/Meshes/MeshDeformation.h>
#include <RendererCore/Meshes/MeshResource.h>

class plSkeleton;

using plSkeletonResourceHandle = plTypedResourceHandle<class plSkeletonResource>;

/// \brief One skinned mesh of a character with everything needed to build cut copies of it.
struct PL_GOREPLUGIN_DLL plGoreMeshData
{
  static constexpr plUInt16 NoBone = 0xFFFF;

  plMeshResourceHandle m_hMesh;
  plUInt32 m_uiFullDetail = 0; ///< index of the mesh that this one stands in for at a distance, or its own index
  plUInt64 m_uiAssetHash = 0;  ///< of the mesh when the data was made, to notice that the asset changed

  plSharedPtr<plGoreBody> m_pBody;

  // the mesh asset in main memory, without its triangles
  plMeshBufferResourceDescriptor m_Vertices;
  plMeshDeformationData m_Deformation;
  plDynamicArray<plMeshResourceDescriptor::SubMesh> m_SubMeshes;
  plDynamicArray<plString> m_Materials;
  plHashTable<plHashedString, plMeshResourceDescriptor::BoneData> m_Bones;
  plSkeletonResourceHandle m_hDefaultSkeleton;
  float m_fMaxBoneVertexOffset = 0.0f;
  plBoundingBoxSphere m_Bounds;

  // one per joint of the character's skeleton
  plDynamicArray<plMat4> m_JointToMesh; ///< in the bind pose
  plDynamicArray<plMat4> m_MeshToJoint;
  plDynamicArray<plUInt16> m_JointToBone; ///< NoBone for joints this mesh doesn't use

  plUInt32 m_uiBoneCount = 0;
};

/// \brief The meshes of a character prepared for cutting. Shared by all characters that wear the same meshes.
///
/// Made on a worker thread the first time such a character enters the game.
class PL_GOREPLUGIN_DLL plGoreCharacterData : public plRefCounted
{
public:
  enum class State
  {
    Loading,   ///< waits for the mesh files
    Preparing, ///< a worker thread builds it
    Ready,
    Failed, ///< these meshes can't be cut
  };

  struct MeshFile
  {
    plMeshResourceHandle m_hMesh;

    /// Index of the mesh that this one stands in for at a distance, or its own index.
    plUInt32 m_uiFullDetail = 0;
  };

  /// Finds or starts the data for these meshes. Fast; the work happens in the background. Main thread only.
  static plSharedPtr<plGoreCharacterData> Get(plArrayPtr<const MeshFile> meshes, const plSkeletonResourceHandle& hSkeleton);

  /// Moves the preparation on. Main thread only.
  State Update();

  State GetState() const { return m_State; }
  bool IsReady() const { return m_State == State::Ready; }

  /// True when one of the mesh assets has changed since.
  bool IsOutdated() const;

  /// Frees what no character has used for a while. Main thread only.
  static void FreeUnused(plTime unusedFor);

  /// Waits for running preparations and frees everything.
  static void FreeAll();

  plArrayPtr<const plGoreMeshData> GetMeshes() const { return m_Meshes; }

  /// Coarse meshes only repeat what happens to the full mesh. They decide nothing, and no pieces fall off them.
  bool IsCoarse(plUInt32 uiMesh) const { return m_Meshes[uiMesh].m_uiFullDetail != uiMesh; }

  const plGoreAnatomy& GetAnatomy() const { return *m_pAnatomy; }
  const plSkeletonResourceHandle& GetSkeleton() const { return m_hSkeleton; }

  /// The skeleton with shapes for ragdoll and hitboxes: the character's own, or a fitted copy when that has none.
  const plSkeletonResourceHandle& GetPhysicsSkeleton() const { return m_hPhysicsSkeleton; }

  /// How a limb is cut off when nothing says where.
  struct LimbCut
  {
    bool m_bClean = false;     ///< The mesh can be cut here. Otherwise the limb only gets wounds.
    plUInt16 m_uiFleshMesh = 0; ///< The innermost mesh around the limb. It gets the stump, the ones over it are clothes.
    float m_fPosition = 0.5f;
    float m_fRadius = 0.05f;
  };

  const LimbCut& GetLimbCut(plUInt32 uiLimb) const { return m_LimbCuts[uiLimb]; }

  /// The mesh with the most of the body.
  plUInt32 GetMainMesh() const { return m_uiMainMesh; }

private:
  /// Loading while a file is on its way, Failed when one can't be loaded, else Preparing.
  State CheckFiles();

  // on the worker thread
  bool Prepare();
  bool PrepareMesh(plUInt32 uiMesh, const plSkeleton& skeleton, plArrayPtr<const plMat4> restPose, plArrayPtr<float> inout_vertexShare, plGoreBody::Source& out_source);
  void ChooseLimbCuts();

  State m_State = State::Loading;
  plTime m_LastUsed;

  plSkeletonResourceHandle m_hSkeleton;
  plSkeletonResourceHandle m_hPhysicsSkeleton;
  plDynamicArray<plCpuMeshResourceHandle> m_CpuMeshes; ///< until the data is ready
  plDynamicArray<plGoreMeshData> m_Meshes;
  plSharedPtr<const plGoreAnatomy> m_pAnatomy;
  plDynamicArray<LimbCut> m_LimbCuts;
  plUInt32 m_uiMainMesh = 0;

  Plasma::JobHandle m_Job;
  plAtomicInteger32 m_iResult; ///< set by the worker: 1 for success, -1 for failure
};

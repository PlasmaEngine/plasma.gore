#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Character/GoreCharacterData.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <JoltPlugin/Utilities/JoltSkeletonFitter.h>
#include <RendererCore/AnimationSystem/SkeletonResource.h>

namespace
{
  /// Below this score a cut gives one closed outline, see plGoreBody::CutPlace.
  constexpr float s_fGoreCleanScore = 100.0f;

  plDynamicArray<plSharedPtr<plGoreCharacterData>>& GetGoreCharacters()
  {
    static plDynamicArray<plSharedPtr<plGoreCharacterData>> s_Characters;
    return s_Characters;
  }

  /// The joints of the skeleton in its rest pose. Parents come before their children.
  void ComputeGoreRestPose(const plSkeleton& skeleton, plDynamicArray<plMat4>& out_pose)
  {
    out_pose.SetCount(skeleton.GetJointCount());
    for (plUInt16 j = 0; j < skeleton.GetJointCount(); ++j)
    {
      const plSkeletonJoint& joint = skeleton.GetJointByIndex(j);
      const plMat4 mLocal = joint.GetRestPoseLocalTransform().GetAsMat4();
      out_pose[j] = joint.IsRootJoint() ? mLocal : out_pose[joint.GetParentIndex()] * mLocal;
    }
  }

  void ReadGoreIndices(const plMeshBufferResourceDescriptor& buffer, plDynamicArray<plUInt32>& out_indices)
  {
    const plArrayPtr<const plUInt8> data = buffer.GetIndexBufferData();

    if (buffer.Uses32BitIndices())
    {
      out_indices.SetCountUninitialized(data.GetCount() / sizeof(plUInt32));
      plMemoryUtils::RawByteCopy(out_indices.GetData(), data.GetPtr(), out_indices.GetCount() * sizeof(plUInt32));
      return;
    }

    const plUInt16* pIndices = reinterpret_cast<const plUInt16*>(data.GetPtr());
    out_indices.SetCountUninitialized(data.GetCount() / sizeof(plUInt16));
    for (plUInt32 i = 0; i < out_indices.GetCount(); ++i)
      out_indices[i] = pIndices[i];
  }
} // namespace

plSharedPtr<plGoreCharacterData> plGoreCharacterData::Get(plArrayPtr<const MeshFile> meshes, const plSkeletonResourceHandle& hSkeleton)
{
  if (meshes.IsEmpty() || !hSkeleton.IsValid())
    return nullptr;

  auto IsSame = [&](const plGoreCharacterData& data)
  {
    if (data.m_hSkeleton != hSkeleton || data.m_Meshes.GetCount() != meshes.GetCount())
      return false;

    for (plUInt32 i = 0; i < meshes.GetCount(); ++i)
    {
      if (data.m_Meshes[i].m_hMesh != meshes[i].m_hMesh || data.m_Meshes[i].m_uiFullDetail != meshes[i].m_uiFullDetail)
        return false;
    }
    return true;
  };

  auto& characters = GetGoreCharacters();
  for (plUInt32 i = characters.GetCount(); i-- > 0;)
  {
    if (!IsSame(*characters[i]))
      continue;

    if (!characters[i]->IsOutdated())
      return characters[i];

    characters.RemoveAtAndSwap(i);
  }

  plSharedPtr<plGoreCharacterData> pData = PL_DEFAULT_NEW(plGoreCharacterData);
  pData->m_hSkeleton = hSkeleton;
  pData->m_Meshes.SetCount(meshes.GetCount());
  pData->m_CpuMeshes.SetCount(meshes.GetCount());

  plResourceManager::PreloadResource(hSkeleton);
  for (plUInt32 i = 0; i < meshes.GetCount(); ++i)
  {
    pData->m_Meshes[i].m_hMesh = meshes[i].m_hMesh;
    pData->m_Meshes[i].m_uiFullDetail = meshes[i].m_uiFullDetail;
    pData->m_CpuMeshes[i] = plResourceManager::LoadResource<plCpuMeshResource>(meshes[i].m_hMesh.GetResourceID());
    plResourceManager::PreloadResource(pData->m_CpuMeshes[i]);
  }

  characters.PushBack(pData);
  return pData;
}

plGoreCharacterData::State plGoreCharacterData::Update()
{
  m_LastUsed = plTime::Now();

  if (m_State == State::Loading)
  {
    m_State = CheckFiles();

    if (m_State == State::Preparing)
    {
      plSharedPtr<plGoreCharacterData> pThis(this, plFoundation::GetDefaultAllocator());
      m_Job = Plasma::JobSystem::DispatchTracked(
        [pThis]()
        { pThis->m_iResult = pThis->Prepare() ? 1 : -1; },
        Plasma::JobLane::Background, Plasma::JobFlags::None, "Gore Prepare");
    }
  }

  if (m_State == State::Preparing && m_iResult != 0 && m_Job.IsFinished())
  {
    m_State = m_iResult > 0 ? State::Ready : State::Failed;
    m_Job.Reset();
    m_CpuMeshes.Clear();
    m_CpuMeshes.Compact();
  }

  return m_State;
}

plGoreCharacterData::State plGoreCharacterData::CheckFiles()
{
  {
    plResourceLock<plSkeletonResource> pSkeleton(m_hSkeleton, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    if (pSkeleton.GetAcquireResult() == plResourceAcquireResult::None)
      return State::Failed;
    if (pSkeleton.GetAcquireResult() != plResourceAcquireResult::Final)
      return State::Loading;
  }

  for (plUInt32 i = 0; i < m_Meshes.GetCount(); ++i)
  {
    plResourceLock<plCpuMeshResource> pCpuMesh(m_CpuMeshes[i], plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    plResourceLock<plMeshResource> pMesh(m_Meshes[i].m_hMesh, plResourceAcquireMode::AllowLoadingFallback_NeverFail);

    if (pCpuMesh.GetAcquireResult() == plResourceAcquireResult::None)
    {
      plLog::Warning("Gore: the mesh '{}' has no file to read its triangles from, so characters that use it can't be cut.", m_Meshes[i].m_hMesh.GetResourceIdOrDescription());
      return State::Failed;
    }

    if (pCpuMesh.GetAcquireResult() != plResourceAcquireResult::Final || pMesh.GetAcquireResult() != plResourceAcquireResult::Final)
      return State::Loading;

    m_Meshes[i].m_uiAssetHash = pMesh->GetAssetHash();
  }

  return State::Preparing;
}

bool plGoreCharacterData::IsOutdated() const
{
  if (m_State != State::Ready)
    return false;

  for (const plGoreMeshData& mesh : m_Meshes)
  {
    plResourceLock<plMeshResource> pMesh(mesh.m_hMesh, plResourceAcquireMode::PointerOnly);
    if (pMesh->GetLoadingState() == plResourceState::Loaded && pMesh->GetAssetHash() != mesh.m_uiAssetHash)
      return true;
  }
  return false;
}

void plGoreCharacterData::FreeUnused(plTime unusedFor)
{
  const plTime tNow = plTime::Now();

  auto& characters = GetGoreCharacters();
  for (plUInt32 i = characters.GetCount(); i-- > 0;)
  {
    if (characters[i]->GetRefCount() == 1 && tNow - characters[i]->m_LastUsed > unusedFor)
      characters.RemoveAtAndSwap(i);
  }
}

void plGoreCharacterData::FreeAll()
{
  auto& characters = GetGoreCharacters();
  for (auto& pCharacter : characters)
    pCharacter->m_Job.Wait();

  characters.Clear();
  characters.Compact();
}

bool plGoreCharacterData::Prepare()
{
  PL_PROFILE_SCOPE("Gore Prepare");

  plResourceLock<plSkeletonResource> pSkeleton(m_hSkeleton, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
  if (pSkeleton.GetAcquireResult() != plResourceAcquireResult::Final)
    return false;

  const plSkeleton& skeleton = pSkeleton->GetDescriptor().m_Skeleton;
  if (skeleton.GetJointCount() == 0)
    return false;

  plDynamicArray<plMat4> restPose;
  ComputeGoreRestPose(skeleton, restPose);

  plDynamicArray<float> vertexShare;
  vertexShare.SetCount(skeleton.GetJointCount(), 0.0f);

  plDynamicArray<plGoreBody::Source> sources;
  sources.SetCount(m_Meshes.GetCount());

  for (plUInt32 i = 0; i < m_Meshes.GetCount(); ++i)
  {
    if (!PrepareMesh(i, skeleton, restPose, vertexShare, sources[i]))
      return false;

    if (!IsCoarse(i) && sources[i].m_Positions.GetCount() > sources[m_uiMainMesh].m_Positions.GetCount())
      m_uiMainMesh = i;
  }

  float fTotalShare = 0.0f;
  for (float fShare : vertexShare)
    fTotalShare += fShare;
  if (fTotalShare <= 0.0f)
    return false;
  for (float& fShare : vertexShare)
    fShare /= fTotalShare;

  // one anatomy for all meshes, so a cut through the arm means the same limb in the body and in the shirt
  {
    plDynamicArray<plGoreAnatomy::Joint> joints;
    joints.SetCount(skeleton.GetJointCount());
    for (plUInt16 j = 0; j < skeleton.GetJointCount(); ++j)
    {
      joints[j].m_sName = skeleton.GetJointByIndex(j).GetName();
      joints[j].m_uiParent = skeleton.GetJointByIndex(j).GetParentIndex();
    }

    plSharedPtr<plGoreAnatomy> pAnatomy = PL_DEFAULT_NEW(plGoreAnatomy);
    pAnatomy->Build(joints, sources[m_uiMainMesh].m_JointPositions, vertexShare);
    m_pAnatomy = pAnatomy;
  }

  for (plUInt32 i = 0; i < m_Meshes.GetCount(); ++i)
  {
    m_Meshes[i].m_pBody = PL_DEFAULT_NEW(plGoreBody);
    m_Meshes[i].m_pBody->Build(std::move(sources[i]), m_pAnatomy);
  }

  ChooseLimbCuts();

  m_hPhysicsSkeleton = plJoltSkeletonFitter::GetOrCreateFittedSkeleton(m_Meshes[m_uiMainMesh].m_hMesh, m_hSkeleton);
  return true;
}

bool plGoreCharacterData::PrepareMesh(plUInt32 uiMesh, const plSkeleton& skeleton, plArrayPtr<const plMat4> restPose, plArrayPtr<float> inout_vertexShare, plGoreBody::Source& out_source)
{
  plGoreMeshData& mesh = m_Meshes[uiMesh];

  plResourceLock<plCpuMeshResource> pCpuMesh(m_CpuMeshes[uiMesh], plResourceAcquireMode::AllowLoadingFallback_NeverFail);
  if (pCpuMesh.GetAcquireResult() != plResourceAcquireResult::Final)
    return false;

  const plMeshResourceDescriptor& descriptor = pCpuMesh->GetDescriptor();
  const plMeshBufferResourceDescriptor& buffer = descriptor.MeshBufferDesc();
  const plMeshVertexStreamConfig& streams = buffer.GetVertexStreamConfig();

  if (!streams.HasPosition() || !streams.HasNormal() || !streams.HasSkinningData() || !buffer.HasIndexBuffer() || buffer.GetTopology() != plGALPrimitiveTopology::Triangles)
  {
    plLog::Warning("Gore: the mesh '{}' has no skinned triangles and can't be cut.", mesh.m_hMesh.GetResourceIdOrDescription());
    return false;
  }

  // the asset
  mesh.m_Vertices = buffer;
  mesh.m_Vertices.GetIndexBufferData().Clear();
  mesh.m_Vertices.GetIndexBufferData().Compact();
  if (const plMeshDeformationData* pDeformation = descriptor.GetDeformationData())
    mesh.m_Deformation = *pDeformation;
  mesh.m_SubMeshes = descriptor.GetSubMeshes();
  for (const plMeshResourceDescriptor::Material& material : descriptor.GetMaterials())
    mesh.m_Materials.PushBack(material.m_sPath);
  mesh.m_Bones = descriptor.m_Bones;
  mesh.m_hDefaultSkeleton = descriptor.m_hDefaultSkeleton;
  mesh.m_fMaxBoneVertexOffset = descriptor.m_fMaxBoneVertexOffset;
  mesh.m_Bounds = descriptor.GetBounds();

  // where the joints are in the mesh
  const plUInt32 uiJoints = skeleton.GetJointCount();
  mesh.m_JointToBone.SetCount(uiJoints, plGoreMeshData::NoBone);
  mesh.m_JointToMesh.SetCount(uiJoints, plMat4::MakeIdentity());
  mesh.m_MeshToJoint.SetCount(uiJoints, plMat4::MakeIdentity());

  for (auto it : mesh.m_Bones)
    mesh.m_uiBoneCount = plMath::Max<plUInt32>(mesh.m_uiBoneCount, it.Value().m_uiBoneIndex + 1u);
  out_source.m_BoneToJoint.SetCount(mesh.m_uiBoneCount, plGoreMeshData::NoBone);

  plUInt32 uiKnownJoint = plInvalidIndex;
  for (auto it : mesh.m_Bones)
  {
    const plUInt16 uiJoint = skeleton.FindJointByName(it.Key());
    if (uiJoint == plInvalidJointIndex)
      continue;

    mesh.m_JointToBone[uiJoint] = it.Value().m_uiBoneIndex;
    mesh.m_MeshToJoint[uiJoint] = it.Value().m_GlobalInverseRestPoseMatrix;
    mesh.m_JointToMesh[uiJoint] = it.Value().m_GlobalInverseRestPoseMatrix.GetInverse();
    out_source.m_BoneToJoint[it.Value().m_uiBoneIndex] = uiJoint;
    uiKnownJoint = plMath::Min<plUInt32>(uiKnownJoint, uiJoint);
  }

  if (uiKnownJoint == plInvalidIndex)
  {
    plLog::Warning("Gore: the bones of the mesh '{}' are not in the character's skeleton, so it can't be cut.", mesh.m_hMesh.GetResourceIdOrDescription());
    return false;
  }

  // joints this mesh doesn't use sit relative to the ones it does as they do in the rest pose
  const plMat4 mRestToMesh = mesh.m_JointToMesh[uiKnownJoint] * restPose[uiKnownJoint].GetInverse();
  for (plUInt32 j = 0; j < uiJoints; ++j)
  {
    if (mesh.m_JointToBone[j] != plGoreMeshData::NoBone)
      continue;

    const plUInt16 uiParent = skeleton.GetJointByIndex(static_cast<plUInt16>(j)).GetParentIndex();
    mesh.m_JointToMesh[j] = uiParent != plInvalidJointIndex ? mesh.m_JointToMesh[uiParent] * restPose[uiParent].GetInverse() * restPose[j] : mRestToMesh * restPose[j];
    mesh.m_MeshToJoint[j] = mesh.m_JointToMesh[j].GetInverse();
  }

  // what the cutter needs
  const plUInt32 uiVertices = buffer.GetVertexCount();
  out_source.m_Positions = buffer.GetPositionData();
  out_source.m_Normals.SetCountUninitialized(uiVertices);
  out_source.m_Bones.SetCountUninitialized(uiVertices * 4);
  out_source.m_Weights.SetCountUninitialized(uiVertices * 4);

  for (plUInt32 v = 0; v < uiVertices; ++v)
  {
    out_source.m_Normals[v] = buffer.GetNormal(v);

    const plVec4U16 bones = buffer.GetBoneIndices(v);
    const plVec4 weights = buffer.GetBoneWeights(v);
    for (plUInt32 k = 0; k < 4; ++k)
    {
      const plUInt16 uiBone = bones.GetData()[k];
      const float fWeight = uiBone < mesh.m_uiBoneCount ? weights.GetData()[k] : 0.0f;

      out_source.m_Bones[v * 4 + k] = uiBone < mesh.m_uiBoneCount ? uiBone : plUInt16(0);
      out_source.m_Weights[v * 4 + k] = fWeight;

      const plUInt16 uiJoint = fWeight > 0.0f && !IsCoarse(uiMesh) ? out_source.m_BoneToJoint[uiBone] : plGoreMeshData::NoBone;
      if (uiJoint != plGoreMeshData::NoBone)
        inout_vertexShare[uiJoint] += fWeight;
    }
  }

  ReadGoreIndices(buffer, out_source.m_Indices);

  out_source.m_SubMeshes.SetCount(out_source.m_Indices.GetCount() / 3, 0);
  for (plUInt32 s = 0; s < mesh.m_SubMeshes.GetCount(); ++s)
  {
    const auto& subMesh = mesh.m_SubMeshes[s];
    const plUInt32 uiEnd = plMath::Min(subMesh.m_uiFirstPrimitive + subMesh.m_uiPrimitiveCount, out_source.m_SubMeshes.GetCount());
    for (plUInt32 t = subMesh.m_uiFirstPrimitive; t < uiEnd; ++t)
      out_source.m_SubMeshes[t] = static_cast<plUInt16>(s);
  }

  // cloth is moved by its simulation, which knows only the vertices of the asset
  for (const plMeshResourceDescriptor::ClothSubMeshData& cloth : descriptor.GetClothSubMeshes())
  {
    if (cloth.m_bIsProxy || cloth.m_uiSubMeshIndex >= mesh.m_SubMeshes.GetCount())
      continue;

    out_source.m_WholeSubMeshes.SetCount(mesh.m_SubMeshes.GetCount(), false);
    out_source.m_WholeSubMeshes[cloth.m_uiSubMeshIndex] = true;
  }

  out_source.m_JointPositions.SetCountUninitialized(uiJoints);
  for (plUInt32 j = 0; j < uiJoints; ++j)
    out_source.m_JointPositions[j] = mesh.m_JointToMesh[j].GetTranslationVector();

  return true;
}

void plGoreCharacterData::ChooseLimbCuts()
{
  const plUInt32 uiLimbs = m_pAnatomy->GetLimbs().GetCount();
  m_LimbCuts.SetCount(uiLimbs);

  for (plUInt32 uiLimb = 0; uiLimb < uiLimbs; ++uiLimb)
  {
    LimbCut& cut = m_LimbCuts[uiLimb];

    float fWidest = 0.0f;
    for (plUInt32 i = 0; i < m_Meshes.GetCount(); ++i)
    {
      const plGoreBody::CutPlace& place = m_Meshes[i].m_pBody->GetCutPlace(uiLimb);
      if (place.m_bCovered && !IsCoarse(i))
        fWidest = plMath::Max(fWidest, place.m_fRadius);
    }

    // the innermost mesh is the body; something much thinner is a strap or a bracelet
    float fInnermost = plMath::MaxValue<float>();
    for (plUInt32 i = 0; i < m_Meshes.GetCount(); ++i)
    {
      const plGoreBody::CutPlace& place = m_Meshes[i].m_pBody->GetCutPlace(uiLimb);
      if (IsCoarse(i) || !place.m_bCovered || place.m_fRadius < fWidest * 0.35f || place.m_fRadius >= fInnermost)
        continue;

      fInnermost = place.m_fRadius;
      cut.m_uiFleshMesh = static_cast<plUInt16>(i);
      cut.m_fPosition = place.m_fPosition;
      cut.m_fRadius = place.m_fRadius;
      cut.m_bClean = place.m_fScore < s_fGoreCleanScore;
    }
  }
}

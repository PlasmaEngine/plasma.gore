#include <GoreTest/GoreTestPCH.h>

#include <Core/Messages/EventMessage.h>
#include <Core/ResourceManager/ResourceManager.h>
#include <Core/World/World.h>
#include <Core/WorldSerializer/WorldReader.h>
#include <Core/WorldSerializer/WorldWriter.h>
#include <Foundation/Configuration/Startup.h>
#include <Foundation/IO/FileSystem/DataDirTypeFolder.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/FileSystem/FileWriter.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/IO/OSFile.h>
#include <Foundation/Memory/FrameAllocator.h>
#include <Foundation/Serialization/AbstractObjectGraph.h>
#include <Foundation/Serialization/BinarySerializer.h>
#include <Foundation/Serialization/RttiConverter.h>
#include <Foundation/System/EnvironmentVariableUtils.h>
#include <Foundation/Threading/ThreadUtils.h>
#include <Foundation/Time/Stopwatch.h>
#include <Foundation/Utilities/AssetFileHeader.h>
#include <GameEngine/Animation/Skeletal/AnimatedMeshComponent.h>
#include <GameEngine/Animation/Skeletal/JointAttachmentComponent.h>
#include <GameEngine/Animation/Skeletal/LodAnimatedMeshComponent.h>
#include <GameEngine/Messages/DamageMessage.h>
#include <GorePlugin/Character/GoreMeshBuilder.h>
#include <GorePlugin/Components/GoreComponent.h>
#include <GorePlugin/Components/GoreSurfaceComponent.h>
#include <GorePlugin/World/GoreWorldModule.h>
#include <GoreTest/GoreTestCheck.h>
#include <GoreTest/TestCharacter.h>
#include <JoltPlugin/JoltPluginPCH.h>

#include <JoltPlugin/Actors/JoltQueryShapeActorComponent.h>
#include <JoltPlugin/Components/JoltHitboxComponent.h>
#include <JoltPlugin/Components/JoltRagdollComponent.h>
#include <JoltPlugin/System/JoltWorldModule.h>
#include <RendererCore/AnimationSystem/SkeletonBuilder.h>
#include <RendererCore/AnimationSystem/SkeletonResource.h>
#include <RendererCore/Hair/HairComponent.h>
#include <RendererCore/Material/MaterialResource.h>
#include <RendererCore/Meshes/CpuMeshResource.h>
#include <RendererCore/Meshes/InstancedMeshComponent.h>
#include <RendererCore/Meshes/MeshComponent.h>
#include <RendererCore/Meshes/MeshResource.h>
#include <RendererCore/RenderWorld/RenderWorld.h>
#include <RendererCore/ShaderCompiler/ShaderManager.h>
#include <RendererFoundation/Device/Device.h>
#include <RendererFoundation/Device/DeviceFactory.h>

//////////////////////////////////////////////////////////////////////////

using plTestHealthComponentManager = plComponentManager<class plTestHealthComponent>;

/// The health of a game: takes damage, dies, and turns on the ragdoll.
class plTestHealthComponent : public plComponent
{
  PL_DECLARE_COMPONENT_TYPE(plTestHealthComponent, plComponent, plTestHealthComponentManager);

public:
  double m_fHealth = 1000.0;
  double m_fDamage = 0.0;
  plUInt32 m_uiMessages = 0;
  plDynamicArray<plString> m_LostLimbs;
  plGameObjectHandle m_hLooseLimb;
  plUInt32 m_uiRestored = 0;
  plDelegate<void()> m_OnLimbLost; ///< what else the game does then

private:
  void OnMsgDamage(plMsgDamage& ref_msg)
  {
    ++m_uiMessages;
    m_fDamage += ref_msg.m_fDamage;
    m_fHealth -= ref_msg.m_fDamage;
  }

  void OnMsgGoreLimbLost(plMsgGoreLimbLost& ref_msg)
  {
    m_LostLimbs.PushBack(ref_msg.m_sJoint);
    m_hLooseLimb = ref_msg.m_hLooseLimb;
    if (m_OnLimbLost.IsValid())
      m_OnLimbLost();
  }

  void OnMsgGoreLimbsRestored(plMsgGoreLimbsRestored& ref_msg) { ++m_uiRestored; }
};

// clang-format off
PL_BEGIN_COMPONENT_TYPE(plTestHealthComponent, 1, plComponentMode::Static)
{
  PL_BEGIN_MESSAGEHANDLERS
  {
    PL_MESSAGE_HANDLER(plMsgDamage, OnMsgDamage),
    PL_MESSAGE_HANDLER(plMsgGoreLimbLost, OnMsgGoreLimbLost),
    PL_MESSAGE_HANDLER(plMsgGoreLimbsRestored, OnMsgGoreLimbsRestored),
  }
  PL_END_MESSAGEHANDLERS;
}
PL_END_COMPONENT_TYPE;
// clang-format on

//////////////////////////////////////////////////////////////////////////

namespace
{
  /// The engine up to the renderer, on a device that draws nothing.
  class NullRenderer
  {
  public:
    plResult Start()
    {
      const plString sSdk = plEnvironmentVariableUtils::GetValueString("PLASMA_SDK_ROOT");
      if (!sSdk.IsEmpty())
        plFileSystem::SetSdkRootDirectory(sSdk);

      plFileSystem::RegisterDataDirectoryFactory(plDataDirectory::FolderType::Factory);
      plFileSystem::AddDataDirectory(">sdk/Data/Base", "GoreTest").IgnoreResult();

      const plString sTemp = plOSFile::GetTempDataFolder("GoreTest");
      plOSFile::CreateDirectoryStructure(sTemp).IgnoreResult();
      PL_SUCCEED_OR_RETURN(plFileSystem::AddDataDirectory(sTemp, "GoreTest", "goretest", plDataDirUsage::AllowWrites));

      const char* szShaderModel = "";
      const char* szShaderCompiler = "";
      plGALDeviceFactory::GetShaderModelAndCompiler("Null", szShaderModel, szShaderCompiler);
      plShaderManager::Configure(szShaderModel, false);

      m_pDevice = plGALDeviceFactory::CreateDevice("Null", plFoundation::GetDefaultAllocator(), plGALDeviceCreationDescription());
      if (m_pDevice == nullptr)
        return PL_FAILURE;

      PL_SUCCEED_OR_RETURN(m_pDevice->Init());
      plGALDevice::SetDefaultDevice(m_pDevice);

      plStartup::StartupHighLevelSystems();
      return PL_SUCCESS;
    }

    ~NullRenderer()
    {
      if (m_pDevice == nullptr)
        return;

      plStartup::ShutdownHighLevelSystems();
      plResourceManager::FreeAllUnusedResources();

      m_pDevice->Shutdown().IgnoreResult();
      PL_DEFAULT_DELETE(m_pDevice);
      plFileSystem::RemoveDataDirectoryGroup("GoreTest");
    }

    plGALDevice* m_pDevice = nullptr;
  };

  /// The files of one character, all made in memory but the profile.
  struct Assets
  {
    plMeshResourceHandle m_hMesh;
    plMeshResourceHandle m_hCoarseMesh; ///< the same body with fewer triangles
    plMeshResourceHandle m_hShirt;
    plSkeletonResourceHandle m_hSkeleton;
    plMaterialResourceHandle m_hFlesh;
    plGoreProfileResourceHandle m_hProfile;
    plHybridArray<plCpuMeshResourceHandle, 4> m_CpuMeshes; ///< what gore reads its triangles from
  };

  plUInt32 CountTriangles(const plMeshResourceHandle& hMesh)
  {
    plResourceLock<plMeshResource> pMesh(hMesh, plResourceAcquireMode::BlockTillLoaded);
    plUInt32 uiCount = 0;
    for (const auto& subMesh : pMesh->GetSubMeshes())
      uiCount += subMesh.m_uiPrimitiveCount;
    return uiCount;
  }

  void MakeMesh(const plGoreBody::Source& source, const TestCharacter& character, plUInt16 uiSubMesh, const plSkeletonResourceHandle& hSkeleton, plMeshResourceDescriptor& out_desc)
  {
    const plUInt32 uiVertices = source.m_Positions.GetCount();

    plDynamicArray<plUInt32> indices;
    for (plUInt32 t = 0; t < source.m_SubMeshes.GetCount(); ++t)
    {
      for (plUInt32 k = 0; k < 3 && source.m_SubMeshes[t] == uiSubMesh; ++k)
        indices.PushBack(source.m_Indices[t * 3 + k]);
    }

    plMeshBufferResourceDescriptor& buffer = out_desc.MeshBufferDesc();
    buffer.AddCommonStreams();
    buffer.AddStream(plMeshVertexStreamType::SkinningData);
    buffer.AllocateStreams(uiVertices, plGALPrimitiveTopology::Triangles, indices.GetCount() / 3, true);

    for (plUInt32 v = 0; v < uiVertices; ++v)
    {
      buffer.SetPosition(v, source.m_Positions[v]);
      buffer.SetNormal(v, source.m_Normals[v]);
      buffer.SetTangent(v, plVec4(source.m_Normals[v].GetOrthogonalVector().GetNormalized(), 1.0f));
      buffer.SetTexCoord0(v, plVec2(source.m_Positions[v].y, source.m_Positions[v].z));

      const plUInt16* pBones = &source.m_Bones[v * 4];
      const float* pWeights = &source.m_Weights[v * 4];
      buffer.SetBoneIndices(v, plVec4U16(pBones[0], pBones[1], pBones[2], pBones[3]));
      buffer.SetBoneWeights(v, plVec4(pWeights[0], pWeights[1], pWeights[2], pWeights[3]));
    }

    for (plUInt32 t = 0; t < indices.GetCount() / 3; ++t)
      buffer.SetTriangleIndices(t, indices[t * 3], indices[t * 3 + 1], indices[t * 3 + 2]);

    for (plUInt32 j = 0; j < character.m_JointNames.GetCount(); ++j)
    {
      plMeshResourceDescriptor::BoneData bone;
      bone.m_uiBoneIndex = static_cast<plUInt16>(j);
      bone.m_GlobalInverseRestPoseMatrix = plMat4::MakeTranslation(-source.m_JointPositions[j]);

      plHashedString sName;
      sName.Assign(character.m_JointNames[j]);
      out_desc.m_Bones.Insert(sName, bone);
    }

    out_desc.m_hDefaultSkeleton = hSkeleton;
    out_desc.AddSubMesh(indices.GetCount() / 3, 0, 0);
    out_desc.SetMaterial(0, "");
    out_desc.ComputeBounds();
    out_desc.m_fMaxBoneVertexOffset = 0.3f;
  }

  /// The renderer's mesh and the one gore reads its triangles from have the same id, as if both came from one file.
  plMeshResourceHandle CreateMesh(Assets& ref_assets, plStringView sName, const TestCharacter& character, plUInt16 uiSubMesh)
  {
    const plSkeletonResourceHandle hSkeleton = ref_assets.m_hSkeleton;

    plMeshResourceDescriptor cpuMesh;
    MakeMesh(character.m_Source, character, uiSubMesh, hSkeleton, cpuMesh);
    ref_assets.m_CpuMeshes.PushBack(plResourceManager::CreateResource<plCpuMeshResource>(sName, std::move(cpuMesh), sName));

    plMeshResourceDescriptor mesh;
    MakeMesh(character.m_Source, character, uiSubMesh, hSkeleton, mesh);
    return plResourceManager::CreateResource<plMeshResource>(sName, std::move(mesh), sName);
  }

  /// The same character as some importers store it: upside down in its files, and turned back by the root transform.
  void Mirror(TestCharacter& ref_character)
  {
    for (plVec3& v : ref_character.m_Source.m_Positions)
      v.z = -v.z;
    for (plVec3& v : ref_character.m_Source.m_Normals)
      v.z = -v.z;
    for (plVec3& v : ref_character.m_Source.m_JointPositions)
      v.z = -v.z;
  }

  plSkeletonResourceHandle CreateSkeleton(const TestCharacter& character, bool bMirrored = false)
  {
    plSkeletonBuilder builder;
    const plArrayPtr<const plGoreAnatomy::Joint> joints = character.m_pAnatomy->GetJoints();

    for (plUInt32 j = 0; j < joints.GetCount(); ++j)
    {
      const bool bRoot = joints[j].m_uiParent == plGoreLimb::NoJoint;
      const plVec3 vParent = bRoot ? plVec3::MakeZero() : character.m_Source.m_JointPositions[joints[j].m_uiParent];
      builder.AddJoint(character.m_JointNames[j], plTransform(character.m_Source.m_JointPositions[j] - vParent), bRoot ? plInvalidJointIndex : joints[j].m_uiParent);
    }

    plSkeletonResourceDescriptor desc;
    builder.BuildSkeleton(desc.m_Skeleton);
    desc.m_Skeleton.m_BoneDirection = plBasisAxis::PositiveX;
    if (bMirrored)
      desc.m_RootTransform.m_vScale.Set(1, 1, -1);

    const plStringView sName = bMirrored ? "GoreTestMirroredSkeleton" : "GoreTestSkeleton";
    return plResourceManager::CreateResource<plSkeletonResource>(sName, std::move(desc), sName);
  }

  plGoreProfileResourceHandle CreateProfile(plStringView sFile, float fMistAmount = 0.0f, float fMistFullDistance = 2.0f)
  {
    plGoreProfile profile;
    profile.m_sFleshMaterial = "GoreTestFlesh";
    profile.m_fMistAmount = fMistAmount;
    profile.m_fMistFullDistance = fMistFullDistance;

    plAbstractObjectGraph graph;
    plRttiConverterContext context;
    plRttiConverterWriter writer(&graph, &context, true, true);
    context.RegisterObject(plUuid::MakeUuid(), plGetStaticRTTI<plGoreProfile>(), &profile);
    writer.AddObjectToGraph(&profile, "root");

    const plStringBuilder sPath(":goretest/", sFile);
    plFileWriter file;
    if (file.Open(sPath).Failed())
      return {};

    plAssetFileHeader header;
    header.Write(file).IgnoreResult();
    plAbstractGraphBinarySerializer::Write(file, &graph);
    file.Close();

    return plResourceManager::LoadResource<plGoreProfileResource>(sFile);
  }

  class Scene
  {
  public:
    explicit Scene(const Assets& assets)
      : m_Assets(assets)
    {
      plWorldDesc desc("GoreTest");
      desc.m_uiRandomNumberGeneratorSeed = 4711;
      m_pWorld = PL_DEFAULT_NEW(plWorld, desc);

      // the test is the only one that uses this world
      m_pWorld->GetWriteMarker().Lock();
      m_pWorld->SetWorldSimulationEnabled(true);
      m_pWorld->GetClock().SetFixedTimeStep(plTime::MakeFromSeconds(1.0 / 60.0));
      m_pWorld->GetOrCreateModule<plJoltWorldModule>();
    }

    ~Scene() { m_pWorld->GetWriteMarker().Unlock(); }

    void Step(plUInt32 uiFrames = 1)
    {
      for (plUInt32 i = 0; i < uiFrames; ++i)
      {
        plFrameAllocator::Swap();
        plResourceManager::PerFrameUpdate();

        PL_LOCK(m_pWorld->GetWriteMarker());
        m_pWorld->Update();

        // what the world wrote for the renderer is in frame memory until it is extracted, poses included
        plRenderWorld::ExtractMainViews();
        plGALDevice::GetDefaultDevice()->BeginFrame();
        plGALDevice::GetDefaultDevice()->EndFrame();
      }
    }

    /// Runs frames until the condition is true, but not longer than ten seconds.
    template <typename Condition>
    bool StepUntil(Condition condition)
    {
      const plTime tEnd = plTime::Now() + plTime::MakeFromSeconds(10);
      while (plTime::Now() < tEnd)
      {
        Step();
        if (condition())
          return true;
        plThreadUtils::Sleep(plTime::MakeFromMilliseconds(1));
      }
      return false;
    }

    /// Frames for everything that is on its way: a job, the swap, physics.
    void Settle()
    {
      for (plUInt32 i = 0; i < 40; ++i)
      {
        Step();
        plThreadUtils::Sleep(plTime::MakeFromMilliseconds(5));
      }
    }

    plWorld& GetWorld() { return *m_pWorld; }

    plUInt32 CountHitboxes()
    {
      const auto* pManager = m_pWorld->GetComponentManager<plJoltQueryShapeActorComponentManager>();
      return pManager != nullptr ? pManager->GetComponentCount() : 0;
    }

    const Assets& m_Assets;
    plUniquePtr<plWorld> m_pWorld;
  };

  /// A character as a game would build it: health and gore on the root, mesh, hitboxes and ragdoll below, a gun in the hand.
  class Actor
  {
  public:
    Actor(Scene& ref_scene, const plVec3& vPosition, bool bShirt = false, bool bHealthOnParent = false)
      : m_Scene(ref_scene)
    {
      plWorld& world = ref_scene.GetWorld();
      PL_LOCK(world.GetWriteMarker());

      plGameObjectDesc root;
      root.m_bDynamic = true;
      root.m_LocalPosition = vPosition;
      plGameObject* pRoot = nullptr;
      m_hRoot = world.CreateObject(root, pRoot);

      plGameObjectDesc child;
      child.m_bDynamic = true;

      plGameObject* pCharacter = pRoot;
      if (bHealthOnParent)
      {
        child.m_hParent = m_hRoot;
        world.CreateObject(child, pCharacter);
      }

      plTestHealthComponent* pHealth = nullptr;
      m_hHealth = plTestHealthComponent::CreateComponent(pRoot, pHealth);

      child.m_hParent = pCharacter->GetHandle();
      plGameObject* pBody = nullptr;
      m_hBody = world.CreateObject(child, pBody);

      plAnimatedMeshComponent* pMesh = nullptr;
      m_hMesh = plAnimatedMeshComponent::CreateComponent(pBody, pMesh);
      pMesh->SetMesh(ref_scene.m_Assets.m_hMesh);

      if (bShirt)
      {
        plGameObject* pShirtObject = nullptr;
        world.CreateObject(child, pShirtObject);
        plAnimatedMeshComponent* pShirt = nullptr;
        m_hShirt = plAnimatedMeshComponent::CreateComponent(pShirtObject, pShirt);
        pShirt->SetMesh(ref_scene.m_Assets.m_hShirt);
      }

      plJoltHitboxComponent* pHitboxes = nullptr;
      m_hHitboxes = plJoltHitboxComponent::CreateComponent(pBody, pHitboxes);

      child.m_hParent = m_hBody;
      child.m_LocalPosition = plVec3(0.04f, -0.64f, 0.88f);
      plGameObject* pGun = nullptr;
      m_hGun = world.CreateObject(child, pGun);
      plJointAttachmentComponent* pAttachment = nullptr;
      plJointAttachmentComponent::CreateComponent(pGun, pAttachment);
      pAttachment->SetJointName("hand_r");

      plGoreComponent* pGore = nullptr;
      m_hGore = plGoreComponent::CreateComponent(pCharacter, pGore);
      pGore->SetProfile(ref_scene.m_Assets.m_hProfile);
      pGore->m_bImportantCharacter = true;
    }

    template <typename T>
    T* Get(const plComponentHandle& hComponent) const
    {
      T* pComponent = nullptr;
      return m_Scene.GetWorld().TryGetComponent(hComponent, pComponent) ? pComponent : nullptr;
    }

    plGoreComponent* Gore() const { return Get<plGoreComponent>(m_hGore); }
    plTestHealthComponent* Health() const { return Get<plTestHealthComponent>(m_hHealth); }
    plAnimatedMeshComponent* Mesh() const { return Get<plAnimatedMeshComponent>(m_hMesh); }

    bool IsCut() const { return Mesh()->GetRenderMeshOverride().IsValid(); }

    /// Triangles that are drawn for the body, without skin and flesh around the cuts.
    plUInt32 GetTriangles(plAnimatedMeshComponent* pMesh) const { return CountTriangles(pMesh->GetRenderMesh()); }

    bool HasGun() const
    {
      plGameObject* pGun = nullptr;
      return m_Scene.GetWorld().TryGetObject(m_hGun, pGun) && pGun->IsActive() && pGun->GetParent() != nullptr && pGun->GetParent()->GetHandle() == m_hBody;
    }

    plUInt32 CountSurfaces() const
    {
      plHybridArray<plGoreSurfaceComponent*, 4> surfaces;
      Mesh()->GetOwner()->TryGetComponentsOfBaseType(surfaces);
      return surfaces.GetCount();
    }

    void Damage(const plVec3& vPosition, const plVec3& vDirection, double fDamage)
    {
      plMsgDamage msg;
      msg.m_fDamage = fDamage;
      msg.m_vGlobalPosition = Mesh()->GetOwner()->GetGlobalTransform().TransformPosition(vPosition);
      msg.m_vImpactDirection = vDirection;
      PL_LOCK(m_Scene.GetWorld().GetWriteMarker());
      Mesh()->GetOwner()->SendEventMessage(msg, nullptr);
    }

    void Cut(const plVec3& vPosition, const plVec3& vDirection, const plVec3& vBlade, float fWidth, float fLength, float fDepth)
    {
      PL_LOCK(m_Scene.GetWorld().GetWriteMarker());
      Gore()->Wound(Mesh()->GetOwner()->GetGlobalTransform().TransformPosition(vPosition), vDirection, vBlade, fWidth, fLength, fDepth);
    }

    void LoseLimb(plStringView sJoint)
    {
      PL_LOCK(m_Scene.GetWorld().GetWriteMarker());
      Gore()->LoseLimb(sJoint);
    }

    /// A shot from the front as a weapon reports it. fDamage only sets the size of the wound.
    void Shoot(const plVec3& vPosition, float fDamage, float fRange)
    {
      plMsgGoreHit msg;
      msg.m_vPosition = Mesh()->GetOwner()->GetGlobalTransform().TransformPosition(vPosition);
      msg.m_vDirection = plVec3(-1, 0, 0);
      msg.SetSizeFromDamage(fDamage);
      msg.m_fRange = fRange;
      PL_LOCK(m_Scene.GetWorld().GetWriteMarker());
      Mesh()->GetOwner()->SendEventMessage(msg, nullptr);
    }

    Scene& m_Scene;
    plGameObjectHandle m_hRoot;
    plGameObjectHandle m_hBody;
    plGameObjectHandle m_hGun;
    plComponentHandle m_hHealth;
    plComponentHandle m_hMesh;
    plComponentHandle m_hShirt;
    plComponentHandle m_hHitboxes;
    plComponentHandle m_hGore;
  };

  // places on the test character, which faces +x; the right side is at -y
  const plVec3 s_vChest(0.10f, 0.03f, 1.30f);
  const plVec3 s_vRightThigh(0.09f, -0.11f, 0.70f);

  void TestHitAndDamage(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3(3, -2, 1));

    Check(scene.StepUntil([&]()
            { return actor.Mesh()->GetSkinningTransforms().GetCount() > 0; }),
      "scene: the character has a pose");

    const plUInt32 uiWhole = actor.GetTriangles(actor.Mesh());
    Check(!actor.IsCut() && actor.CountSurfaces() == 0, "scene: an untouched character draws its own mesh only");

    plStopwatch watch;
    actor.Damage(s_vChest, plVec3(-1, 0, 0), 60);
    Check(scene.StepUntil([&]()
            { return actor.IsCut(); }),
      "scene: a hit makes a hole");
    Info("scene: ms from the hit to the hole", watch.GetRunningTotal().GetMilliseconds());

    Check(actor.Health()->m_uiMessages == 1 && actor.Health()->m_fDamage == 60.0, "scene: health below the gore component gets the damage once", actor.Health()->m_fDamage);
    Check(actor.GetTriangles(actor.Mesh()) < uiWhole, "scene: the hole is missing from the body", uiWhole - actor.GetTriangles(actor.Mesh()));
    Check(actor.CountSurfaces() == 2, "scene: skin and flesh are drawn around it", actor.CountSurfaces());

    {
      plResourceLock<plMeshResource> pBody(actor.Mesh()->GetRenderMesh(), plResourceAcquireMode::BlockTillLoaded);
      plResourceLock<plMeshBufferResource> pBuffer(pBody->GetMeshBuffer(), plResourceAcquireMode::BlockTillLoaded);
      plResourceLock<plMeshResource> pAsset(assets.m_hMesh, plResourceAcquireMode::BlockTillLoaded);
      Check(pBuffer->GetVertexSource() == pAsset->GetMeshBuffer(), "scene: the body keeps the vertices of the asset");
    }

    // a small one is painted
    const plUInt32 uiAfterHole = actor.GetTriangles(actor.Mesh());
    actor.Cut(plVec3(0.08f, -0.05f, 1.12f), plVec3(-1, 0, 0), plVec3::MakeZero(), 0.015f, 0.0f, 0.03f);
    scene.Settle();
    Check(actor.GetTriangles(actor.Mesh()) == uiAfterHole, "scene: a small wound leaves the triangles alone");
    Check(actor.Gore()->GetState().GetCount() > 0, "scene: the wounds are part of the state", actor.Gore()->GetState().GetCount());

    // far away from the body
    const plDataBuffer before = actor.Gore()->GetState();
    actor.Cut(plVec3(2.0f, 0, 1.0f), plVec3(1, 0, 0), plVec3::MakeZero(), 0.05f, 0.0f, 0.05f);
    scene.Settle();
    Check(actor.Gore()->GetState() == before, "scene: a miss leaves nothing");
  }

  void TestDamageBeforeReady(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3::MakeZero(), false, true);
    scene.Step(2);

    actor.Damage(s_vChest, plVec3(-1, 0, 0), 60);
    Check(actor.Health()->m_uiMessages == 1, "scene: health above the gore component gets the damage once", actor.Health()->m_uiMessages);
    Check(scene.StepUntil([&]()
            { return actor.IsCut(); }),
      "scene: a hit on a character that has just appeared is not lost");
  }

  void TestLostArm(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3(0, 0, 2));
    scene.Settle();

    const plUInt32 uiHitboxes = scene.CountHitboxes();
    Check(uiHitboxes > 8, "scene: hitboxes are fitted to a skeleton without shapes", uiHitboxes);

    actor.LoseLimb("lowerarm_r");
    Check(scene.StepUntil([&]()
            { return actor.Health()->m_LostLimbs.GetCount() == 1; }),
      "scene: an arm comes off");
    scene.Step(3);

    Check(actor.Gore()->HasLostLimb("hand_r") && !actor.Gore()->HasLostLimb("upperarm_r"), "scene: the hand is gone with the forearm, the upper arm stays");
    Check(actor.Health()->m_fHealth > 0.0 && !actor.Gore()->IsDead(), "scene: a character lives without an arm");
    Check(actor.CountSurfaces() == 2, "scene: the stump is drawn", actor.CountSurfaces());

    plGameObject* pLimb = nullptr;
    plGameObject* pGun = nullptr;
    PL_LOCK(scene.GetWorld().GetWriteMarker());
    Check(scene.GetWorld().TryGetObject(actor.Health()->m_hLooseLimb, pLimb), "scene: a loose limb is in the world");
    Check(scene.GetWorld().TryGetObject(actor.m_hGun, pGun) && pGun->GetParent() == pLimb, "scene: the gun falls with the hand");

    if (pLimb != nullptr)
    {
      const plVec3 vElbow(-0.02f, -0.385f, 1.195f + 2.0f);      Check((pLimb->GetGlobalPosition() - vElbow).GetLength() < 0.2f, "scene: the limb starts where the arm was", (pLimb->GetGlobalPosition() - vElbow).GetLength());
    }

    Check(scene.CountHitboxes() < uiHitboxes, "scene: hitboxes of the arm are gone", scene.CountHitboxes());
  }

  /// The joints of a lost limb still move along with the body. They must not hide those that are left.
  void TestNextToLostLimbs(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3(0, 0, 2));
    scene.Settle();

    actor.LoseLimb("upperarm_l");
    actor.LoseLimb("thigh_l");
    Check(scene.StepUntil([&]()
            { return actor.Health()->m_LostLimbs.GetCount() == 2; }),
      "scene: an arm and a leg come off");
    scene.Step(3);

    // thigh_l, calf_l, hand_l and foot_l were nearer to it than anything of the other leg
    {
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      actor.Gore()->LoseLimbAt(plVec3(0, 0.40f, 0.5f + 2.0f));
    }
    Check(scene.StepUntil([&]()
            { return actor.Health()->m_LostLimbs.GetCount() == 3; }),
      "scene: a hit where a lost limb was takes the nearest one that is left", actor.Health()->m_LostLimbs.GetCount());
    Check(actor.Gore()->HasLostLimb("foot_r") && !actor.Gore()->HasLostLimb("hand_r"), "scene: which is the other leg");
  }

  void TestLimbFalls(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3(0, 0, 2));

    plComponentHandle hHair;
    {
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      plHairComponent* pHair = nullptr;
      hHair = plHairComponent::CreateComponent(actor.Mesh()->GetOwner(), pHair);
    }
    scene.Settle();

    actor.LoseLimb("upperarm_l");
    scene.StepUntil([&]()
      { return !actor.Health()->m_hLooseLimb.IsInvalidated(); });

    plGameObject* pLimb = nullptr;
    if (!scene.GetWorld().TryGetObject(actor.Health()->m_hLooseLimb, pLimb))
    {
      Check(false, "scene: a loose limb is in the world");
      return;
    }

    const float fStart = pLimb->GetGlobalPosition().z;
    scene.Step(30);
    Check(scene.GetWorld().TryGetObject(actor.Health()->m_hLooseLimb, pLimb) && pLimb->GetGlobalPosition().z < fStart - 0.3f, "scene: the loose limb falls", fStart - pLimb->GetGlobalPosition().z);

    Check(actor.Get<plHairComponent>(hHair)->GetActiveFlag(), "scene: hair stays while the head does");

    actor.LoseLimb("neck_01");
    Check(scene.StepUntil([&]()
            { return actor.Health()->m_LostLimbs.GetCount() == 2; }),
      "scene: the head comes off");
    Check(actor.Health()->m_fHealth < 0.0, "scene: nobody lives without a head", actor.Health()->m_fHealth);
    Check(!actor.Get<plHairComponent>(hHair)->GetActiveFlag(), "scene: no hair floats where the head was");

    {
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      actor.Gore()->Reset();
    }
    Check(actor.Get<plHairComponent>(hHair)->GetActiveFlag(), "scene: the hair comes back with the head");
  }

  /// The size of what is drawn for a loose limb, along the world's axes.
  plVec3 GetDrawnSize(const plGameObject& limb)
  {
    plHybridArray<const plMeshComponent*, 4> meshes;
    limb.TryGetComponentsOfBaseType(meshes);

    plBoundingBox box = plBoundingBox::MakeInvalid();
    for (const plMeshComponent* pMesh : meshes)
    {
      plResourceLock<plMeshResource> pResource(pMesh->GetMesh(), plResourceAcquireMode::BlockTillLoaded);
      plBoundingBox part = pResource->GetBounds().GetBox();
      part.TransformFromOrigin(limb.GetGlobalTransform().GetAsMat4());
      box.ExpandToInclude(part);
    }
    return box.IsValid() ? box.GetExtents() : plVec3::MakeZero();
  }

  void TestMirroredCharacter(const Assets& assets, const Assets& mirroredAssets)
  {
    plVec3 vSize[2], vStart[2];
    for (plUInt32 i = 0; i < 2; ++i)
    {
      Scene scene(i == 0 ? assets : mirroredAssets);
      Actor actor(scene, plVec3(0, 0, 2));
      scene.Settle();

      actor.LoseLimb("lowerarm_r");
      scene.StepUntil([&]()
        { return !actor.Health()->m_hLooseLimb.IsInvalidated(); });

      plGameObject* pLimb = nullptr;
      if (!scene.GetWorld().TryGetObject(actor.Health()->m_hLooseLimb, pLimb))
      {
        Check(false, "scene: a mirrored character's limb is in the world", i);
        return;
      }

      vSize[i] = GetDrawnSize(*pLimb);
      vStart[i] = pLimb->GetGlobalPosition();
      Check(pLimb->GetGlobalTransform().IsValid(), "scene: the loose limb has a valid rotation", i);

      scene.Step(30);
      Check(scene.GetWorld().TryGetObject(actor.Health()->m_hLooseLimb, pLimb) && pLimb->GetGlobalPosition().z < vStart[i].z - 0.3f, "scene: a mirrored character's limb falls", i);
    }

    Check((vStart[0] - vStart[1]).GetLength() < 0.05f, "scene: a mirrored character loses its limb at the same place", (vStart[0] - vStart[1]).GetLength());
    Check((vSize[0] - vSize[1]).GetLength() < 0.03f, "scene: a mirrored character's limb has the same size", (vSize[0] - vSize[1]).GetLength());
  }

  /// Which way the triangles turn against their normals: 1 or -1, something between when they don't agree.
  float GetTriangleDirection(const plMeshResourceDescriptor& mesh)
  {
    const plMeshBufferResourceDescriptor& buffer = mesh.MeshBufferDesc();
    const plUInt32* pIndices = buffer.Uses32BitIndices() ? reinterpret_cast<const plUInt32*>(buffer.GetIndexBufferData().GetPtr()) : nullptr;
    const plUInt16* pShortIndices = reinterpret_cast<const plUInt16*>(buffer.GetIndexBufferData().GetPtr());
    auto GetIndex = [&](plUInt32 i) -> plUInt32
    { return pIndices != nullptr ? pIndices[i] : pShortIndices[i]; };

    float fSum = 0.0f, fAll = 0.0f;
    for (plUInt32 t = 0; t < buffer.GetPrimitiveCount(); ++t)
    {
      const plUInt32 a = GetIndex(t * 3), b = GetIndex(t * 3 + 1), c = GetIndex(t * 3 + 2);
      const plVec3 vTurn = (buffer.GetPosition(b) - buffer.GetPosition(a)).CrossRH(buffer.GetPosition(c) - buffer.GetPosition(a));
      const float fAgreement = vTurn.Dot(buffer.GetNormal(a) + buffer.GetNormal(b) + buffer.GetNormal(c));
      fSum += fAgreement;
      fAll += plMath::Abs(fAgreement);
    }
    return fAll > 0.0f ? fSum / fAll : 0.0f;
  }

  /// A loose limb is drawn without the mirrored root transform of its character, but still from the outside.
  void TestLooseTriangles(const TestCharacter& character)
  {
    plMeshResourceDescriptor asset;
    MakeMesh(character.m_Source, character, 0, {}, asset);

    plGoreMeshData data;
    data.m_pBody = character.m_pBody;
    data.m_Vertices = asset.MeshBufferDesc();
    data.m_SubMeshes = asset.GetSubMeshes();
    data.m_Materials.PushBack("");

    plGorePieceGeometry piece;
    for (plUInt32 t = 0; t < character.m_pBody->GetTriangleCount(); ++t)
    {
      if (character.m_pBody->GetSource().m_SubMeshes[t] == 0)
        piece.m_WholeTriangles.PushBack(t);
    }

    for (const float fMirror : {1.0f, -1.0f})
    {
      plDynamicArray<plMat4> bones;
      bones.SetCount(character.m_JointNames.GetCount(), plMat4::MakeScaling(plVec3(1, 1, fMirror)));

      plGoreFrozenPose pose;
      pose.m_Bones = bones;

      plMeshResourceDescriptor loose;
      Check(plGoreMeshBuilder::BuildLooseSkin(data, {}, piece, pose, loose), "scene: a loose mesh is built", fMirror);
      Check(plMath::Abs(GetTriangleDirection(loose) - GetTriangleDirection(asset)) < 0.05f, "scene: a loose mesh shows its outside", GetTriangleDirection(loose));
    }
  }

  void TestLevelsOfDetail(const Assets& assets)
  {
    Scene scene(assets);

    plComponentHandle hMesh, hGore;
    {
      plWorld& world = scene.GetWorld();
      PL_LOCK(world.GetWriteMarker());

      plGameObjectDesc desc;
      desc.m_bDynamic = true;
      plGameObject* pObject = nullptr;
      world.CreateObject(desc, pObject);

      plLodAnimatedMeshComponent* pMesh = nullptr;
      hMesh = plLodAnimatedMeshComponent::CreateComponent(pObject, pMesh);
      pMesh->SetLodMesh(0, assets.m_hMesh, 0.5f);
      pMesh->SetLodMesh(1, assets.m_hCoarseMesh, 0.1f);

      plGoreComponent* pGore = nullptr;
      hGore = plGoreComponent::CreateComponent(pObject, pGore);
      pGore->SetProfile(assets.m_hProfile);
      pGore->m_bImportantCharacter = true;
    }
    scene.Settle();

    plWorld& world = scene.GetWorld();
    PL_LOCK(world.GetWriteMarker());

    plLodAnimatedMeshComponent* pMesh = nullptr;
    plGoreComponent* pGore = nullptr;
    if (!world.TryGetComponent(hMesh, pMesh) || !world.TryGetComponent(hGore, pGore))
    {
      Check(false, "scene: a character with levels of detail is in the world");
      return;
    }

    pGore->Wound(s_vChest, plVec3(-1, 0, 0), plVec3::MakeZero(), 0.08f, 0.0f, 0.08f);
    pGore->LoseLimb("lowerarm_r");
    scene.Settle();

    const plMeshResourceHandle hFull = pMesh->GetRenderMeshOverride(0);
    const plMeshResourceHandle hCoarse = pMesh->GetRenderMeshOverride(1);
    Check(hFull.IsValid() && hCoarse.IsValid(), "scene: every level of detail is cut");
    if (hFull.IsValid() && hCoarse.IsValid())
    {
      const float fFull = static_cast<float>(CountTriangles(hFull)) / CountTriangles(assets.m_hMesh);
      const float fCoarse = static_cast<float>(CountTriangles(hCoarse)) / CountTriangles(assets.m_hCoarseMesh);
      Check(fCoarse < 1.0f && plMath::Abs(fFull - fCoarse) < 0.05f, "scene: the levels lose the same share of triangles", fFull - fCoarse);
    }

    plHybridArray<plGoreSurfaceComponent*, 4> surfaces;
    pMesh->GetOwner()->TryGetComponentsOfBaseType(surfaces);
    Check(surfaces.GetCount() == 4, "scene: each level has its own skin and flesh", surfaces.GetCount());

    plUInt32 uiLimbs = 0;
    for (auto it = world.GetObjects(); it.IsValid(); ++it)
      uiLimbs += it->GetName() == "LooseLimb" ? 1 : 0;
    Check(uiLimbs == 1, "scene: only the finest level drops a limb", uiLimbs);

    pGore->Reset();
    Check(!pMesh->GetRenderMeshOverride(0).IsValid() && !pMesh->GetRenderMeshOverride(1).IsValid(), "scene: every level of detail is whole again");
  }

  void TestSlashes(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3::MakeZero());
    scene.Settle();

    plUInt32 uiSlashes = 0;
    while (uiSlashes < 5 && actor.Health()->m_LostLimbs.IsEmpty())
    {
      actor.Cut(s_vRightThigh, plVec3(-1, 0, 0), plVec3(0, 1, 0.2f), 0.02f, 0.30f, 0.16f);
      scene.Settle();
      ++uiSlashes;
    }
    Check(!actor.Health()->m_LostLimbs.IsEmpty() && uiSlashes <= 3, "scene: deep slashes take a leg off", uiSlashes);
    Check(actor.Health()->m_fHealth < 0.0, "scene: losing a leg kills", actor.Health()->m_fHealth);
    Check(actor.Health()->m_uiMessages == 1, "scene: only the leg does damage, not the wounds", actor.Health()->m_uiMessages);
  }

  void TestStateAndReset(const Assets& assets)
  {
    Scene scene(assets);
    Actor first(scene, plVec3::MakeZero());
    Actor second(scene, plVec3(3, 0, 0));
    scene.Settle();
    const plUInt32 uiWhole = first.GetTriangles(first.Mesh());

    first.Damage(s_vChest, plVec3(-1, 0, 0), 80);
    first.LoseLimb("lowerarm_r");
    scene.Settle();

    const plDataBuffer state = first.Gore()->GetState();
    Check(state.GetCount() > 0 && state.GetCount() < 2048, "scene: bytes of the state", state.GetCount());

    // another player's machine
    second.Gore()->SetState(state);
    scene.Settle();
    Check(second.GetTriangles(second.Mesh()) == first.GetTriangles(first.Mesh()), "scene: the same state gives the same body", second.GetTriangles(second.Mesh()));
    Check(second.Gore()->GetState() == state, "scene: the state stays the same");
    Check(second.Health()->m_LostLimbs.GetCount() == 1 && !second.Health()->m_hLooseLimb.IsInvalidated(), "scene: a limb that was lost elsewhere falls here too");
    Check(second.Health()->m_uiMessages == 0, "scene: a copied wound does no damage");

    // somebody who joins later, or a loaded game
    Actor late(scene, plVec3(6, 0, 0));
    late.Gore()->SetState(state);
    scene.Settle();
    Check(late.GetTriangles(late.Mesh()) == first.GetTriangles(first.Mesh()), "scene: a character that appears with wounds looks the same");
    Check(late.Health()->m_hLooseLimb.IsInvalidated(), "scene: its limbs were lost long ago");
    Check(!late.HasGun(), "scene: no gun floats where its hand was");

    {
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      first.Gore()->Reset();
      late.Gore()->Reset();
    }
    scene.Settle();
    Check(!first.IsCut() && first.CountSurfaces() == 0 && first.GetTriangles(first.Mesh()) == uiWhole, "scene: a reset character is whole");
    Check(first.Gore()->GetState().IsEmpty() && !first.Gore()->HasLostLimb("hand_r"), "scene: and has no wounds");

    Check(first.HasGun() && late.HasGun(), "scene: both hold their gun again");
    Check(first.Health()->m_uiRestored == 1 && late.Health()->m_uiRestored == 0, "scene: the game hears about it if it heard about the loss", first.Health()->m_uiRestored);

    // the same from another machine
    second.Gore()->SetState(plDataBuffer());
    scene.Settle();
    Check(!second.IsCut() && second.HasGun() && second.Health()->m_uiRestored == 1, "scene: an empty state heals", second.Health()->m_uiRestored);
    second.Gore()->SetState(state);
    scene.Settle();

    plDataBuffer broken = state;
    broken.SetCount(broken.GetCount() / 2);
    second.Gore()->SetState(broken);
    Check(second.Gore()->GetState() == state, "scene: a broken state is ignored");
  }

  /// Characters with the same files share the preparation, but each has hitboxes of its own.
  void TestSecondCharacter(const Assets& assets)
  {
    Scene scene(assets);
    Actor first(scene, plVec3::MakeZero());
    scene.Settle();
    const plUInt32 uiHitboxes = scene.CountHitboxes();

    Actor second(scene, plVec3(3, 0, 0));
    scene.Settle();
    Check(uiHitboxes > 8 && scene.CountHitboxes() == 2 * uiHitboxes, "scene: the second character of a kind can be hit too", scene.CountHitboxes());
  }

  /// States that follow each other faster than a character can be cut.
  void TestStateWhileWorking(const Assets& assets)
  {
    Scene scene(assets);
    Actor server(scene, plVec3::MakeZero());
    Actor client(scene, plVec3(3, 0, 0));
    scene.Settle();

    server.LoseLimb("lowerarm_r");
    scene.Settle();
    const plDataBuffer armOff = server.Gore()->GetState();
    server.Damage(s_vChest, plVec3(-1, 0, 0), 80);
    scene.Settle();
    const plDataBuffer armOffAndHole = server.Gore()->GetState();

    client.Gore()->SetState(armOff);
    scene.Step();
    client.Gore()->SetState(armOffAndHole);
    scene.Settle();
    Check(!client.Health()->m_hLooseLimb.IsInvalidated() && client.Health()->m_LostLimbs.GetCount() == 1, "scene: a limb falls although the next state came at once");
    Check(client.GetTriangles(client.Mesh()) == server.GetTriangles(server.Mesh()), "scene: and the hole of that state is there");
  }

  /// Two characters number their wounds alike.
  void TestStatesOfOthers(const Assets& assets)
  {
    Scene scene(assets);
    Actor chest(scene, plVec3::MakeZero());
    Actor thigh(scene, plVec3(3, 0, 0));
    Actor copy(scene, plVec3(6, 0, 0));
    scene.Settle();

    chest.Damage(s_vChest, plVec3(-1, 0, 0), 80);
    thigh.Damage(s_vRightThigh, plVec3(-1, 0, 0), 40);
    scene.Settle();
    Check(chest.GetTriangles(chest.Mesh()) != thigh.GetTriangles(thigh.Mesh()), "scene: different wounds");

    copy.Gore()->SetState(chest.Gore()->GetState());
    scene.Settle();
    Check(copy.GetTriangles(copy.Mesh()) == chest.GetTriangles(chest.Mesh()), "scene: looks like the first one");

    copy.Gore()->SetState(thigh.Gore()->GetState());
    scene.Settle();
    Check(copy.GetTriangles(copy.Mesh()) == thigh.GetTriangles(thigh.Mesh()), "scene: then like the second one, without holes of the first");
  }

  /// A game can do anything when it hears that a limb is lost.
  void TestGameReacts(const Assets& assets)
  {
    Scene scene(assets);
    Actor healed(scene, plVec3::MakeZero());
    Actor hidden(scene, plVec3(3, 0, 0));
    Actor deleted(scene, plVec3(6, 0, 0));
    scene.Settle();

    healed.Health()->m_OnLimbLost = [&]()
    { healed.Gore()->Reset(); };
    hidden.Health()->m_OnLimbLost = [&]()
    { hidden.Gore()->SetActiveFlag(false); };
    deleted.Health()->m_OnLimbLost = [&]()
    { scene.GetWorld().DeleteObjectDelayed(deleted.m_hRoot); };

    for (const Actor* pActor : {&healed, &hidden, &deleted})
    {
      // two at once, and one of them kills
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      pActor->Gore()->LoseLimb("lowerarm_r");
      pActor->Gore()->LoseLimb("neck_01");
    }
    scene.Settle();

    Check(!healed.IsCut() && healed.Health()->m_fHealth > 0.0 && healed.HasGun(), "scene: healed at once, nobody dies", healed.Health()->m_fHealth);
    Check(!hidden.IsCut() && hidden.CountSurfaces() == 0, "scene: a gore component that is switched off shows nothing");
    Check(deleted.Gore() == nullptr, "scene: the third one is gone");

    hidden.Health()->m_OnLimbLost.Invalidate();
    {
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      hidden.Gore()->SetActiveFlag(true);
    }
    scene.Settle();
    Check(hidden.IsCut() && hidden.Gore()->HasLostLimb("hand_r"), "scene: switched on again it has its wounds");
  }

  void TestPlayerSetting(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3::MakeZero());
    scene.Settle();
    const plUInt32 uiWhole = actor.GetTriangles(actor.Mesh());

    actor.Damage(s_vChest, plVec3(-1, 0, 0), 80);
    scene.Settle();
    const plUInt32 uiWithHole = actor.GetTriangles(actor.Mesh());
    const plDataBuffer state = actor.Gore()->GetState();

    plGoreRules::SetPlayerLevel(plGoreLevel::Reduced);
    scene.Settle();
    Check(actor.GetTriangles(actor.Mesh()) == uiWhole && actor.CountSurfaces() > 0, "scene: Reduced paints the hole");

    plGoreRules::SetPlayerLevel(plGoreLevel::Off);
    scene.Settle();
    Check(actor.GetTriangles(actor.Mesh()) == uiWhole && actor.CountSurfaces() == 0, "scene: Off shows a clean character");
    Check(actor.Gore()->GetState() == state, "scene: the setting doesn't change what happened");

    plGoreRules::SetPlayerLevel(plGoreLevel::Full);
    scene.Settle();
    Check(actor.GetTriangles(actor.Mesh()) == uiWithHole, "scene: Full brings the hole back");
  }

  /// The player on a server doesn't want to see gore, the others do.
  void TestSharedCharacter(const Assets& assets)
  {
    Scene scene(assets);
    Actor own(scene, plVec3::MakeZero());
    Actor shared(scene, plVec3(3, 0, 0));
    shared.Gore()->SetShared(true);
    scene.Settle();

    plGoreRules::SetPlayerLevel(plGoreLevel::Off);
    own.LoseLimb("lowerarm_r");
    shared.LoseLimb("lowerarm_r");
    scene.Settle();
    Check(own.Health()->m_LostLimbs.IsEmpty() && own.Gore()->GetState().IsEmpty(), "scene: nothing comes off for a player alone with Off");
    Check(shared.Health()->m_LostLimbs.GetCount() == 1 && shared.Gore()->HasLostLimb("hand_r"), "scene: a shared character loses the arm for everybody");
    Check(!shared.IsCut() && shared.CountSurfaces() == 0 && shared.Health()->m_hLooseLimb.IsInvalidated() && shared.HasGun(), "scene: but not on this screen");

    plGoreRules::SetPlayerLevel(plGoreLevel::Full);
    scene.Settle();
    Check(shared.IsCut() && !shared.HasGun(), "scene: with Full it shows");
  }

  void TestShirt(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3::MakeZero(), true);
    scene.Settle();

    plAnimatedMeshComponent* pShirt = actor.Get<plAnimatedMeshComponent>(actor.m_hShirt);
    const plUInt32 uiShirt = actor.GetTriangles(pShirt);

    actor.Cut(plVec3(0.13f, 0.03f, 1.30f), plVec3(-1, 0, 0), plVec3::MakeZero(), 0.08f, 0.0f, 0.08f);
    scene.Settle();
    Check(actor.IsCut() && actor.GetTriangles(pShirt) < uiShirt, "scene: a hole goes through the shirt into the body");

    // undressed in the middle of a job
    const plUInt32 uiBody = actor.GetTriangles(actor.Mesh());
    actor.Cut(plVec3(0.13f, -0.10f, 1.30f), plVec3(-1, 0, 0), plVec3::MakeZero(), 0.08f, 0.0f, 0.08f);
    scene.Step();
    {
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      scene.GetWorld().DeleteObjectNow(actor.Get<plAnimatedMeshComponent>(actor.m_hShirt)->GetOwner()->GetHandle());
    }
    actor.LoseLimb("lowerarm_l");
    scene.Settle();
    scene.Settle();
    Check(actor.GetTriangles(actor.Mesh()) < uiBody && actor.Gore()->HasLostLimb("hand_l"), "scene: no hit is lost with the shirt", uiBody - actor.GetTriangles(actor.Mesh()));
  }

  void TestBudget(const Assets& assets)
  {
    Scene scene(assets);
    plDynamicArray<plUniquePtr<Actor>> actors;
    for (plUInt32 i = 0; i < 12; ++i)
      actors.PushBack(PL_DEFAULT_NEW(Actor, scene, plVec3(2.0f * i, 0, 0)));
    scene.Settle();

    for (const auto& pActor : actors)
    {
      pActor->LoseLimb("upperarm_l");
      pActor->LoseLimb("upperarm_r");
      pActor->LoseLimb("neck_01");
    }

    double fSlowest = 0.0;
    for (plUInt32 i = 0; i < 90; ++i)
    {
      plStopwatch watch;
      scene.Step();
      fSlowest = plMath::Max(fSlowest, watch.GetRunningTotal().GetMilliseconds());
      plThreadUtils::Sleep(plTime::MakeFromMilliseconds(5));
    }
    Info("scene: 12 characters lose 36 limbs: ms of the slowest frame", fSlowest);

    plUInt32 uiLost = 0;
    for (const auto& pActor : actors)
      uiLost += pActor->Health()->m_LostLimbs.GetCount();
    Check(uiLost == 36, "scene: all limbs come off", uiLost);

    plUInt32 uiLimbs = 0;
    for (auto it = scene.GetWorld().GetObjects(); it.IsValid(); ++it)
      uiLimbs += it->GetName() == "LooseLimb" ? 1 : 0;
    Check(uiLimbs == plGoreRules::GetCurrent().m_uiMaxLooseLimbs, "scene: the number of loose limbs stays within its budget", uiLimbs);
  }

  //////////////////////////////////////////////////////////////////////////
  // mist

  float GetMistStrength(const plGoreLook& look, float fDamage, float fRange, const plGoreRules& rules = {})
  {
    plMsgGoreHit hit;
    hit.SetSizeFromDamage(fDamage);
    return plGoreMist::GetStrength(look, hit, fRange, rules);
  }

  void TestMistStrength()
  {
    plGoreLook look;
    look.m_fMistAmount = 1.0f;
    look.m_fMistFullDistance = 2.0f;
    look.m_fMistEndDistance = 9.0f;

    Check(plMath::IsEqual(GetMistStrength(look, 100, 1), 1.0f, 0.001f), "mist: a deadly hit from close by has the strength 1", GetMistStrength(look, 100, 1));

    bool bHarderIsMore = true;
    for (float fDamage = 10; fDamage < 100; fDamage += 10)
      bHarderIsMore &= GetMistStrength(look, fDamage + 10, 1) > GetMistStrength(look, fDamage, 1);
    Check(bHarderIsMore, "mist: the harder the hit, the more of it");

    bool bFartherIsLess = true;
    for (float fRange = 2; fRange < 8.5f; fRange += 0.5f)
      bFartherIsLess &= GetMistStrength(look, 100, fRange + 0.5f) < GetMistStrength(look, 100, fRange);
    Check(bFartherIsLess, "mist: the farther away, the less of it");
    Check(GetMistStrength(look, 100, 0) == GetMistStrength(look, 100, 2) && GetMistStrength(look, 100, 9) == 0.0f && GetMistStrength(look, 100, 200) == 0.0f, "mist: all of it up to the full distance, none from the end distance on");

    plGoreLook changed = look;
    changed.m_fMistAmount = 2.0f;
    Check(plMath::IsEqual(GetMistStrength(changed, 60, 4), 2.0f * GetMistStrength(look, 60, 4), 0.001f), "mist: twice the amount is twice the strength");
    changed.m_fMistAmount = 0.0f;
    Check(GetMistStrength(changed, 100, 0) == 0.0f, "mist: an amount of 0 turns it off");

    changed = look;
    changed.m_fMistEndDistance = 30.0f;
    Check(GetMistStrength(changed, 100, 15) > 0.3f, "mist: the profile can carry it farther", GetMistStrength(changed, 100, 15));
    changed.m_fMistFullDistance = 5.0f;
    changed.m_fMistEndDistance = 1.0f;
    Check(GetMistStrength(changed, 100, 4.9f) == 1.0f && GetMistStrength(changed, 100, 5.1f) == 0.0f, "mist: distances the wrong way round make a hard end");

    plGorePlatformConfig platform;
    Check(plGoreRules::Combine(platform, plGoreLevel::Full).m_fMist == 1.0f, "mist: allowed with Full");
    Check(plGoreRules::Combine(platform, plGoreLevel::Reduced).m_fMist == 0.0f && plGoreRules::Combine(platform, plGoreLevel::Off).m_fMist == 0.0f, "mist: not with Reduced or Off");
    platform.m_bBlood = false;
    Check(plGoreRules::Combine(platform, plGoreLevel::Full).m_fMist == 0.0f, "mist: not on a platform without blood");
  }

  plUInt32 CountObjects(Scene& ref_scene, plStringView sName)
  {
    plUInt32 uiCount = 0;
    for (auto it = ref_scene.GetWorld().GetObjects(); it.IsValid(); ++it)
      uiCount += it->GetName() == sName ? 1 : 0;
    return uiCount;
  }

  void TestMist(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3(3, -2, 1));
    scene.Settle();

    plGoreWorldModule* pModule = nullptr;
    {
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      pModule = scene.GetWorld().GetOrCreateModule<plGoreWorldModule>();
    }
    plGoreMist& mist = pModule->GetMist();
    Check(mist.IsEmpty() && CountObjects(scene, "BloodMist") == 0, "mist: nobody is hit, so there is nothing");

    actor.Shoot(s_vChest, 100, 1);
    const plUInt32 uiStrong = mist.GetPuffCount();
    Check(uiStrong >= 14, "mist: a strong hit at close range throws it out", uiStrong);

    scene.Step(12);
    const plVec3 vWound = actor.Mesh()->GetOwner()->GetGlobalTransform().TransformPosition(s_vChest);
    Check(CountObjects(scene, "BloodMist") == 1, "mist: one object draws it", CountObjects(scene, "BloodMist"));
    Check(mist.GetReach(vWound) > 0.5f && mist.GetReach(vWound) < 3.0f, "mist: it spreads by more than half a metre in a fifth of a second", mist.GetReach(vWound));

    bool bSound = true;
    for (auto it = scene.GetWorld().GetObjects(); it.IsValid(); ++it)
    {
      plInstancedMeshComponent* pDrawn = nullptr;
      if (it->GetName() != "BloodMist" || !it->TryGetComponentOfBaseType(pDrawn))
        continue;

      Check(pDrawn->GetInstanceCount() == mist.GetPuffCount(), "mist: every puff is drawn", pDrawn->GetInstanceCount());
      for (const plMeshInstanceData& puff : pDrawn->GetInstances())
        bSound &= puff.m_transform.IsValid() && puff.m_transform.m_vScale.x > 0.0f && puff.m_transform.GetMaxScale() < 1.5f && puff.m_color.a > 0.0f && puff.m_color.a <= 1.0f;
    }
    Check(bSound, "mist: with a sound size and place");

    scene.Step(65);
    Check(mist.IsEmpty() && CountObjects(scene, "BloodMist") == 0, "mist: it is gone after about a second, with its object", mist.GetPuffCount());

    actor.Shoot(s_vChest, 10, 1);
    const plUInt32 uiWeak = mist.GetPuffCount();
    Check(uiWeak < uiStrong / 2, "mist: a weak hit has much less", uiWeak);
    scene.Step(65);

    actor.Shoot(s_vChest, 100, 6);
    const plUInt32 uiFar = mist.GetPuffCount();
    Check(uiFar < uiStrong / 2, "mist: so has a strong hit from farther away", uiFar);
    scene.Step(65);

    actor.Shoot(s_vChest, 100, 30);
    Check(mist.IsEmpty(), "mist: a shot across the street has none", mist.GetPuffCount());
    actor.Damage(s_vChest, plVec3(-1, 0, 0), 100);
    Check(mist.IsEmpty(), "mist: nor has one from an unknown distance without a camera", mist.GetPuffCount());

    for (plUInt32 i = 0; i < 40; ++i)
      actor.Shoot(s_vChest, 100, 1);
    Check(mist.GetPuffCount() <= plGoreMist::s_uiMaxPuffs && mist.GetPuffCount() > plGoreMist::s_uiMaxPuffs / 2, "mist: many hits at once stay within the budget", mist.GetPuffCount());
    scene.Step(2);

    // a saved game must not have a cloud that hangs in the air for good
    plDefaultMemoryStreamStorage storage;
    {
      plMemoryStreamWriter writer(&storage);
      PL_LOCK(scene.GetWorld().GetReadMarker());
      plWorldWriter worldWriter;
      worldWriter.WriteWorld(writer, scene.GetWorld());
    }
    {
      Scene loaded(assets);
      {
        plMemoryStreamReader reader(&storage);
        PL_LOCK(loaded.GetWorld().GetWriteMarker());
        plWorldReader worldReader;
        worldReader.ReadWorldDescription(reader).IgnoreResult();
        worldReader.InstantiateWorld(loaded.GetWorld());
      }
      loaded.Step(2);
      Check(CountObjects(scene, "BloodMist") == 1 && CountObjects(loaded, "BloodMist") == 0, "mist: it isn't saved with the world");
    }

    {
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      pModule->Clear();
    }
    scene.Step(2);
    Check(mist.IsEmpty() && CountObjects(scene, "BloodMist") == 0, "mist: starting over removes it at once");

    plGoreRules::SetPlayerLevel(plGoreLevel::Reduced);
    actor.Shoot(s_vChest, 100, 1);
    Check(mist.IsEmpty(), "mist: a player with Reduced sees none", mist.GetPuffCount());
    plGoreRules::SetPlayerLevel(plGoreLevel::Full);
  }

  /// Everything but the mist after the same shots.
  struct Aftermath
  {
    plUInt32 m_uiTriangles = 0;
    plUInt32 m_uiPuffs = 0;
    plDataBuffer m_State;
    plDynamicArray<plShaderTransform> m_Bones;
    plDynamicArray<plMeshInstanceData> m_Drops;
    plUInt32 m_uiNextRandom = 0;
  };

  void ShootThreeTimes(const Assets& assets, Aftermath& out_aftermath)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3(3, -2, 1));
    scene.Settle();

    // when the character got ready depends on the time the jobs took
    scene.GetWorld().GetRandomNumberGenerator().Initialize(99);

    actor.Shoot(s_vChest, 100, 1);
    actor.Shoot(s_vRightThigh, 60, 1);
    actor.Cut(plVec3(0.08f, -0.05f, 1.12f), plVec3(-1, 0, 0), plVec3(0, 1, 0), 0.03f, 0.2f, 0.1f);
    out_aftermath.m_uiPuffs = scene.GetWorld().GetModule<plGoreWorldModule>()->GetMist().GetPuffCount();
    scene.Settle();

    out_aftermath.m_uiTriangles = actor.GetTriangles(actor.Mesh());
    out_aftermath.m_State = actor.Gore()->GetState();
    out_aftermath.m_Bones = actor.Mesh()->GetSkinningTransforms();
    for (auto it = scene.GetWorld().GetObjects(); it.IsValid(); ++it)
    {
      plInstancedMeshComponent* pDrops = nullptr;
      if (it->GetName() == "BloodDrops" && it->TryGetComponentOfBaseType(pDrops))
        out_aftermath.m_Drops = pDrops->GetInstances();
    }
    out_aftermath.m_uiNextRandom = scene.GetWorld().GetRandomNumberGenerator().UInt();
  }

  void TestMistChangesNothingElse(const Assets& assets, const Assets& mistAssets)
  {
    Aftermath without, with;
    ShootThreeTimes(assets, without);
    ShootThreeTimes(mistAssets, with);

    Check(without.m_uiPuffs == 0 && with.m_uiPuffs > 20, "mist: only with a profile that asks for it", with.m_uiPuffs);
    Check(without.m_uiTriangles == with.m_uiTriangles && without.m_State == with.m_State, "mist: the wounds are the same with and without it", with.m_uiTriangles);
    Check(!with.m_Bones.IsEmpty() && without.m_Bones.GetCount() == with.m_Bones.GetCount() && plMemoryUtils::RawByteCompare(without.m_Bones.GetData(), with.m_Bones.GetData(), with.m_Bones.GetArrayPtr().ToByteArray().GetCount()) == 0, "mist: so is the skinning, to the last bit", with.m_Bones.GetCount());

    bool bSameDrops = !with.m_Drops.IsEmpty() && without.m_Drops.GetCount() == with.m_Drops.GetCount();
    for (plUInt32 i = 0; bSameDrops && i < with.m_Drops.GetCount(); ++i)
      bSameDrops = without.m_Drops[i].m_transform.IsIdentical(with.m_Drops[i].m_transform);
    Check(bSameDrops, "mist: so is every drop", with.m_Drops.GetCount());
    Check(without.m_uiNextRandom == with.m_uiNextRandom, "mist: and the random numbers of the world");
  }

  /// The profile and the flesh material change while the character is already there. Leaves the profile changed.
  void TestMistFollowsEdits(const Assets& assets)
  {
    Scene scene(assets);
    Actor actor(scene, plVec3(3, -2, 1));
    scene.Settle();

    const plGoreMist& mist = scene.GetWorld().GetOrCreateModule<plGoreWorldModule>()->GetMist();
    const auto getMaterial = [&]()
    {
      for (auto it = scene.GetWorld().GetObjects(); it.IsValid(); ++it)
      {
        plInstancedMeshComponent* pDrawn = nullptr;
        if (it->GetName() == "BloodMist" && it->TryGetComponentOfBaseType(pDrawn))
          return pDrawn->GetMaterial(0);
      }
      return plMaterialResourceHandle();
    };

    actor.Shoot(s_vChest, 100, 6);
    const plUInt32 uiBefore = mist.GetPuffCount();
    scene.Step(2);
    const plMaterialResourceHandle hBefore = getMaterial();
    Check(hBefore.IsValid() && hBefore != assets.m_hFlesh, "mist: is drawn with a material of its own");
    scene.Step(65);

    // what the engine does when the file of a material changes
    {
      plResourceLock<plMaterialResource> pFlesh(assets.m_hFlesh, plResourceAcquireMode::BlockTillLoaded);
      pFlesh->IncResourceChangeCounter();
    }
    actor.Shoot(s_vChest, 100, 1);
    scene.Step(2);
    Check(getMaterial().IsValid() && getMaterial() != hBefore, "mist: an edited flesh material shows in the next cloud");
    scene.Step(65);

    CreateProfile("TestMist.plGoreProfile", 1.0f, 8.0f);
    plResourceManager::ReloadResource(assets.m_hProfile, true);
    scene.Settle();
    scene.Settle();
    actor.Shoot(s_vChest, 100, 6);
    Check(mist.GetPuffCount() > uiBefore * 2, "mist: an edited profile counts for characters that are already there", mist.GetPuffCount());
  }

  void TestDeletedWhileWorking(const Assets& assets)
  {
    Scene scene(assets);
    for (plUInt32 i = 0; i < 6; ++i)
    {
      Actor actor(scene, plVec3::MakeZero());
      scene.Step(i);
      if (i > 0)
        actor.Damage(s_vChest, plVec3(-1, 0, 0), 60);
      scene.Step(i % 3);

      PL_LOCK(scene.GetWorld().GetWriteMarker());
      scene.GetWorld().DeleteObjectNow(actor.m_hRoot);
    }
    scene.Settle();
    Check(scene.GetWorld().GetComponentManager<plGoreComponentManager>()->GetComponentCount() == 0, "scene: characters can go at any time");
  }

  void TestSavedWorld(const Assets& assets)
  {
    plDefaultMemoryStreamStorage storage;
    plUInt32 uiTriangles = 0;
    {
      Scene scene(assets);
      Actor actor(scene, plVec3::MakeZero());
      scene.Settle();
      actor.LoseLimb("lowerarm_l");
      scene.Settle();
      uiTriangles = actor.GetTriangles(actor.Mesh());

      plMemoryStreamWriter writer(&storage);
      PL_LOCK(scene.GetWorld().GetReadMarker());
      plWorldWriter worldWriter;
      worldWriter.WriteWorld(writer, scene.GetWorld());
    }

    Scene scene(assets);
    {
      plMemoryStreamReader reader(&storage);
      PL_LOCK(scene.GetWorld().GetWriteMarker());
      plWorldReader worldReader;
      Check(worldReader.ReadWorldDescription(reader).Succeeded(), "scene: a saved world can be read");
      worldReader.InstantiateWorld(scene.GetWorld());
    }
    scene.Settle();

    plUInt32 uiLoaded = 0;
    for (auto it = scene.GetWorld().GetComponentManager<plAnimatedMeshComponentManager>()->GetComponents(); it.IsValid(); ++it)
    {
      plResourceLock<plMeshResource> pMesh(it->GetRenderMesh(), plResourceAcquireMode::BlockTillLoaded);
      for (const auto& subMesh : pMesh->GetSubMeshes())
        uiLoaded += subMesh.m_uiPrimitiveCount;
    }
    Check(uiLoaded == uiTriangles, "scene: a loaded character has the same wounds", uiLoaded);
    Check(scene.GetWorld().GetComponentManager<plGoreSurfaceComponentManager>()->GetComponentCount() == 2, "scene: surfaces are made once", scene.GetWorld().GetComponentManager<plGoreSurfaceComponentManager>()->GetComponentCount());
  }
} // namespace

void TestScene()
{
  NullRenderer renderer;
  if (renderer.Start().Failed())
  {
    Check(false, "scene: the engine starts without a graphics card");
    return;
  }

  Assets assets, mirroredAssets;
  {
    TestCharacter character;
    character.Create(0.0125f, false, true);
    TestLooseTriangles(character);

    assets.m_hSkeleton = CreateSkeleton(character);
    assets.m_hMesh = CreateMesh(assets, "GoreTestBody", character, 0);
    assets.m_hShirt = CreateMesh(assets, "GoreTestShirt", character, 1);

    plMaterialResourceDescriptor flesh;
    flesh.m_RenderDataCategory = plDefaultRenderDataCategories::LitOpaque;
    assets.m_hFlesh = plResourceManager::CreateResource<plMaterialResource>("GoreTestFlesh", std::move(flesh), "GoreTest");
    assets.m_hProfile = CreateProfile("Test.plGoreProfile");

    TestCharacter coarse;
    coarse.Create(0.025f);
    assets.m_hCoarseMesh = CreateMesh(assets, "GoreTestCoarseBody", coarse, 0);

    Mirror(character);
    mirroredAssets.m_hSkeleton = CreateSkeleton(character, true);
    mirroredAssets.m_hMesh = CreateMesh(mirroredAssets, "GoreTestMirroredBody", character, 0);
    mirroredAssets.m_hProfile = assets.m_hProfile;
  }

  TestHitAndDamage(assets);
  TestDamageBeforeReady(assets);
  TestLostArm(assets);
  TestNextToLostLimbs(assets);
  TestLimbFalls(assets);
  TestMirroredCharacter(assets, mirroredAssets);
  TestLevelsOfDetail(assets);
  TestSlashes(assets);
  TestStateAndReset(assets);
  TestSecondCharacter(assets);
  TestStateWhileWorking(assets);
  TestStatesOfOthers(assets);
  TestGameReacts(assets);
  TestPlayerSetting(assets);
  TestSharedCharacter(assets);
  TestShirt(assets);
  TestBudget(assets);

  Assets mistAssets = assets;
  mistAssets.m_hProfile = CreateProfile("TestMist.plGoreProfile", 1.0f);
  TestMistStrength();
  TestMist(mistAssets);
  TestMistChangesNothingElse(assets, mistAssets);
  TestMistFollowsEdits(mistAssets);

  TestDeletedWhileWorking(assets);
  TestSavedWorld(assets);
}

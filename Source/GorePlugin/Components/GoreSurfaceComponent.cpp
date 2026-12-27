#include <GorePlugin/GorePCH.h>

#include <Core/Messages/SetColorMessage.h>
#include <GorePlugin/Components/GoreSurfaceComponent.h>
#include <RendererCore/Meshes/ComputeSkinningPool.h>
#include <RendererCore/Meshes/MeshResource.h>
#include <RendererCore/Pipeline/RenderDataManager.h>

// clang-format off
PL_BEGIN_COMPONENT_TYPE(plGoreSurfaceComponent, 1, plComponentMode::Static)
{
  PL_BEGIN_ATTRIBUTES
  {
    new plHiddenAttribute(),
  }
  PL_END_ATTRIBUTES;
  PL_BEGIN_MESSAGEHANDLERS
  {
    PL_MESSAGE_HANDLER(plMsgExtractRenderData, OnMsgExtractRenderData),
    PL_MESSAGE_HANDLER(plMsgSetMeshMaterial, OnMsgSetMeshMaterial),
    PL_MESSAGE_HANDLER(plMsgSetColor, OnMsgSetColor),
  }
  PL_END_MESSAGEHANDLERS;
}
PL_END_COMPONENT_TYPE;
// clang-format on

plGoreSurfaceComponent::plGoreSurfaceComponent() = default;
plGoreSurfaceComponent::~plGoreSurfaceComponent() = default;

void plGoreSurfaceComponent::OnActivated()
{
  // only a saved world creates one without a mesh to follow
  if (m_hSource.IsInvalidated())
  {
    DeleteComponent();
    return;
  }

  SUPER::OnActivated();
}

void plGoreSurfaceComponent::Follow(const plComponentHandle& hSource, plUInt32 uiLod, bool bFlesh)
{
  m_hSource = hSource;
  m_uiLod = uiLod;
  m_bFlesh = bFlesh;

  const plGoreMeshSource source = GetSource();
  if (!source.IsValid())
    return;

  SetShadowCastMode(source.GetShadowCastMode());

  if (bFlesh)
  {
    // painted wounds lie on the skin, where rays would take them for a solid surface
    SetSkipGI(true);
    return;
  }

  for (plUInt32 i = 0; i < source.GetMaterialOverrideCount(); ++i)
    SetMaterial(i, source.GetMaterialOverride(i));

  SetColor(source.GetColor());
  SetCustomData(source.GetCustomData());
  SetSkipGI(source.GetSkipGI());
  SetEmissiveLighting(source.GetEmissiveLighting());
}

plGoreMeshSource plGoreSurfaceComponent::GetSource() const
{
  return plGoreMeshSource(*GetWorld(), m_hSource, m_uiLod);
}

/// The level of detail is chosen when the source is extracted. That comes first, because it was on the object before.
void plGoreSurfaceComponent::OnMsgExtractRenderData(plMsgExtractRenderData& ref_msg) const
{
  const plGoreMeshSource source = GetSource();
  if (source.IsValid() && source.IsDrawn())
    SUPER::OnMsgExtractRenderData(ref_msg);
}

plTransform plGoreSurfaceComponent::GetFinalGlobalTransform() const
{
  const plGoreMeshSource source = GetSource();
  return source.IsValid() ? source.GetGlobalTransform() : GetOwner()->GetGlobalTransform();
}

plUInt32 plGoreSurfaceComponent::GetNumSkinningTransformsForRendering() const
{
  const plGoreMeshSource source = GetSource();
  return source.IsValid() ? source.GetSkinningState().m_uiNumBones : 0;
}

plMeshRenderData* plGoreSurfaceComponent::CreateRenderData(const plRenderDataManager* pRenderDataManager) const
{
  auto pRenderData = pRenderDataManager->CreateRenderDataForThisFrame<plSkinnedMeshRenderData>(GetOwner());

  const plGoreMeshSource source = GetSource();
  if (!source.IsValid())
    return pRenderData;

  const plSkinningState& state = source.GetSkinningState();
  pRenderData->m_DataOffsets.m_uiSkinning = state.m_DataOffset.m_uiOffset;
  pRenderData->m_hSkinningBuffer = pRenderDataManager->GetSkinningDataBuffer();

  if (state.HasBoneTransforms())
  {
    plResourceLock<plMeshResource> pMesh(m_hMesh, plResourceAcquireMode::AllowLoadingFallback);
    if (pMesh.GetAcquireResult() == plResourceAcquireResult::Final)
    {
      pRenderData->m_DeformedBuffer = plComputeSkinningPool::RegisterSkinnedInstanceForFrame(
        this, *pMesh.GetPointer(), m_hMesh, pRenderData->m_hSkinningBuffer, state.m_DataOffset.m_uiOffset, &source.GetMorphWeights());
    }
  }

  return pRenderData;
}

plResult plGoreSurfaceComponent::GetLocalBounds(plBoundingBoxSphere& ref_bounds, bool& ref_bAlwaysVisible, plMsgUpdateLocalBounds& ref_msg)
{
  // the animated mesh on the same object already covers everything
  PL_IGNORE_UNUSED(ref_bounds);
  PL_IGNORE_UNUSED(ref_bAlwaysVisible);
  PL_IGNORE_UNUSED(ref_msg);
  return PL_FAILURE;
}

void plGoreSurfaceComponent::OnMsgSetMeshMaterial(plMsgSetMeshMaterial& ref_msg)
{
  if (!m_bFlesh)
    SUPER::OnMsgSetMeshMaterial(ref_msg);
}

void plGoreSurfaceComponent::OnMsgSetColor(plMsgSetColor& ref_msg)
{
  if (!m_bFlesh)
    SUPER::OnMsgSetColor(ref_msg);
}

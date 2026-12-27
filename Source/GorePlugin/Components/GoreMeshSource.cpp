#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Components/GoreMeshSource.h>

plGoreMeshSource::plGoreMeshSource(const plWorld& world, const plComponentHandle& hComponent, plUInt32 uiLod)
  : m_uiLod(uiLod)
{
  const plAnimatedMeshComponent* pMesh = nullptr;
  if (world.TryGetComponent(hComponent, pMesh))
  {
    m_pMesh = pMesh;
    return;
  }

  const plLodAnimatedMeshComponent* pLods = nullptr;
  if (world.TryGetComponent(hComponent, pLods) && uiLod < pLods->GetLodCount())
    m_pLods = pLods;
}

const plRenderComponent& plGoreMeshSource::GetComponent() const
{
  if (m_pMesh != nullptr)
    return *m_pMesh;
  return *m_pLods;
}

plMeshResourceHandle plGoreMeshSource::GetMesh() const
{
  return m_pMesh != nullptr ? m_pMesh->GetMesh() : m_pLods->GetLodMesh(m_uiLod);
}

bool plGoreMeshSource::IsDrawn() const
{
  return m_pMesh != nullptr || m_pLods->GetCurrentLod() == static_cast<plInt32>(m_uiLod);
}

plTransform plGoreMeshSource::GetGlobalTransform() const
{
  return GetOwner().GetGlobalTransform() * GetRootTransform();
}

const plTransform& plGoreMeshSource::GetRootTransform() const
{
  return m_pMesh != nullptr ? m_pMesh->GetRootTransform() : m_pLods->GetRootTransform();
}

const plSkinningState& plGoreMeshSource::GetSkinningState() const
{
  return m_pMesh != nullptr ? m_pMesh->GetSkinningState() : m_pLods->GetSkinningState();
}

const plMorphWeightState& plGoreMeshSource::GetMorphWeights() const
{
  return m_pMesh != nullptr ? m_pMesh->GetMorphWeights() : m_pLods->GetMorphWeights();
}

plColor plGoreMeshSource::GetColor() const
{
  return m_pMesh != nullptr ? m_pMesh->GetColor() : m_pLods->GetColor();
}

plVec4 plGoreMeshSource::GetCustomData() const
{
  return m_pMesh != nullptr ? m_pMesh->GetCustomData() : m_pLods->GetCustomData();
}

bool plGoreMeshSource::GetSkipGI() const
{
  return m_pMesh != nullptr ? m_pMesh->GetSkipGI() : m_pLods->GetSkipGI();
}

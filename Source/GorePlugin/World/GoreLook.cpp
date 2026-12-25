#include <GorePlugin/GorePCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <GorePlugin/World/GoreLook.h>
#include <RendererCore/Decals/DecalResource.h>
#include <RendererCore/Material/MaterialResource.h>
#include <RendererCore/Pipeline/RenderData.h>

namespace
{
  plDynamicArray<plGoreLookPtr>& GetGoreLooks()
  {
    static plDynamicArray<plGoreLookPtr> s_Looks;
    return s_Looks;
  }

  /// A copy of the material that bleeds in another colour.
  plMaterialResourceHandle MakeGoreMaterial(const plMaterialResourceHandle& hMaterial, const plColorGammaUB& bloodColor)
  {
    plStringBuilder sName;
    sName.SetFormat("GoreFlesh-{}-{}-{}-{}", hMaterial.GetResourceID(), bloodColor.r, bloodColor.g, bloodColor.b);

    plMaterialResourceHandle hCopy = plResourceManager::GetExistingResource<plMaterialResource>(sName);
    if (hCopy.IsValid())
      return hCopy;

    const plColor linear = bloodColor;

    plMaterialResourceDescriptor desc;
    desc.m_hBaseMaterial = hMaterial;
    for (const char* szParameter : {"BloodColor", "BaseColor"})
    {
      auto& parameter = desc.m_Parameters.ExpandAndGetRef();
      parameter.m_Name.Assign(szParameter);
      parameter.m_Value = linear;
    }

    return plResourceManager::CreateResource<plMaterialResource>(sName, std::move(desc), "Gore");
  }
} // namespace

plGoreLookPtr plGoreLook::Get(const plGoreProfileResourceHandle& hProfile, bool& out_bFailed)
{
  out_bFailed = !hProfile.IsValid();
  if (out_bFailed)
    return nullptr;

  plResourceLock<plGoreProfileResource> pResource(hProfile, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
  if (pResource.GetAcquireResult() == plResourceAcquireResult::None || pResource.GetAcquireResult() == plResourceAcquireResult::MissingFallback)
  {
    out_bFailed = true;
    return nullptr;
  }
  if (pResource.GetAcquireResult() != plResourceAcquireResult::Final)
    return nullptr;

  const plGoreRules rules = plGoreRules::GetCurrent();
  const plUInt32 uiVersion = pResource->GetCurrentResourceChangeCounter();

  auto& looks = GetGoreLooks();
  for (plUInt32 i = looks.GetCount(); i-- > 0;)
  {
    const plGoreLookPtr pLook = looks[i];
    if (pLook->m_hProfile != hProfile)
      continue;

    if (pLook->m_uiProfileVersion != uiVersion)
      looks.RemoveAtAndCopy(i);
    else if (pLook->m_bReplacedBloodColor == rules.m_bReplaceBloodColor && (!rules.m_bReplaceBloodColor || pLook->m_BloodColor == rules.m_BloodColor))
      return pLook;
  }

  const plGoreProfile* pProfile = pResource->GetData();
  if (pProfile == nullptr || pProfile->m_sFleshMaterial.IsEmpty())
  {
    out_bFailed = true;
    return nullptr;
  }

  plSharedPtr<plGoreLook> pLook = PL_DEFAULT_NEW(plGoreLook);
  pLook->m_hProfile = hProfile;
  pLook->m_uiProfileVersion = uiVersion;
  pLook->m_bReplacedBloodColor = rules.m_bReplaceBloodColor;
  pLook->m_BloodColor = rules.m_bReplaceBloodColor ? rules.m_BloodColor : pProfile->m_BloodColor;
  pLook->m_fBloodAmount = pProfile->m_fBloodAmount;
  pLook->m_fToughness = plMath::Max(0.1f, pProfile->m_fToughness);
  pLook->m_bLosesLimbs = pProfile->m_bLosesLimbs;
  pLook->m_bDiesWithoutLeg = pProfile->m_bDiesWithoutLeg;
  pLook->m_bDiesWithoutHead = pProfile->m_bDiesWithoutHead;

  pLook->m_hFlesh = plResourceManager::LoadResource<plMaterialResource>(pProfile->m_sFleshMaterial);
  if (rules.m_bReplaceBloodColor)
    pLook->m_hFlesh = MakeGoreMaterial(pLook->m_hFlesh, rules.m_BloodColor);
  plResourceManager::PreloadResource(pLook->m_hFlesh);

  pLook->m_fMistAmount = pProfile->m_fMistAmount;
  pLook->m_fMistFullDistance = pProfile->m_fMistFullDistance;
  pLook->m_fMistEndDistance = pProfile->m_fMistEndDistance;

  for (const plString& sMark : pProfile->m_BloodMarks)
  {
    if (!sMark.IsEmpty())
      pLook->m_BloodMarks.PushBack(plResourceManager::LoadResource<plDecalResource>(sMark));
  }
  if (!pProfile->m_sBloodPool.IsEmpty())
    pLook->m_hBloodPool = plResourceManager::LoadResource<plDecalResource>(pProfile->m_sBloodPool);

  looks.PushBack(pLook);
  return pLook;
}

plMaterialResourceHandle plGoreLook::GetMistMaterial() const
{
  // a copy takes its values from the flesh material once, so an edited flesh material needs another copy
  plStringBuilder sName;
  {
    plResourceLock<plMaterialResource> pFlesh(m_hFlesh, plResourceAcquireMode::AllowLoadingFallback_NeverFail);
    if (pFlesh.GetAcquireResult() != plResourceAcquireResult::Final)
      return {};

    sName.SetFormat("GoreMist-{}-{}", m_hFlesh.GetResourceID(), pFlesh->GetCurrentResourceChangeCounter());
  }

  plMaterialResourceHandle hCopy = plResourceManager::GetExistingResource<plMaterialResource>(sName);
  if (hCopy.IsValid())
    return hCopy;

  plMaterialResourceDescriptor desc;
  desc.m_hBaseMaterial = m_hFlesh;
  desc.m_RenderDataCategory = plDefaultRenderDataCategories::LitTransparentSorted;

  plPermutationVar& blend = desc.m_PermutationVars.ExpandAndGetRef();
  blend.m_sName.Assign("BLEND_MODE");
  blend.m_sValue.Assign("BLEND_MODE_TRANSPARENT");

  plPermutationVar& twoSided = desc.m_PermutationVars.ExpandAndGetRef();
  twoSided.m_sName.Assign("TWO_SIDED");
  twoSided.m_sValue.Assign("FALSE");

  return plResourceManager::CreateResource<plMaterialResource>(sName, std::move(desc), "Gore");
}

void plGoreLook::FreeAll()
{
  GetGoreLooks().Clear();
  GetGoreLooks().Compact();
}

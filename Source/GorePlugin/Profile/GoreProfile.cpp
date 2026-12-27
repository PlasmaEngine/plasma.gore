#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Profile/GoreProfile.h>

// clang-format off
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plGoreProfile, 1, plRTTIDefaultAllocator<plGoreProfile>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("FleshMaterial", m_sFleshMaterial)->AddAttributes(new plGroupAttribute("Look"), new plAssetBrowserAttribute("CompatibleAsset_Material")),
    PL_MEMBER_PROPERTY("BloodColor", m_BloodColor)->AddAttributes(new plDefaultValueAttribute(plColorGammaUB(110, 6, 8))),
    PL_MEMBER_PROPERTY("BloodAmount", m_fBloodAmount)->AddAttributes(new plDefaultValueAttribute(1.0f), new plClampValueAttribute(0.0f, 4.0f)),
    PL_ARRAY_MEMBER_PROPERTY("BloodMarks", m_BloodMarks)->AddAttributes(new plAssetBrowserAttribute("CompatibleAsset_Decal")),
    PL_MEMBER_PROPERTY("BloodPool", m_sBloodPool)->AddAttributes(new plAssetBrowserAttribute("CompatibleAsset_Decal")),

    PL_MEMBER_PROPERTY("Toughness", m_fToughness)->AddAttributes(new plGroupAttribute("Strength"), new plDefaultValueAttribute(1.0f), new plClampValueAttribute(0.25f, 10.0f)),
    PL_MEMBER_PROPERTY("LosesLimbs", m_bLosesLimbs)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_MEMBER_PROPERTY("DiesWithoutLeg", m_bDiesWithoutLeg)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_MEMBER_PROPERTY("DiesWithoutHead", m_bDiesWithoutHead)->AddAttributes(new plDefaultValueAttribute(true)),

    PL_MEMBER_PROPERTY("MistAmount", m_fMistAmount)->AddAttributes(new plGroupAttribute("Mist"), new plClampValueAttribute(0.0f, 4.0f)),
    PL_MEMBER_PROPERTY("MistFullDistance", m_fMistFullDistance)->AddAttributes(new plDefaultValueAttribute(2.0f), new plClampValueAttribute(0.0f, 100.0f), new plSuffixAttribute(" m")),
    PL_MEMBER_PROPERTY("MistEndDistance", m_fMistEndDistance)->AddAttributes(new plDefaultValueAttribute(9.0f), new plClampValueAttribute(0.0f, 200.0f), new plSuffixAttribute(" m")),
  }
  PL_END_PROPERTIES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

PL_DEFINE_CUSTOM_DATA_RESOURCE(plGoreProfile);

#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Profile/GoreRules.h>

#include <Core/GameApplication/GameApplicationBase.h>
#include <Foundation/Algorithm/HashingUtils.h>
#include <Foundation/Configuration/CVar.h>
#include <Foundation/IO/ChunkStream.h>
#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/Threading/AtomicInteger.h>

plCVarBool cvar_GoreHoles("Gore.Holes", true, plCVarFlags::Default, "Hits leave real holes in characters. Off: they are painted on the skin.");
plCVarBool cvar_GoreLimbs("Gore.Limbs", true, plCVarFlags::Default, "Limbs of characters come off.");
plCVarFloat cvar_GoreBlood("Gore.Blood", 1.0f, plCVarFlags::Default, "Scales the amount of blood. 0 turns it off.");
plCVarFloat cvar_GoreMist("Gore.Mist", 1.0f, plCVarFlags::Default, "Scales the mist that strong hits at close range throw out. 0 turns it off.");
plCVarFloat cvar_GoreMistDistance("Gore.MistDistance", 1.0f, plCVarFlags::Default, "Scales the distances up to which hits throw out mist.");

// clang-format off
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plGorePlatformConfig, 1, plRTTIDefaultAllocator<plGorePlatformConfig>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("Limbs", m_bLimbs)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_MEMBER_PROPERTY("Holes", m_bHoles)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_MEMBER_PROPERTY("Blood", m_bBlood)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_MEMBER_PROPERTY("DamageAfterDeath", m_bDamageAfterDeath)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_MEMBER_PROPERTY("ReplaceBloodColor", m_bReplaceBloodColor),
    PL_MEMBER_PROPERTY("BloodColor", m_BloodColor)->AddAttributes(new plDefaultValueAttribute(plColorGammaUB(40, 40, 40))),
    PL_MEMBER_PROPERTY("HoleDistance", m_fHoleDistance)->AddAttributes(new plDefaultValueAttribute(20.0f), new plClampValueAttribute(0.0f, 1000.0f), new plSuffixAttribute(" m")),
    PL_MEMBER_PROPERTY("MaxLooseLimbs", m_uiMaxLooseLimbs)->AddAttributes(new plDefaultValueAttribute(32), new plClampValueAttribute(0, 256)),
    PL_MEMBER_PROPERTY("MaxBloodMarks", m_uiMaxBloodMarks)->AddAttributes(new plDefaultValueAttribute(128), new plClampValueAttribute(0, 512)),
  }
  PL_END_PROPERTIES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

void plGorePlatformConfig::SaveRuntimeData(plChunkStreamWriter& inout_stream) const
{
  inout_stream.BeginChunk("plGorePlatformConfig", 1);

  inout_stream << m_bLimbs;
  inout_stream << m_bHoles;
  inout_stream << m_bBlood;
  inout_stream << m_bDamageAfterDeath;
  inout_stream << m_bReplaceBloodColor;
  inout_stream << m_BloodColor;
  inout_stream << m_fHoleDistance;
  inout_stream << m_uiMaxLooseLimbs;
  inout_stream << m_uiMaxBloodMarks;

  inout_stream.EndChunk();
}

void plGorePlatformConfig::LoadRuntimeData(plChunkStreamReader& inout_stream)
{
  const auto& chunk = inout_stream.GetCurrentChunk();

  if (chunk.m_sChunkName == "plGorePlatformConfig" && chunk.m_uiChunkVersion == 1)
  {
    inout_stream >> m_bLimbs;
    inout_stream >> m_bHoles;
    inout_stream >> m_bBlood;
    inout_stream >> m_bDamageAfterDeath;
    inout_stream >> m_bReplaceBloodColor;
    inout_stream >> m_BloodColor;
    inout_stream >> m_fHoleDistance;
    inout_stream >> m_uiMaxLooseLimbs;
    inout_stream >> m_uiMaxBloodMarks;
  }
}

namespace
{
  plAtomicInteger32 s_iGorePlayerLevel = plGoreLevel::Default;

  /// The config of the running game. A plugin that loads after the application read its platform profile finds no config
  /// there and reads the profile's file itself.
  const plGorePlatformConfig& GetGorePlatformConfig()
  {
    static plGorePlatformConfig s_FromFile;
    static plUInt64 s_uiReadProfile = 0;

    const plGameApplicationBase* pApp = plGameApplicationBase::GetGameApplicationBaseInstance();
    if (pApp == nullptr)
      return s_FromFile;

    const plPlatformProfile& profile = pApp->GetPlatformProfile();
    if (const plGorePlatformConfig* pConfig = profile.GetTypeConfig<plGorePlatformConfig>())
      return *pConfig;

    const plUInt64 uiProfile = plHashingUtils::StringHash(profile.GetConfigName());
    if (s_uiReadProfile != uiProfile)
    {
      s_uiReadProfile = uiProfile;
      s_FromFile = plGorePlatformConfig();

      plStringBuilder sFile(":project/RuntimeConfigs/", profile.GetConfigName(), ".plProfile");
      plFileReader file;
      if (file.Open(sFile).Succeeded())
      {
        plChunkStreamReader chunk(file);
        chunk.BeginStream();
        while (chunk.GetCurrentChunk().m_bValid)
        {
          s_FromFile.LoadRuntimeData(chunk);
          chunk.NextChunk();
        }
        chunk.EndStream();
      }
    }

    return s_FromFile;
  }

  plGoreRules GetGoreRulesFor(plGoreLevel::Enum level)
  {
    plGoreRules rules = plGoreRules::Combine(GetGorePlatformConfig(), level);

    rules.m_bHoles &= cvar_GoreHoles.GetValue();
    rules.m_bLimbs &= cvar_GoreLimbs.GetValue();
    rules.m_fBlood *= plMath::Clamp(cvar_GoreBlood.GetValue(), 0.0f, 4.0f);
    rules.m_fMist *= plMath::Clamp(cvar_GoreMist.GetValue(), 0.0f, 4.0f);
    rules.m_fMistDistance *= plMath::Clamp(cvar_GoreMistDistance.GetValue(), 0.0f, 10.0f);
    return rules;
  }
} // namespace

plGoreRules plGoreRules::Combine(const plGorePlatformConfig& platform, plGoreLevel::Enum level)
{
  const bool bFull = level == plGoreLevel::Full;

  plGoreRules rules;
  rules.m_bWounds = level != plGoreLevel::Off;
  rules.m_bLimbs = platform.m_bLimbs && bFull;
  rules.m_bHoles = platform.m_bHoles && bFull;
  rules.m_bDamageAfterDeath = platform.m_bDamageAfterDeath;
  rules.m_fBlood = !platform.m_bBlood || level == plGoreLevel::Off ? 0.0f : (bFull ? 1.0f : 0.3f);
  rules.m_bReplaceBloodColor = platform.m_bReplaceBloodColor;
  rules.m_BloodColor = platform.m_BloodColor;
  rules.m_fHoleDistance = platform.m_fHoleDistance;
  rules.m_uiMaxLooseLimbs = platform.m_uiMaxLooseLimbs;
  rules.m_uiMaxBloodMarks = platform.m_uiMaxBloodMarks;
  rules.m_fMist = platform.m_bBlood && bFull ? 1.0f : 0.0f;
  return rules;
}

plGoreRules plGoreRules::GetCurrent()
{
  return GetGoreRulesFor(GetPlayerLevel());
}

plGoreRules plGoreRules::GetForAllPlayers()
{
  return GetGoreRulesFor(plGoreLevel::Full);
}

void plGoreRules::SetPlayerLevel(plGoreLevel::Enum level)
{
  s_iGorePlayerLevel = level;
}

plGoreLevel::Enum plGoreRules::GetPlayerLevel()
{
  return static_cast<plGoreLevel::Enum>(static_cast<plInt32>(s_iGorePlayerLevel));
}

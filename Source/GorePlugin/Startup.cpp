#include <GorePlugin/GorePCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <Foundation/Configuration/Plugin.h>
#include <Foundation/Configuration/Startup.h>
#include <GameEngine/Configuration/GameSettingsRegistry.h>
#include <GorePlugin/Character/GoreCharacterData.h>
#include <GorePlugin/Character/GoreCharacterJob.h>
#include <GorePlugin/Profile/GoreRules.h>
#include <GorePlugin/World/GoreLook.h>

namespace
{
  constexpr const char* s_szGoreSetting = "Game.Gore";

  /// The row players see in the game's settings menu.
  void RegisterGoreSetting()
  {
    plGameSettingsChoiceDesc desc;
    desc.m_sKey = s_szGoreSetting;
    desc.m_sLabel = "Gore";
    desc.m_sDescription = "Full shows lost limbs, open wounds and blood. Reduced shows light wounds and little blood. Off shows none of it.";
    desc.m_Choices.PushBack({static_cast<plInt32>(plGoreLevel::Off), "Off"});
    desc.m_Choices.PushBack({static_cast<plInt32>(plGoreLevel::Reduced), "Reduced"});
    desc.m_Choices.PushBack({static_cast<plInt32>(plGoreLevel::Full), "Full"});
    desc.m_Default = static_cast<plInt32>(plGoreLevel::Default);

    auto OnApplied = [](const plVariant& value)
    {
      const plInt32 iLevel = value.ConvertTo<plInt32>();
      plGoreRules::SetPlayerLevel(static_cast<plGoreLevel::Enum>(plMath::Clamp<plInt32>(iLevel, plGoreLevel::Off, plGoreLevel::Full)));
    };

    plGameSettingsRegistry::RegisterChoice(desc, OnApplied).IgnoreResult();
  }
} // namespace

PL_PLUGIN_ON_LOADED()
{
  RegisterGoreSetting();
}

PL_PLUGIN_ON_UNLOADED()
{
  plGameSettingsRegistry::Unregister(s_szGoreSetting);
}

// clang-format off
PL_BEGIN_SUBSYSTEM_DECLARATION(Gore, GorePlugin)

  BEGIN_SUBSYSTEM_DEPENDENCIES
    "Foundation",
    "Core"
  END_SUBSYSTEM_DEPENDENCIES

  ON_HIGHLEVELSYSTEMS_SHUTDOWN
  {
    // running jobs use code and memory of this plugin
    plGoreCharacterJob::WaitForAll();
    plGoreCharacterData::FreeAll();
    plGoreLook::FreeAll();
    plResourceManager::FreeAllUnusedResources();
  }

PL_END_SUBSYSTEM_DECLARATION;
// clang-format on

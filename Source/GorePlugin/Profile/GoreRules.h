#pragma once

#include <GorePlugin/GoreDLL.h>

#include <Core/Configuration/PlatformProfile.h>
#include <Foundation/Math/Color8UNorm.h>

/// \brief What a platform profile allows, for example because of the age rating of a store. No player can go beyond it.
class PL_GOREPLUGIN_DLL plGorePlatformConfig : public plProfileConfigData
{
  PL_ADD_DYNAMIC_REFLECTION(plGorePlatformConfig, plProfileConfigData);

public:
  virtual void SaveRuntimeData(plChunkStreamWriter& inout_stream) const override;
  virtual void LoadRuntimeData(plChunkStreamReader& inout_stream) override;

  bool m_bLimbs = true;            ///< Limbs come off.
  bool m_bHoles = true;            ///< Hits leave real holes. Without it they are painted on the skin.
  bool m_bBlood = true;            ///< Drops, marks and pools.
  bool m_bDamageAfterDeath = true; ///< Dead bodies can be wounded and lose limbs like living characters.

  bool m_bReplaceBloodColor = false;
  plColorGammaUB m_BloodColor = plColorGammaUB(40, 40, 40); ///< For every character, whatever its profile says.

  float m_fHoleDistance = 20.0f; ///< Farther from the camera, hits are painted. Important characters always get holes.

  plUInt16 m_uiMaxLooseLimbs = 32;
  plUInt16 m_uiMaxBloodMarks = 128;
};

/// How much gore the player wants to see. The setting "Game.Gore".
struct plGoreLevel
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Off,     ///< characters stay whole and clean
    Reduced, ///< painted wounds and little blood, nothing comes off
    Full,

    Default = Full
  };
};

/// \brief What is allowed right now: the platform profile, narrowed down by the player's choice.
struct PL_GOREPLUGIN_DLL plGoreRules
{
  bool m_bWounds = true;
  bool m_bLimbs = true;
  bool m_bHoles = true;
  bool m_bDamageAfterDeath = true;
  float m_fBlood = 1.0f; ///< scales the number of drops, 0 for none

  bool m_bReplaceBloodColor = false;
  plColorGammaUB m_BloodColor = plColorGammaUB(40, 40, 40);

  float m_fHoleDistance = 20.0f;
  plUInt32 m_uiMaxLooseLimbs = 32;
  plUInt32 m_uiMaxBloodMarks = 128;

  float m_fMist = 1.0f;         ///< scales the mist of strong hits, 0 for none
  float m_fMistDistance = 1.0f; ///< scales the distances of the profile

  static plGoreRules GetCurrent();

  /// What is allowed whatever this player chose. For characters that other players see as well.
  static plGoreRules GetForAllPlayers();

  static plGoreRules Combine(const plGorePlatformConfig& platform, plGoreLevel::Enum level);

  static void SetPlayerLevel(plGoreLevel::Enum level);
  static plGoreLevel::Enum GetPlayerLevel();
};

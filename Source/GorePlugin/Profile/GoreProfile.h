#pragma once

#include <GorePlugin/GoreDLL.h>

#include <Core/Utils/CustomData.h>
#include <Foundation/Math/Color8UNorm.h>

/// \brief What characters look like inside, and how much it takes to cut them up.
///
/// Created in the editor as a Custom Data asset of type plGoreProfile. The package has ready ones for humans, robots and
/// creatures, and a plain one without anything red. One profile fits every character of a kind, so a game usually needs one.
class PL_GOREPLUGIN_DLL plGoreProfile : public plCustomData
{
  PL_ADD_DYNAMIC_REFLECTION(plGoreProfile, plCustomData);

public:
  // look

  plString m_sFleshMaterial;                               ///< Drawn in holes and on stumps. Uses GoreFlesh.plShader.
  plColorGammaUB m_BloodColor = plColorGammaUB(110, 6, 8); ///< Drops and marks. Wounds take their colours from the material.
  float m_fBloodAmount = 1.0f;
  plHybridArray<plString, 4> m_BloodMarks; ///< Decals for drops that land. Tinted with the blood colour.
  plString m_sBloodPool;                   ///< Decal that grows under a body.

  // strength

  float m_fToughness = 1.0f; ///< Above 1, wounds are smaller and limbs hold longer.
  bool m_bLosesLimbs = true;
  bool m_bDiesWithoutLeg = true;
  bool m_bDiesWithoutHead = true;

  // mist, see plGoreMist

  float m_fMistAmount = 0.0f;       ///< How exaggerated strong hits at close range look. 0 turns the mist off, 1 is a lot.
  float m_fMistFullDistance = 2.0f; ///< Metres the shot travelled up to which all of it shows.
  float m_fMistEndDistance = 9.0f;  ///< Nothing of it is left from here on.
};

// Written out because the macro has no DLL export parameter, and game plugins load this resource too.
class PL_GOREPLUGIN_DLL plGoreProfileResource : public plCustomDataResource<plGoreProfile>
{
  PL_ADD_DYNAMIC_REFLECTION(plGoreProfileResource, plCustomDataResource<plGoreProfile>);
  PL_RESOURCE_DECLARE_COMMON_CODE(plGoreProfileResource);
};

using plGoreProfileResourceHandle = plTypedResourceHandle<plGoreProfileResource>;

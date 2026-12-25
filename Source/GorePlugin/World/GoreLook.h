#pragma once

#include <GorePlugin/Profile/GoreProfile.h>
#include <GorePlugin/Profile/GoreRules.h>

#include <Foundation/Types/RefCounted.h>
#include <Foundation/Types/SharedPtr.h>
#include <RendererCore/Declarations.h>

using plDecalResourceHandle = plTypedResourceHandle<class plDecalResource>;
using plMaterialResourceHandle = plTypedResourceHandle<class plMaterialResource>;

/// \brief A gore profile with its materials and decals, after the rules of the platform had their say. Shared by all
/// characters with that profile.
class PL_GOREPLUGIN_DLL plGoreLook : public plRefCounted
{
public:
  /// Never blocks. Returns nullptr while the profile loads; \a out_bFailed says that it can't be loaded.
  static plSharedPtr<const plGoreLook> Get(const plGoreProfileResourceHandle& hProfile, bool& out_bFailed);

  static void FreeAll();

  plGoreProfileResourceHandle m_hProfile;

  plMaterialResourceHandle m_hFlesh;
  plColorGammaUB m_BloodColor;
  float m_fBloodAmount = 1.0f;
  plHybridArray<plDecalResourceHandle, 4> m_BloodMarks;
  plDecalResourceHandle m_hBloodPool;

  float m_fToughness = 1.0f;
  bool m_bLosesLimbs = true;
  bool m_bDiesWithoutLeg = true;
  bool m_bDiesWithoutHead = true;

  /// The flesh material with light shining through it. Invalid while the flesh material loads, or if it is missing.
  plMaterialResourceHandle GetMistMaterial() const;

  float m_fMistAmount = 0.0f;
  float m_fMistFullDistance = 2.0f;
  float m_fMistEndDistance = 9.0f;

private:
  bool m_bReplacedBloodColor = false;
  plUInt32 m_uiProfileVersion = 0; ///< change counter of the resource
};

using plGoreLookPtr = plSharedPtr<const plGoreLook>;

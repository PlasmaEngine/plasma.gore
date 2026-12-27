#pragma once

#include <GorePlugin/GoreDLL.h>

#include <GameEngine/Animation/Skeletal/AnimatedMeshComponent.h>
#include <GameEngine/Animation/Skeletal/LodAnimatedMeshComponent.h>

/// \brief One mesh that moves with a character: a plAnimatedMeshComponent, or one level of detail of a
/// plLodAnimatedMeshComponent.
///
/// Only valid as long as the component stays where it is, so don't keep it.
class PL_GOREPLUGIN_DLL plGoreMeshSource
{
public:
  /// Not valid when the component is gone or has no such level.
  plGoreMeshSource(const plWorld& world, const plComponentHandle& hComponent, plUInt32 uiLod);

  bool IsValid() const { return m_pMesh != nullptr || m_pLods != nullptr; }

  const plRenderComponent& GetComponent() const;
  const plGameObject& GetOwner() const { return *GetComponent().GetOwner(); }

  /// The mesh asset, also when something else is drawn for it.
  plMeshResourceHandle GetMesh() const;

  /// Whether the views draw this level now. Always true for a mesh without levels.
  bool IsDrawn() const;

  /// From the pose into the world.
  plTransform GetGlobalTransform() const;
  const plTransform& GetRootTransform() const;

  const plSkinningState& GetSkinningState() const;
  plArrayPtr<const plShaderTransform> GetBones() const { return GetSkinningState().GetBoneTransformsForReading(); }
  const plMorphWeightState& GetMorphWeights() const;

  plColor GetColor() const;
  plVec4 GetCustomData() const;
  bool GetSkipGI() const;

  // a mesh with levels of detail has none of these
  plUInt32 GetMaterialOverrideCount() const { return m_pMesh != nullptr ? m_pMesh->GetMaterialOverrideCount() : 0; }
  plMaterialResourceHandle GetMaterialOverride(plUInt32 uiIndex) const { return m_pMesh->GetMaterial(uiIndex); }
  plEnum<plShadowCastMode> GetShadowCastMode() const { return m_pMesh != nullptr ? m_pMesh->GetShadowCastMode() : plEnum<plShadowCastMode>(); }
  bool GetEmissiveLighting() const { return m_pMesh == nullptr || m_pMesh->GetEmissiveLighting(); }

private:
  const plAnimatedMeshComponent* m_pMesh = nullptr;
  const plLodAnimatedMeshComponent* m_pLods = nullptr;
  plUInt32 m_uiLod = 0;
};

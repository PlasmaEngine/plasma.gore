#pragma once

#include <GorePlugin/Components/GoreMeshSource.h>

#include <RendererCore/Meshes/MeshComponentBase.h>

using plGoreSurfaceComponentManager = plComponentManager<class plGoreSurfaceComponent>;

/// \brief Draws a second skinned mesh in the pose of an animated mesh on the same object: the skin around cuts, or what is
/// seen inside them.
///
/// Created by plGoreComponent and only valid together with it. Never saved: it removes itself when a saved world brings it back.
class PL_GOREPLUGIN_DLL plGoreSurfaceComponent : public plMeshComponentBase
{
  PL_DECLARE_COMPONENT_TYPE(plGoreSurfaceComponent, plMeshComponentBase, plGoreSurfaceComponentManager);

  //////////////////////////////////////////////////////////////////////////
  // plComponent

protected:
  virtual void OnActivated() override;

  //////////////////////////////////////////////////////////////////////////
  // plMeshComponentBase

protected:
  virtual plTransform GetFinalGlobalTransform() const override;
  virtual plMeshRenderData* CreateRenderData(const plRenderDataManager* pRenderDataManager) const override;
  virtual plResult GetLocalBounds(plBoundingBoxSphere& ref_bounds, bool& ref_bAlwaysVisible, plMsgUpdateLocalBounds& ref_msg) override;
  virtual plUInt32 GetNumSkinningTransformsForRendering() const override;

  //////////////////////////////////////////////////////////////////////////
  // plGoreSurfaceComponent

public:
  plGoreSurfaceComponent();
  ~plGoreSurfaceComponent();

  /// \brief Takes pose, materials and colour from this mesh, and is drawn when that level of detail is. \a bFlesh surfaces
  /// keep their own material.
  void Follow(const plComponentHandle& hSource, plUInt32 uiLod, bool bFlesh);

private:
  void OnMsgExtractRenderData(plMsgExtractRenderData& ref_msg) const; // [ msg handler ]
  void OnMsgSetMeshMaterial(plMsgSetMeshMaterial& ref_msg);           // [ msg handler ]
  void OnMsgSetColor(plMsgSetColor& ref_msg);                         // [ msg handler ]

  plGoreMeshSource GetSource() const;

  plComponentHandle m_hSource;
  plUInt32 m_uiLod = 0;
  bool m_bFlesh = false;
};

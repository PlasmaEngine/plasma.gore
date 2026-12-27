#pragma once

#include <GorePlugin/World/GoreMist.h>

#include <Core/World/WorldModule.h>
#include <Foundation/Containers/Deque.h>
#include <RendererCore/Meshes/MeshResource.h>

class plPhysicsWorldModuleInterface;

/// \brief What gore leaves behind in a world: loose limbs, flying drops, marks and pools of blood. Keeps all of it within
/// its budget.
class PL_GOREPLUGIN_DLL plGoreWorldModule : public plWorldModule
{
  PL_DECLARE_WORLD_MODULE();
  PL_ADD_DYNAMIC_REFLECTION(plGoreWorldModule, plWorldModule);

public:
  plGoreWorldModule(plWorld* pWorld);
  ~plGoreWorldModule();

  virtual void Initialize() override;
  virtual void Deinitialize() override;

  /// New meshes cost the renderer time, so only this many characters change their shape in one frame.
  static constexpr plUInt32 s_uiSwapsPerFrame = 2;

  /// Removes all loose limbs and all blood, for example when a level starts over.
  void Clear();

  /// True when a character may change its meshes in this frame.
  bool TryTakeSwap();

  //////////////////////////////////////////////////////////////////////////
  // Loose limbs

  struct LooseLimb
  {
    struct Mesh
    {
      plMeshResourceHandle m_hMesh;
      plHybridArray<plMaterialResourceHandle, 4> m_Materials; ///< overrides, in the order of the material slots
      plColor m_Color = plColor::White;
      bool m_bFlesh = false;
    };

    plGoreLookPtr m_pLook;
    plHybridArray<Mesh, 4> m_Meshes;
    plHybridArray<plVec3, 48> m_Points; ///< The convex shape around them collides. In the space of the limb.

    plTransform m_Transform = plTransform::MakeIdentity();
    plVec3 m_vLinearVelocity = plVec3::MakeZero();
    plVec3 m_vAngularVelocity = plVec3::MakeZero();
    plUInt8 m_uiCollisionLayer = 0;

    // where it bleeds, in the space of the limb
    plVec3 m_vWound = plVec3::MakeZero();
    plVec3 m_vWoundNormal = plVec3::MakeZero();

    plComponentHandle m_hCharacter; ///< the plGoreComponent it comes from
  };

  /// Puts a limb into the world. The oldest one goes when there are too many.
  plGameObjectHandle AddLooseLimb(const LooseLimb& limb);

  //////////////////////////////////////////////////////////////////////////
  // Blood

  struct Spray
  {
    plVec3 m_vPosition = plVec3::MakeZero();
    plVec3 m_vDirection = plVec3::MakeAxisZ();
    plVec3 m_vVelocity = plVec3::MakeZero(); ///< of what bleeds
    float m_fDrops = 8.0f;                   ///< Before the amounts of profile and player are applied. A fraction is a chance.
    float m_fSpeed = 2.5f;                   ///< metres per second
    plAngle m_Spread = plAngle::MakeFromDegree(30.0f);
  };

  void AddSpray(const plGoreLookPtr& pLook, const Spray& spray);

  /// Blood that slowly spreads on the ground below a position. Returns false when there is no ground.
  bool AddPool(const plGoreLookPtr& pLook, const plVec3& vPosition, float fRadius);

  /// The cloud and the streaks of strong hits at close range.
  plGoreMist& GetMist() { return m_Mist; }

private:
  struct Drop
  {
    plVec3 m_vPosition;
    plVec3 m_vVelocity;
    plVec3 m_vChecked; ///< up to here nothing was in the way
    float m_fRadius;
    float m_fLife; ///< seconds
  };

  /// The drops of one look and the object that draws them.
  struct Drops
  {
    plGoreLookPtr m_pLook;
    plDynamicArray<Drop> m_Drops;
    plGameObjectHandle m_hObject;
    bool m_bDrawn = false;
  };

  struct Pool
  {
    plGameObjectHandle m_hObject;
    float m_fRadius = 0.5f;
    float m_fAge = 0.0f;
  };

  struct PlacedLimb
  {
    plGameObjectHandle m_hObject;
    plComponentHandle m_hCharacter;
    plGoreLookPtr m_pLook;
    plVec3 m_vWound;
    plVec3 m_vWoundNormal;
    plVec3 m_vMiddle; ///< where it was outside of floors and walls last
    plTime m_Created;
  };

  void Update(const UpdateContext& context);
  void UpdateDrops(Drops& ref_drops, float fTimeStep, const plGoreRules& rules);
  void DrawDrops(Drops& ref_drops);
  void UpdatePools(float fTimeStep);
  void UpdateLimbs(float fTimeStep, const plGoreRules& rules);
  void RemoveLimb(plUInt32 uiIndex);

  /// The hand of a body on the floor often starts a little inside the floor. Floors only stop what comes from above, so the
  /// limb would fall through. Returns how far it has to go up.
  plVec3 GetWayOutOfFloor(const LooseLimb& limb) const;

  void AddMark(const plGoreLook& look, const plVec3& vPosition, const plVec3& vNormal, const plVec3& vVelocity, float fRadius, const plGoreRules& rules);

  /// Turned toward where the drop flew. Any way round for a velocity of zero or straight into the surface.
  plGameObjectHandle AddDecal(const plDecalResourceHandle& hDecal, const plColorGammaUB& color, const plVec3& vPosition, const plVec3& vNormal, const plVec3& vVelocity, const plVec3& vExtents, float fSortOrder);
  plMeshResourceHandle GetDropMesh();

  plPhysicsWorldModuleInterface* m_pPhysics = nullptr;
  plMeshResourceHandle m_hDropMesh;

  plUInt32 m_uiFrame = 0;
  plUInt32 m_uiSwaps = 0;

  plDynamicArray<Drops> m_Drops;
  plDeque<plGameObjectHandle> m_Marks; ///< oldest first
  plDeque<Pool> m_Pools;
  plDeque<PlacedLimb> m_Limbs;
  plGoreMist m_Mist;
};

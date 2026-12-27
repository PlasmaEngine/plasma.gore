#pragma once

#include <GorePlugin/World/GoreLook.h>

#include <Core/World/World.h>
#include <Foundation/Math/Random.h>
#include <RendererCore/Meshes/MeshResource.h>

struct plMsgGoreHit;

/// \brief The exaggerated cloud and the streaks of blood that a strong hit at close range throws out.
///
/// Only something to look at: it never touches the character, the drops or the marks, and it draws from its own random
/// numbers, so all of those are the same with and without it. How much there is and up to which distance is in the gore
/// profile. Only the player setting "Full" shows it.
class PL_GOREPLUGIN_DLL plGoreMist
{
public:
  explicit plGoreMist(plWorld& ref_world);

  /// Of all characters together. The oldest puffs make room for new ones.
  static constexpr plUInt32 s_uiMaxPuffs = 96;

  /// How hard a hit is, from the size of its wound. 1 is enough to kill a person.
  static float GetImpact(const plMsgGoreHit& hit);

  /// 1 up to the profile's full distance, 0 from its end distance on.
  static float GetFalloff(const plGoreLook& look, float fDistance, const plGoreRules& rules);

  /// Impact, distance, profile and rules together. 0 for no mist at all.
  static float GetStrength(const plGoreLook& look, const plMsgGoreHit& hit, float fDistance, const plGoreRules& rules);

  /// \a hit is in world space. Without a range the distance to the camera counts.
  void Add(const plGoreLookPtr& pLook, const plMsgGoreHit& hit, const plVec3& vVelocity);

  void Update(float fTimeStep, const plVec3& vGravity);
  void Clear();

  /// Forgets everything without touching the world, which is about to go.
  void Forget() { m_Clouds.Clear(); }

  bool IsEmpty() const { return m_Clouds.IsEmpty(); }
  plUInt32 GetPuffCount() const;

  /// The largest distance of a puff from a position. 0 without puffs.
  float GetReach(const plVec3& vPosition) const;

private:
  enum class Kind : plUInt8
  {
    Haze,  ///< wide and thin
    Clump, ///< torn and thicker
    Streak ///< a jet that flies ahead
  };

  struct Puff
  {
    plVec3 m_vPosition;
    plVec3 m_vVelocity;
    float m_fRadius; ///< at the end of its life
    float m_fLife;   ///< seconds
    float m_fAge;    ///< seconds
    float m_fSeed;
    Kind m_Kind;
  };

  /// The puffs of one look and the object that draws them.
  struct Cloud
  {
    plGoreLookPtr m_pLook;
    plDynamicArray<Puff> m_Puffs;
    plGameObjectHandle m_hObject;
  };

  Cloud& GetCloud(const plGoreLookPtr& pLook);
  void MakeRoom(plUInt32 uiPuffs);
  static void Move(Cloud& ref_cloud, float fTimeStep, const plVec3& vGravity);
  void Draw(Cloud& ref_cloud);
  static plMeshResourceHandle GetMesh();

  plWorld& m_World;
  plRandom m_Random;
  plDynamicArray<Cloud> m_Clouds;
};

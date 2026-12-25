#pragma once

#include <GorePlugin/GoreMessages.h>

#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Types/Variant.h>

/// A wound, stored in the space of the joint it moves with. Fits every mesh and every pose of the character.
struct plGoreHit
{
  PL_DECLARE_POD_TYPE();

  plVec3 m_vPosition;
  plVec3 m_vDirection; ///< unit, into the body
  plVec3 m_vBlade;     ///< unit, or zero
  float m_fWidth;
  float m_fLength;
  float m_fDepth;
  plUInt16 m_uiJoint; ///< in the skeleton
  plUInt16 m_uiId;    ///< also the seed of its shape
  plUInt8 m_uiKind;   ///< plGoreWoundKind
  bool m_bHole;       ///< a real hole, otherwise painted on the skin
  bool m_bBreaksBone;
  plUInt8 m_uiPadding;
};

struct plGoreLostLimb
{
  PL_DECLARE_POD_TYPE();

  plVec3 m_vNormal;   ///< of the cut, toward the end of the limb. Zero for straight across.
  float m_fPosition;  ///< along the limb, 0..1
  plUInt16 m_uiJoint; ///< in the skeleton, at the near end of the limb
  plUInt16 m_uiId;
};

/// \brief Everything that happened to a character. What it looks like follows from this alone, on every machine.
class PL_GOREPLUGIN_DLL plGoreState
{
public:
  static constexpr plUInt32 MaxHits = 28;
  static constexpr plUInt32 MaxLostLimbs = 16;

  bool IsEmpty() const { return m_Hits.IsEmpty() && m_LostLimbs.IsEmpty(); }
  void Clear();

  plArrayPtr<const plGoreHit> GetHits() const { return m_Hits; }
  plArrayPtr<const plGoreLostLimb> GetLostLimbs() const { return m_LostLimbs; }
  bool HasLost(plUInt16 uiJoint) const;

  /// Adds a wound and gives it its number. The oldest one goes when there are too many.
  const plGoreHit& AddHit(const plGoreHit& hit);

  /// False when the limb is gone already.
  bool AddLostLimb(plGoreLostLimb limb);

  /// Removes wounds that only a lost limb had.
  template <typename Predicate>
  void RemoveHits(Predicate shouldRemove)
  {
    for (plUInt32 i = m_Hits.GetCount(); i-- > 0;)
    {
      if (shouldRemove(m_Hits[i]))
        m_Hits.RemoveAtAndCopy(i);
    }
  }

  /// Removes everything on joints that a skeleton with this many doesn't have.
  void RemoveUnknownJoints(plUInt32 uiJointCount);

  /// Whether wounds with the same number are the same wound in both states. Not so for another character or another save game.
  bool HasSameNumbersAs(const plGoreState& other) const;

  void Save(plDataBuffer& out_data) const;

  /// Fails, and leaves the state unchanged, for data that isn't a state.
  plResult Load(const plDataBuffer& data);

  bool operator==(const plGoreState& other) const;
  bool operator!=(const plGoreState& other) const { return !(*this == other); }

private:
  plUInt16 m_uiNextId = 1;
  plHybridArray<plGoreHit, 4> m_Hits;
  plHybridArray<plGoreLostLimb, 2> m_LostLimbs;
};

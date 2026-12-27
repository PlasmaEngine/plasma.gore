#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Character/GoreState.h>

#include <Foundation/Math/Float16.h>

namespace
{
  constexpr plUInt8 s_uiGoreStateVersion = 1;

  struct GoreStateHeader
  {
    PL_DECLARE_POD_TYPE();

    plUInt8 m_uiVersion;
    plUInt8 m_uiHits;
    plUInt8 m_uiLostLimbs;
    plUInt8 m_uiPadding;
    plUInt16 m_uiNextId;
  };

  struct GorePackedHit
  {
    PL_DECLARE_POD_TYPE();

    plUInt16 m_uiJoint;
    plUInt16 m_uiId;
    plFloat16 m_Position[3];
    plFloat16 m_Size[3];
    plInt8 m_Direction[3];
    plInt8 m_Blade[3];
    plUInt8 m_uiKind;
    plUInt8 m_uiFlags; ///< 1 = hole, 2 = breaks bone
  };

  struct GorePackedLimb
  {
    PL_DECLARE_POD_TYPE();

    plUInt16 m_uiJoint;
    plUInt16 m_uiId;
    plInt8 m_Normal[3];
    plUInt8 m_uiPosition;
  };

  static_assert(sizeof(GoreStateHeader) == 6);
  static_assert(sizeof(GorePackedHit) == 24);
  static_assert(sizeof(GorePackedLimb) == 8);

  plVec3 UnpackGoreUnit(const plInt8 (&packed)[3])
  {
    plVec3 v(packed[0], packed[1], packed[2]);
    v.NormalizeIfNotZero(plVec3::MakeZero()).IgnoreResult();
    return v;
  }

  /// Ends at numbers that give the same numbers again when they are unpacked and packed. Otherwise a state would change a
  /// little on its way from machine to machine.
  void PackGoreUnit(plVec3 v, plInt8 (&out_packed)[3])
  {
    out_packed[0] = out_packed[1] = out_packed[2] = 0;

    for (plUInt32 uiTry = 0; uiTry < 8; ++uiTry)
    {
      bool bSame = true;
      for (plUInt32 i = 0; i < 3; ++i)
      {
        const plInt8 iPacked = static_cast<plInt8>(plMath::RoundToInt(plMath::Clamp(v.GetData()[i], -1.0f, 1.0f) * 127.0f));
        bSame &= iPacked == out_packed[i];
        out_packed[i] = iPacked;
      }

      if (bSame)
        return;
      v = UnpackGoreUnit(out_packed);
    }
  }

  GorePackedHit PackGoreHit(const plGoreHit& hit)
  {
    GorePackedHit packed;
    packed.m_uiJoint = hit.m_uiJoint;
    packed.m_uiId = hit.m_uiId;
    for (plUInt32 i = 0; i < 3; ++i)
      packed.m_Position[i] = hit.m_vPosition.GetData()[i];
    packed.m_Size[0] = hit.m_fWidth;
    packed.m_Size[1] = hit.m_fLength;
    packed.m_Size[2] = hit.m_fDepth;
    PackGoreUnit(hit.m_vDirection, packed.m_Direction);
    PackGoreUnit(hit.m_vBlade, packed.m_Blade);
    packed.m_uiKind = hit.m_uiKind;
    packed.m_uiFlags = (hit.m_bHole ? 1 : 0) | (hit.m_bBreaksBone ? 2 : 0);
    return packed;
  }

  plGoreHit UnpackGoreHit(const GorePackedHit& packed)
  {
    plGoreHit hit;
    hit.m_vPosition.Set(packed.m_Position[0], packed.m_Position[1], packed.m_Position[2]);
    hit.m_vDirection = UnpackGoreUnit(packed.m_Direction);
    hit.m_vBlade = UnpackGoreUnit(packed.m_Blade);
    hit.m_fWidth = packed.m_Size[0];
    hit.m_fLength = packed.m_Size[1];
    hit.m_fDepth = packed.m_Size[2];
    hit.m_uiJoint = packed.m_uiJoint;
    hit.m_uiId = packed.m_uiId;
    hit.m_uiKind = packed.m_uiKind;
    hit.m_bHole = (packed.m_uiFlags & 1) != 0;
    hit.m_bBreaksBone = (packed.m_uiFlags & 2) != 0;
    hit.m_uiPadding = 0;
    return hit;
  }

  GorePackedLimb PackGoreLimb(const plGoreLostLimb& limb)
  {
    GorePackedLimb packed;
    packed.m_uiJoint = limb.m_uiJoint;
    packed.m_uiId = limb.m_uiId;
    PackGoreUnit(limb.m_vNormal, packed.m_Normal);
    packed.m_uiPosition = plMath::ColorFloatToByte(limb.m_fPosition);
    return packed;
  }

  plGoreLostLimb UnpackGoreLimb(const GorePackedLimb& packed)
  {
    plGoreLostLimb limb;
    limb.m_vNormal = UnpackGoreUnit(packed.m_Normal);
    limb.m_fPosition = plMath::ColorByteToFloat(packed.m_uiPosition);
    limb.m_uiJoint = packed.m_uiJoint;
    limb.m_uiId = packed.m_uiId;
    return limb;
  }

  template <typename T>
  bool ReadGoreItem(const plDataBuffer& data, plUInt32& inout_uiOffset, T& out_item)
  {
    if (inout_uiOffset + sizeof(T) > data.GetCount())
      return false;

    plMemoryUtils::RawByteCopy(&out_item, data.GetData() + inout_uiOffset, sizeof(T));
    inout_uiOffset += sizeof(T);
    return true;
  }

  template <typename T>
  void WriteGoreItem(plDataBuffer& ref_data, const T& item)
  {
    ref_data.PushBackRange(plMakeArrayPtr(reinterpret_cast<const plUInt8*>(&item), sizeof(T)));
  }

  bool IsGoreHitUsable(const plGoreHit& hit)
  {
    return hit.m_vPosition.IsValid() && plMath::IsFinite(hit.m_fWidth) && plMath::IsFinite(hit.m_fLength) && plMath::IsFinite(hit.m_fDepth) &&
           hit.m_fWidth > 0.0f && hit.m_fLength >= 0.0f && hit.m_fDepth > 0.0f && !hit.m_vDirection.IsZero() && hit.m_uiKind <= plGoreWoundKind::Blast;
  }

  bool IsSameGoreItem(const plGoreHit& a, const plGoreHit& b)
  {
    const GorePackedHit packedA = PackGoreHit(a), packedB = PackGoreHit(b);
    return plMemoryUtils::RawByteCompare(&packedA, &packedB, sizeof(packedA)) == 0;
  }

  bool IsSameGoreItem(const plGoreLostLimb& a, const plGoreLostLimb& b)
  {
    const GorePackedLimb packedA = PackGoreLimb(a), packedB = PackGoreLimb(b);
    return plMemoryUtils::RawByteCompare(&packedA, &packedB, sizeof(packedA)) == 0;
  }

  template <typename Item>
  bool HaveSameGoreNumbers(plArrayPtr<const Item> a, plArrayPtr<const Item> b)
  {
    for (const Item& itemA : a)
    {
      for (const Item& itemB : b)
      {
        if (itemA.m_uiId == itemB.m_uiId && !IsSameGoreItem(itemA, itemB))
          return false;
      }
    }
    return true;
  }
} // namespace

void plGoreState::Clear()
{
  m_Hits.Clear();
  m_LostLimbs.Clear();
}

bool plGoreState::HasLost(plUInt16 uiJoint) const
{
  for (const plGoreLostLimb& limb : m_LostLimbs)
  {
    if (limb.m_uiJoint == uiJoint)
      return true;
  }
  return false;
}

const plGoreHit& plGoreState::AddHit(const plGoreHit& hit)
{
  if (m_Hits.GetCount() >= MaxHits)
    m_Hits.RemoveAtAndCopy(0);

  // stored the way other machines get it, so all of them build the same shape
  plGoreHit& stored = m_Hits.ExpandAndGetRef();
  stored = UnpackGoreHit(PackGoreHit(hit));
  stored.m_uiId = m_uiNextId++;
  return stored;
}

bool plGoreState::AddLostLimb(plGoreLostLimb limb)
{
  if (HasLost(limb.m_uiJoint) || m_LostLimbs.GetCount() >= MaxLostLimbs)
    return false;

  limb.m_uiId = m_uiNextId++;
  m_LostLimbs.PushBack(UnpackGoreLimb(PackGoreLimb(limb)));
  return true;
}

void plGoreState::RemoveUnknownJoints(plUInt32 uiJointCount)
{
  RemoveHits([uiJointCount](const plGoreHit& hit)
    { return hit.m_uiJoint >= uiJointCount; });

  for (plUInt32 i = m_LostLimbs.GetCount(); i-- > 0;)
  {
    if (m_LostLimbs[i].m_uiJoint >= uiJointCount)
      m_LostLimbs.RemoveAtAndCopy(i);
  }
}

bool plGoreState::HasSameNumbersAs(const plGoreState& other) const
{
  return HaveSameGoreNumbers(GetHits(), other.GetHits()) && HaveSameGoreNumbers(GetLostLimbs(), other.GetLostLimbs());
}

void plGoreState::Save(plDataBuffer& out_data) const
{
  out_data.Clear();
  if (IsEmpty())
    return;

  GoreStateHeader header;
  header.m_uiVersion = s_uiGoreStateVersion;
  header.m_uiHits = static_cast<plUInt8>(m_Hits.GetCount());
  header.m_uiLostLimbs = static_cast<plUInt8>(m_LostLimbs.GetCount());
  header.m_uiPadding = 0;
  header.m_uiNextId = m_uiNextId;

  out_data.Reserve(sizeof(GoreStateHeader) + m_Hits.GetCount() * sizeof(GorePackedHit) + m_LostLimbs.GetCount() * sizeof(GorePackedLimb));
  WriteGoreItem(out_data, header);
  for (const plGoreHit& hit : m_Hits)
    WriteGoreItem(out_data, PackGoreHit(hit));
  for (const plGoreLostLimb& limb : m_LostLimbs)
    WriteGoreItem(out_data, PackGoreLimb(limb));
}

plResult plGoreState::Load(const plDataBuffer& data)
{
  if (data.IsEmpty())
  {
    Clear();
    return PL_SUCCESS;
  }

  plUInt32 uiOffset = 0;
  GoreStateHeader header;
  if (!ReadGoreItem(data, uiOffset, header) || header.m_uiVersion != s_uiGoreStateVersion || header.m_uiHits > MaxHits || header.m_uiLostLimbs > MaxLostLimbs)
    return PL_FAILURE;

  plGoreState loaded;
  loaded.m_uiNextId = header.m_uiNextId;

  for (plUInt32 i = 0; i < header.m_uiHits; ++i)
  {
    GorePackedHit packed;
    if (!ReadGoreItem(data, uiOffset, packed))
      return PL_FAILURE;

    const plGoreHit hit = UnpackGoreHit(packed);
    if (!IsGoreHitUsable(hit))
      return PL_FAILURE;
    loaded.m_Hits.PushBack(hit);
  }

  for (plUInt32 i = 0; i < header.m_uiLostLimbs; ++i)
  {
    GorePackedLimb packed;
    if (!ReadGoreItem(data, uiOffset, packed))
      return PL_FAILURE;
    loaded.m_LostLimbs.PushBack(UnpackGoreLimb(packed));
  }

  *this = loaded;
  return PL_SUCCESS;
}

bool plGoreState::operator==(const plGoreState& other) const
{
  if (m_Hits.GetCount() != other.m_Hits.GetCount() || m_LostLimbs.GetCount() != other.m_LostLimbs.GetCount())
    return false;

  for (plUInt32 i = 0; i < m_Hits.GetCount(); ++i)
  {
    if (!IsSameGoreItem(m_Hits[i], other.m_Hits[i]))
      return false;
  }

  for (plUInt32 i = 0; i < m_LostLimbs.GetCount(); ++i)
  {
    if (!IsSameGoreItem(m_LostLimbs[i], other.m_LostLimbs[i]))
      return false;
  }

  return true;
}

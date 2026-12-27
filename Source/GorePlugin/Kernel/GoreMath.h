#pragma once

#include <GorePlugin/Kernel/GoreTypes.h>

#include <Foundation/Math/Math.h>

/// Small geometry helpers of the cutter.
struct PL_GOREPLUGIN_DLL plGoreMath
{
  /// Smooth value noise in -1..1.
  static float Noise(const plVec3& vPosition);

  /// Two octaves of noise that make a torn edge, about -1.5..1.5. fScale is the size of the character relative to a human.
  static float TornEdge(const plVec3& vPosition, float fScale);

  PL_ALWAYS_INLINE static float SegmentDistance(const plVec3& p, const plVec3& a, const plVec3& b)
  {
    const plVec3 ab = b - a;
    const float fLengthSqr = ab.GetLengthSquared();
    const float t = fLengthSqr < 1e-12f ? 0.0f : plMath::Clamp((p - a).Dot(ab) / fLengthSqr, 0.0f, 1.0f);

    return (p - (a + ab * t)).GetLength();
  }

  static float TriangleDistanceSquared(const plVec3& p, const plVec3& a, const plVec3& b, const plVec3& c);

  /// Two unit vectors that span the plane with this normal.
  static void MakeBasis(const plVec3& vNormal, plVec3& out_vU, plVec3& out_vV);

  PL_ALWAYS_INLINE static plVec3 SafeNormalized(plVec3 v, const plVec3& vFallback)
  {
    return v.NormalizeIfNotZero(vFallback).Succeeded() ? v : vFallback;
  }

  PL_ALWAYS_INLINE static plUInt64 EdgeKey(plUInt32 a, plUInt32 b)
  {
    return a < b ? (plUInt64(a) << 32 | b) : (plUInt64(b) << 32 | a);
  }

  /// The point between two vertices, with the strongest four bones and three source vertices of both.
  static plGoreVertex Mix(const plGoreVertex& a, const plGoreVertex& b, float t);
};

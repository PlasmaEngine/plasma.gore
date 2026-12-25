#pragma once

// A puff of mist or a streak of spray: a torn cloud inside a ball, looked at along the view ray. The instance colour says
// which one it is, see plGoreMist::Draw.

#include <Shaders/Materials/Gore/GoreNoise.h>
#include <Shaders/Materials/Gore/GoreTypes.h>

struct plGorePuff
{
  float Seed;
  float Age;   // 0 = new, 1 = gone
  float Solid; // 0 = haze, 0.5 = clump, 1 = streak
};

plGorePuff GorePuffFromInstance(float4 vColor)
{
  plGorePuff puff;
  puff.Seed = vColor.r;
  puff.Age = vColor.g;
  puff.Solid = vColor.b;
  return puff;
}

// Through the inverse of a transform that turns and stretches, for directions and for positions relative to its place.
float3 GoreToBall(float3x3 mToWorld, float3 v)
{
  const float3 vX = mToWorld._m00_m10_m20;
  const float3 vY = mToWorld._m01_m11_m21;
  const float3 vZ = mToWorld._m02_m12_m22;
  return float3(dot(v, vX) / dot(vX, vX), dot(v, vY) / dot(vY, vY), dot(v, vZ) / dot(vZ, vZ));
}

// vPoint is on the ball, vRay the direction of view, both in the space where the ball has the radius 1.
plGoreSurfaceData GoreMist(float3 vBlood, plGorePuff puff, float3 vPoint, float3 vRay)
{
  // Where the ray gets closest to the middle. Nothing is left from 0.9 on, so the corners of the mesh never show.
  const float3 vClosest = vPoint - vRay * dot(vPoint, vRay);
  const float fBody = saturate(1.0 - dot(vClosest, vClosest) / 0.81);

  const float3 vOffset = float3(puff.Seed * 61.7, 13.1 - puff.Seed * 23.3, puff.Seed * 97.9 - puff.Age * 0.7);
  const float fLumps = GoreNoise(vClosest * 1.6 + vOffset).w;
  const float fShreds = GoreNoise(vClosest * 4.1 - vOffset.zxy).w;
  const float fNoise = fLumps * 0.62 + fShreds * 0.38 - 0.5;

  // The older it is, the more of it the holes eat.
  const float fDensity = fBody * 1.7 + fNoise * lerp(3.0, 1.6, puff.Solid) - 0.25 - puff.Age * lerp(1.2, 0.7, puff.Solid);
  const float fDark = saturate(fDensity) * min(1.0, 0.35 + puff.Solid);

  plGoreSurfaceData result;
  result.Color = min(vBlood * lerp(4.2, 1.7, fDark), 0.9);
  result.Roughness = 0.9;
  result.Occlusion = 1.0;
  result.Coverage = smoothstep(0.0, lerp(1.1, 0.2, puff.Solid), fDensity) * saturate(fBody * 4.0) * min(1.0, 0.42 + puff.Solid);
  result.Metal = 0.0;
  result.Glow = 1.0;
  result.Bump = float3(0.0, 0.0, 0.0);
  return result;
}

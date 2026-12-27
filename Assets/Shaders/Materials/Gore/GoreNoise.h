#pragma once

// Gradient noise with its analytic derivative, used by GoreSurface.h in place of textures.

uint GoreHashBits(int3 vCell)
{
  uint3 q = uint3(vCell) * uint3(1597334673u, 3812015801u, 2798796415u);
  uint n = (q.x ^ q.y ^ q.z) * 1597334673u;
  n = (n ^ (n >> 15u)) * 2246822519u;
  return n ^ (n >> 13u);
}

// 0..1
float GoreHash(int3 vCell)
{
  return float(GoreHashBits(vCell) >> 8u) * (1.0 / 16777215.0);
}

// The slope of a grid corner (xyz) and its height at vOffset from the corner (w).
float4 GoreNoiseCorner(int3 vCell, float3 vOffset)
{
  const uint n = GoreHashBits(vCell);
  const float3 vSlope = float3(float(n & 1023u), float((n >> 10u) & 1023u), float((n >> 20u) & 1023u)) * (2.3 / 1023.0) - 1.15;
  return float4(vSlope, dot(vSlope, vOffset));
}

// xyz = gradient, w = value: 0..1, mostly 0.25..0.75.
float4 GoreNoise(float3 p)
{
  const float3 vFloor = floor(p);
  const int3 c = int3(vFloor);
  const float3 f = p - vFloor;

  const float4 n000 = GoreNoiseCorner(c, f);
  const float4 n100 = GoreNoiseCorner(c + int3(1, 0, 0), f - float3(1.0, 0.0, 0.0));
  const float4 n010 = GoreNoiseCorner(c + int3(0, 1, 0), f - float3(0.0, 1.0, 0.0));
  const float4 n110 = GoreNoiseCorner(c + int3(1, 1, 0), f - float3(1.0, 1.0, 0.0));
  const float4 n001 = GoreNoiseCorner(c + int3(0, 0, 1), f - float3(0.0, 0.0, 1.0));
  const float4 n101 = GoreNoiseCorner(c + int3(1, 0, 1), f - float3(1.0, 0.0, 1.0));
  const float4 n011 = GoreNoiseCorner(c + int3(0, 1, 1), f - float3(0.0, 1.0, 1.0));
  const float4 n111 = GoreNoiseCorner(c + int3(1, 1, 1), f - float3(1.0, 1.0, 1.0));

  const float3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
  const float3 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);

  const float4 x00 = lerp(n000, n100, u.x);
  const float4 x10 = lerp(n010, n110, u.x);
  const float4 x01 = lerp(n001, n101, u.x);
  const float4 x11 = lerp(n011, n111, u.x);
  const float4 y0 = lerp(x00, x10, u.y);
  const float4 y1 = lerp(x01, x11, u.y);
  const float4 vBlend = lerp(y0, y1, u.z);

  const float3 vAcross = float3(lerp(lerp(n100.w - n000.w, n110.w - n010.w, u.y), lerp(n101.w - n001.w, n111.w - n011.w, u.y), u.z),
                                lerp(x10.w - x00.w, x11.w - x01.w, u.z),
                                y1.w - y0.w);

  return float4(vBlend.xyz + du * vAcross, saturate(vBlend.w + 0.5));
}

// Noise with fFrequency cells per unit. It fades to its mean where a cell gets smaller than the pixel, whose size in the
// same units is fPixel.
float4 GoreNoise(float3 p, float fFrequency, float fPixel)
{
  float4 vResult = float4(0.0, 0.0, 0.0, 0.5);
  float fFade = saturate(2.0 - 2.5 * fPixel * fFrequency);

  [branch]
  if (fFade > 0.0)
  {
    vResult = GoreNoise(p * fFrequency);
    vResult.xyz *= fFrequency * fFade;
    vResult.w = lerp(0.5, vResult.w, fFade);
  }

  return vResult;
}

// Noise drawn out into strands. They run between the up and the side axis of the bind pose, so a cut through a limb shows
// their ends and the wall of a hole shows their length.
float4 GoreStrandNoise(float3 p, float fFrequency, float fPixel)
{
  const float3 vAcross1 = float3(0.0, 0.7743, -0.6328);
  const float3 vAcross2 = float3(-0.9798, 0.1266, 0.1549);
  const float3 vAlong = float3(0.2, 0.62, 0.7587);
  const float fStretch = 0.14;

  float3 q = float3(dot(p, vAcross1), dot(p, vAcross2), dot(p, vAlong) * fStretch);
  float4 vNoise = GoreNoise(q, fFrequency, fPixel);

  vNoise.xyz = vNoise.x * vAcross1 + vNoise.y * vAcross2 + vNoise.z * fStretch * vAlong;
  return vNoise;
}

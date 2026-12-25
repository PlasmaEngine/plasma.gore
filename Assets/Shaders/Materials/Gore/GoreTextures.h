#pragma once

// Textures of the flesh material, placed by position because the flesh mesh has no texture coordinates. Red and green hold
// the slope along x and y, 0.5 is flat; blue holds the height. Tools/MakeGoreTextures.py makes them from height maps.

Texture2D MuscleAcross BIND_GROUP(BG_MATERIAL);
SamplerState MuscleAcross_AutoSampler BIND_GROUP(BG_MATERIAL);

Texture2D MuscleAlong BIND_GROUP(BG_MATERIAL);
SamplerState MuscleAlong_AutoSampler BIND_GROUP(BG_MATERIAL);

Texture2D FatTexture BIND_GROUP(BG_MATERIAL);
SamplerState FatTexture_AutoSampler BIND_GROUP(BG_MATERIAL);

Texture2D BoneTexture BIND_GROUP(BG_MATERIAL);
SamplerState BoneTexture_AutoSampler BIND_GROUP(BG_MATERIAL);

Texture2D MarrowTexture BIND_GROUP(BG_MATERIAL);
SamplerState MarrowTexture_AutoSampler BIND_GROUP(BG_MATERIAL);

Texture2D BurntTexture BIND_GROUP(BG_MATERIAL);
SamplerState BurntTexture_AutoSampler BIND_GROUP(BG_MATERIAL);

// A place on the surface of the flesh, in metres.
struct plGorePlace
{
  float3 Position;
  float3 Dx; // change of Position to the next pixel
  float3 Dy;
  float3 Facing; // how much of the texture that looks along x, y and z shows, adds up to 1
  float Pixel;   // size of a pixel
};

plGorePlace GoreMovePlace(plGorePlace place, float3 vOffset)
{
  place.Position += vOffset;
  return place;
}

// Textures change over within a narrow band, so they are seldom seen through each other.
float3 GoreFacing(float3 vNormal)
{
  float3 vFacing = vNormal * vNormal;
  vFacing *= vFacing;
  vFacing = max(vFacing * vFacing - 0.004, 0.0);
  return vFacing / max(vFacing.x + vFacing.y + vFacing.z, 1.0e-6);
}

// The normal of the pixel in the bind pose, from its normal in the world. The surface moves rigidly from one to the other, so
// a direction keeps its parts along the steps to the next pixels.
float3 GoreBindNormal(float3 vNormal, float3 vWorldDx, float3 vWorldDy, float3 vDx, float3 vDy)
{
  const float fXX = dot(vWorldDx, vWorldDx);
  const float fXY = dot(vWorldDx, vWorldDy);
  const float fYY = dot(vWorldDy, vWorldDy);
  const float fDet = fXX * fYY - fXY * fXY;

  const float3 vWorldFace = cross(vWorldDx, vWorldDy);
  const float3 vFace = cross(vDx, vDy);
  const float3 vBindFace = vFace / max(length(vFace), 1.0e-20);

  // a surface seen edge on
  if (fDet <= 1.0e-6 * fXX * fYY)
    return vBindFace;

  const float fAlongX = dot(vNormal, vWorldDx);
  const float fAlongY = dot(vNormal, vWorldDy);

  return ((fAlongX * fYY - fAlongY * fXY) * vDx + (fAlongY * fXX - fAlongX * fXY) * vDy) / fDet + vBindFace * (dot(vNormal, vWorldFace) / max(length(vWorldFace), 1.0e-20));
}

// xyz = slope, w = height: 0..1 with a mean of one half.
float4 GoreTexel(Texture2D tex, SamplerState sam, float3 vAxisU, float3 vAxisV, plGorePlace place, float fTiles)
{
  const float2 uv = float2(dot(place.Position, vAxisU), dot(place.Position, vAxisV)) * fTiles;
  const float2 vDx = float2(dot(place.Dx, vAxisU), dot(place.Dx, vAxisV)) * fTiles;
  const float2 vDy = float2(dot(place.Dy, vAxisU), dot(place.Dy, vAxisV)) * fTiles;

  const float3 vTexel = tex.SampleGrad(sam, uv, vDx, vDy).xyz;
  const float2 vSlope = vTexel.xy * 2.0 - 1.0;
  return float4(vSlope.x * vAxisU + vSlope.y * vAxisV, vTexel.z);
}

// The texture on every side. fTiles is the number of repeats per metre.
float4 GoreTexture(Texture2D tex, SamplerState sam, plGorePlace place, float fTiles)
{
  float4 vResult = float4(0.0, 0.0, 0.0, 0.0);

  [branch]
  if (place.Facing.x > 0.0)
    vResult += GoreTexel(tex, sam, float3(0.0, 1.0, 0.0), float3(0.0, 0.0, 1.0), place, fTiles) * place.Facing.x;

  [branch]
  if (place.Facing.y > 0.0)
    vResult += GoreTexel(tex, sam, float3(1.0, 0.0, 0.0), float3(0.0, 0.0, 1.0), GoreMovePlace(place, float3(0.013, 0.0, 0.037)), fTiles) * place.Facing.y;

  [branch]
  if (place.Facing.z > 0.0)
    vResult += GoreTexel(tex, sam, float3(1.0, 0.0, 0.0), float3(0.0, 1.0, 0.0), GoreMovePlace(place, float3(0.029, 0.017, 0.0)), fTiles) * place.Facing.z;

  return vResult;
}

// Muscle: a cut through a limb shows the ends of the strands, a wall that looks forwards or backwards shows their length. The
// strands run like those of GoreStrandNoise.
float4 GoreMuscleTexture(plGorePlace place)
{
  const float fAcross = 1.0 / 0.085;
  const float fAlong = 1.0 / 0.07;

  float4 vResult = float4(0.0, 0.0, 0.0, 0.0);

  [branch]
  if (place.Facing.x > 0.0)
    vResult += GoreTexel(MuscleAlong, MuscleAlong_AutoSampler, float3(0.0, 0.7743, -0.6328), float3(0.0, 0.6328, 0.7743), place, fAlong) * place.Facing.x;

  [branch]
  if (place.Facing.y > 0.0)
    vResult += GoreTexel(MuscleAcross, MuscleAcross_AutoSampler, float3(1.0, 0.0, 0.0), float3(0.0, 0.0, 1.0), GoreMovePlace(place, float3(0.013, 0.0, 0.037)), fAcross) * place.Facing.y;

  [branch]
  if (place.Facing.z > 0.0)
    vResult += GoreTexel(MuscleAcross, MuscleAcross_AutoSampler, float3(1.0, 0.0, 0.0), float3(0.0, 1.0, 0.0), GoreMovePlace(place, float3(0.029, 0.017, 0.0)), fAcross) * place.Facing.z;

  return vResult;
}

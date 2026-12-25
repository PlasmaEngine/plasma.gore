#pragma once

// What a triangle shows: plGoreSurface in GorePlugin/Kernel/GoreTypes.h.
#define GORE_PUNCTURE 0
#define GORE_SLASH 1
#define GORE_BLAST 2
#define GORE_SOAK 3
#define GORE_FLESH 4
#define GORE_BONE 5
#define GORE_DROP 6
#define GORE_MIST 7

// Where the kinds start in TexCoord0.x: plGoreSurface::ToTexCoord. Ordinary texture coordinates stay below.
#define GORE_KIND_BASE 16

// Negative for a mesh that carries no wound data.
int GoreKind(float2 vTexCoord)
{
  return int(round(vTexCoord.x)) - GORE_KIND_BASE;
}

struct plGoreSurfaceData
{
  float3 Color;
  float Roughness;
  float Occlusion;
  float Coverage; // 0 = the skin below shows
  float Metal;    // how much of the material's Metallic applies
  float Glow;     // how much of the material's Glow applies
  float3 Bump;    // gradient of the height in metres, per unit of plGorePoint::Position
};

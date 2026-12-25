#pragma once

// The look of flesh, bone and blood, from what the vertices of the flesh mesh carry. The fine structure of muscle, fat, bone
// and burnt skin comes from the textures of the material or, without them, from noise.

#include <Shaders/Materials/Gore/GoreNoise.h>
#include <Shaders/Materials/Gore/GoreTextures.h>
#include <Shaders/Materials/Gore/GoreTypes.h>

struct plGoreStyle
{
  float3 Flesh;
  float3 Fat;
  float3 Bone;
  float3 Blood;
  float Wetness;
  float Detail;
  bool Textures;
};

struct plGorePoint
{
  float3 Position; // metres from the wound's centre, or wound radii for the painted kinds
  float3 Dx;       // change of Position to the next pixel
  float3 Dy;
  float3 Facing;   // of the surface in the bind pose, not for the painted kinds: GoreFacing()
  float Pixel;     // size of a pixel in the units of Position
  float Unit;      // metres per unit of Position
  float Value;     // seed of the painted kinds and the drops, else 1 at the skin and 0 deep inside
  float Fresh;     // 1 = just hit, 0 = dried
};

plGorePlace GorePlaceInside(plGorePoint pt)
{
  plGorePlace place;
  place.Position = pt.Position;
  place.Dx = pt.Dx;
  place.Dy = pt.Dy;
  place.Facing = pt.Facing;
  place.Pixel = pt.Pixel;
  return place;
}

// Raw flesh that shows in a painted wound. vStretch only changes the pattern, fMetres is its size.
plGorePlace GorePlaceOnSkin(plGorePoint pt, float3 vStretch, float3 vOffset, float fMetres)
{
  plGorePlace place;
  place.Position = pt.Position * vStretch * fMetres + vOffset;
  place.Dx = pt.Dx * vStretch * fMetres;
  place.Dy = pt.Dy * vStretch * fMetres;
  place.Facing = float3(0.0, 0.0, 1.0);
  place.Pixel = pt.Pixel * fMetres;
  return place;
}

float3 GoreSeedOffset(float fSeed)
{
  return float3(fSeed * 61.7, 13.1 - fSeed * 23.3, fSeed * 97.9);
}

// Contrast of a pattern: 1 is the full pattern, Detail = 0 leaves the flat colour.
float GoreVary(plGoreStyle style, float fLow, float fHigh, float fPattern)
{
  return lerp(1.0, lerp(fLow, fHigh, fPattern), style.Detail);
}

float3 GoreBloodColor(plGoreStyle style, float fThickness, float fFresh)
{
  return style.Blood * GoreVary(style, 1.25, 0.55, fThickness) * lerp(0.4, 1.0, fFresh);
}

float GoreBloodRoughness(plGoreStyle style, float fThickness, float fFresh)
{
  return lerp(0.62, lerp(0.34, 0.1, fThickness), style.Wetness * fFresh);
}

// Raw muscle: strands in bundles, thin pale sheaths between the bundles, blood gathered in the low spots. fDepth is 0 near
// the skin and 1 deep inside.
plGoreSurfaceData GoreMuscle(plGoreStyle style, plGorePoint pt, plGorePlace place, float fDepth)
{
  const float4 vBroad = GoreNoise(place.Position, 75.0, place.Pixel);

  float fHeight;   // of the strands
  float fContrast; // brightness of the strands, 1 on average
  float fSheath;
  float fGutter; // blood gathers between the strands
  float3 vBump;  // slope in metres per metre

  [branch]
  if (style.Textures)
  {
    const float4 vStrand = GoreMuscleTexture(place);

    fHeight = vStrand.w;
    fContrast = GoreVary(style, 0.3, 1.7, vStrand.w);
    fSheath = smoothstep(0.66, 0.95, vStrand.w) * 1.5;
    fGutter = (1.0 - vStrand.w) * 0.12;
    vBump = vStrand.xyz * 0.8;
  }
  else
  {
    const float4 vBundle = GoreStrandNoise(place.Position + vBroad.xyz * 0.00002, 210.0, place.Pixel);
    const float4 vStrand = GoreStrandNoise(place.Position, 950.0, place.Pixel);

    fHeight = vStrand.w;
    fContrast = GoreVary(style, 0.35, 1.55, vStrand.w) * GoreVary(style, 0.65, 1.3, vBundle.w);
    fSheath = (1.0 - smoothstep(0.0, 0.07, abs(vBundle.w - 0.5))) * smoothstep(0.35, 0.65, vBroad.w);
    fGutter = (0.5 - abs(vBundle.w - 0.5)) * 0.2;
    vBump = vStrand.xyz * 0.00028 + vBundle.xyz * 0.0013;
  }

  const float fFilm = smoothstep(0.42, 0.72, vBroad.w * 0.75 + fGutter + fDepth * 0.25) * style.Wetness;

  float3 vColor = style.Flesh * fContrast;
  vColor = lerp(vColor, style.Fat * 0.35 + style.Flesh * 0.75, fSheath * 0.3 * style.Detail);
  vColor = lerp(vColor, style.Blood * 0.75, fFilm * 0.6);
  vColor *= GoreVary(style, 1.0, 0.3, fDepth);

  plGoreSurfaceData result;
  result.Color = vColor * lerp(0.45, 1.0, pt.Fresh);
  result.Roughness = lerp(0.68, lerp(0.38, 0.13, fFilm), style.Wetness * lerp(0.15, 1.0, pt.Fresh));
  result.Occlusion = lerp(0.8, 1.0, fHeight) * lerp(1.0, 0.45, fDepth);
  result.Coverage = 1.0;
  result.Metal = 1.0 - fFilm;
  result.Glow = saturate(fSheath * 0.6 + fDepth * 0.8);
  result.Bump = vBump * (1.0 - 0.65 * fFilm) * style.Detail;
  return result;
}

// Fat below the skin: round lobes, stained by the blood that runs over them.
void GoreAddFat(inout plGoreSurfaceData ref_surface, plGoreStyle style, plGorePoint pt, plGorePlace place, float fAmount)
{
  [branch]
  if (fAmount <= 0.0)
    return;

  float4 vLobe; // xyz = slope in metres per metre

  [branch]
  if (style.Textures)
  {
    vLobe = GoreTexture(FatTexture, FatTexture_AutoSampler, place, 1.0 / 0.03);
    vLobe.xyz *= 0.6;
  }
  else
  {
    vLobe = GoreNoise(place.Position, 430.0, place.Pixel);
    vLobe.xyz *= 0.0007;
  }

  const float4 vStain = GoreNoise(place.Position + float3(3.7, 1.9, 8.3), 140.0, place.Pixel);

  const float fStain = smoothstep(0.35, 0.75, vStain.w + (0.5 - vLobe.w) * 0.35) * style.Wetness;
  const float3 vFat = lerp(style.Fat * GoreVary(style, 0.6, 1.12, vLobe.w), style.Blood * 1.2 + style.Fat * 0.12, fStain * 0.8);

  ref_surface.Color = lerp(ref_surface.Color, vFat * lerp(0.6, 1.0, pt.Fresh), fAmount);
  ref_surface.Roughness = lerp(ref_surface.Roughness, lerp(0.6, 0.24, style.Wetness * pt.Fresh), fAmount);
  ref_surface.Occlusion = lerp(ref_surface.Occlusion, lerp(0.8, 1.0, vLobe.w), fAmount);
  ref_surface.Metal *= 1.0 - fAmount;
  ref_surface.Glow *= 1.0 - fAmount;
  ref_surface.Bump = lerp(ref_surface.Bump, vLobe.xyz * style.Detail, fAmount);
}

// The wall of a hole or the face of a stump: the edge of the skin, the fat below it, then muscle.
plGoreSurfaceData GoreFlesh(plGoreStyle style, plGorePoint pt)
{
  const plGorePlace place = GorePlaceInside(pt);
  const float fDepth = smoothstep(0.9, 0.05, pt.Value);
  plGoreSurfaceData result = GoreMuscle(style, pt, place, fDepth);

  // The layers wander, but the skin always closes the rim.
  const float4 vWander = GoreNoise(pt.Position + float3(0.31, 0.77, 0.13), 110.0, pt.Pixel);
  const float fLayer = pt.Value + (vWander.w - 0.5) * 0.16 * saturate((1.0 - pt.Value) * 12.0);

  const float fFat = smoothstep(0.86, 0.885, fLayer);
  const float fSkin = smoothstep(0.965, 0.985, fLayer);

  GoreAddFat(result, style, pt, place, fFat);

  const float3 vSkin = lerp(style.Fat, style.Flesh, 0.3) * lerp(0.65, 1.0, pt.Fresh);
  result.Color = lerp(result.Color, vSkin, fSkin * 0.85);
  result.Roughness = lerp(result.Roughness, 0.5, fSkin);
  return result;
}

// A broken bone: a hard pale shell around spongy marrow, with blood on it.
plGoreSurfaceData GoreBone(plGoreStyle style, plGorePoint pt)
{
  const float4 vBroad = GoreNoise(pt.Position + float3(5.1, 2.3, 7.7), 130.0, pt.Pixel);
  const float fShell = smoothstep(0.62, 0.7, pt.Value + (vBroad.w - 0.5) * 0.12);

  float4 vGrain; // xyz = slope in metres per metre
  float4 vPore;

  [branch]
  if (style.Textures)
  {
    const plGorePlace place = GorePlaceInside(pt);
    vGrain = GoreTexture(BoneTexture, BoneTexture_AutoSampler, place, 1.0 / 0.06);
    vPore = GoreTexture(MarrowTexture, MarrowTexture_AutoSampler, place, 1.0 / 0.036);
    vGrain.xyz *= 0.3 * fShell;
    vPore.xyz *= 1.1;
  }
  else
  {
    vGrain = GoreStrandNoise(pt.Position, 1100.0, pt.Pixel);
    vPore = GoreNoise(pt.Position, 780.0, pt.Pixel);
    vGrain.xyz *= 0.00012;
    vPore.xyz *= 0.0011;
  }

  const float fPit = smoothstep(0.56, 0.36, vPore.w) * (1.0 - fShell);
  const float fStain = smoothstep(0.4, 0.66, vBroad.w + (vGrain.w - 0.5) * 0.3 + pt.Fresh * 0.06) * style.Wetness;

  const float3 vShell = style.Bone * GoreVary(style, 0.75, 1.08, vGrain.w);
  const float3 vMarrow = lerp(style.Bone * 0.55, style.Flesh * 0.7, 0.45) * GoreVary(style, 1.1, 0.18, fPit);
  float3 vColor = lerp(vMarrow, vShell, fShell);
  vColor = lerp(vColor, style.Blood * 0.8 + vColor * 0.08, fStain * lerp(0.85, 0.75, fShell));

  plGoreSurfaceData result;
  result.Color = vColor * lerp(0.6, 1.0, pt.Fresh);
  result.Roughness = lerp(lerp(0.6, 0.42, fShell), GoreBloodRoughness(style, 0.6, pt.Fresh), fStain);
  result.Occlusion = lerp(1.0, 0.45, fPit) * lerp(0.75, 1.0, smoothstep(0.0, 0.6, pt.Value));
  result.Coverage = 1.0;
  result.Metal = 1.0 - fStain;
  result.Glow = fPit * 0.5;
  result.Bump = (vPore.xyz * (1.0 - fShell) + vGrain.xyz) * (1.0 - 0.6 * fStain) * style.Detail;
  return result;
}

plGoreSurfaceData GoreDrop(plGoreStyle style, plGorePoint pt)
{
  const float4 vRipple = GoreNoise(pt.Position + GoreSeedOffset(pt.Value), 240.0, pt.Pixel);

  plGoreSurfaceData result;
  result.Color = GoreBloodColor(style, vRipple.w, pt.Fresh);
  result.Roughness = GoreBloodRoughness(style, 0.9, pt.Fresh);
  result.Occlusion = 1.0;
  result.Coverage = 1.0;
  result.Metal = 0.0;
  result.Glow = 1.0;
  result.Bump = vRipple.xyz * 0.0006;
  return result;
}

// Blood on the skin. fThickness fades to 0 at its border.
plGoreSurfaceData GoreFilm(plGoreStyle style, plGorePoint pt, float fThickness)
{
  plGoreSurfaceData result;
  result.Color = GoreBloodColor(style, fThickness, pt.Fresh);
  result.Roughness = GoreBloodRoughness(style, fThickness, pt.Fresh);
  result.Occlusion = 1.0;
  result.Coverage = smoothstep(0.02, 0.2, fThickness);
  result.Metal = 0.0;
  result.Glow = fThickness;
  result.Bump = float3(0.0, 0.0, 0.0);
  return result;
}

// Lays the open part of a wound over the blood around it.
void GoreBlend(inout plGoreSurfaceData ref_surface, plGoreSurfaceData over, float fAmount)
{
  ref_surface.Color = lerp(ref_surface.Color, over.Color, fAmount);
  ref_surface.Roughness = lerp(ref_surface.Roughness, over.Roughness, fAmount);
  ref_surface.Occlusion = lerp(ref_surface.Occlusion, over.Occlusion, fAmount);
  ref_surface.Coverage = max(ref_surface.Coverage, over.Coverage * fAmount);
  ref_surface.Metal = lerp(ref_surface.Metal, over.Metal, fAmount);
  ref_surface.Glow = lerp(ref_surface.Glow, over.Glow, fAmount);
  ref_surface.Bump = lerp(ref_surface.Bump, over.Bump, fAmount);
}

// Blood that ran out over the skin. fDistance is 0 at the wound and 1 where the longest run ends; vAcross places the runs
// next to each other. The runs taper, because fewer and fewer of the pattern's crests reach the rising threshold.
float GoreRuns(float2 vAcross, float fDistance, float fPatch, float3 vSeed)
{
  const float fRun = GoreNoise(float3(vAcross, fDistance * 0.9) + vSeed.zxy).w;
  const float fThin = GoreNoise(float3(vAcross * 2.7, fDistance * 1.7) + vSeed.yzx).w;
  const float fReach = smoothstep(0.48, 0.85, fRun) * 0.68 + fThin * 0.25 + fPatch * 0.25;
  return saturate((fReach - fDistance) * 3.0);
}

// A bullet hole: a dark opening, a raised torn rim, a bruised ring and a small halo of blood.
plGoreSurfaceData GorePuncture(plGoreStyle style, plGorePoint pt)
{
  const float2 q = pt.Position.xy;
  const float fRadius = length(q);
  const float2 vDirection = q / max(fRadius, 0.0001);
  const float3 vSeed = GoreSeedOffset(pt.Value);

  const float4 vWarp = GoreNoise(float3(q, 0.0) + vSeed, 2.7, pt.Pixel);
  const float4 vFine = GoreNoise(float3(q, 0.5) + vSeed, 10.0, pt.Pixel);
  const float fDistance = fRadius + (vWarp.w - 0.5) * 0.3 + (vFine.w - 0.5) * 0.13;
  const float2 vOutward = vDirection + vWarp.xy * 0.3 + vFine.xy * 0.13;

  const float fThickness = GoreRuns(vDirection * 3.2, (fRadius - 0.62) / 0.58, vWarp.w, vSeed) * lerp(0.6, 1.0, vWarp.w);
  const float fSpot = smoothstep(0.8, 0.86, GoreNoise(float3(q, 1.5) + vSeed, 7.0, pt.Pixel).w) * (1.0 - smoothstep(0.95, 1.25, fRadius));

  plGoreSurfaceData result = GoreFilm(style, pt, max(fThickness, fSpot * 0.8));

  const float fTorn = 1.0 - smoothstep(0.62, 0.7, fDistance);
  const float fOpening = 1.0 - smoothstep(0.3, 0.42, fDistance);

  const plGorePlace place = GorePlaceOnSkin(pt, float3(1.0, 1.0, 1.0), vSeed, 0.012);
  plGoreSurfaceData rim = GoreMuscle(style, pt, place, 0.0);
  GoreAddFat(rim, style, pt, place, smoothstep(0.47, 0.56, fDistance) * smoothstep(0.35, 0.65, vWarp.w) * 0.8);
  rim.Color *= lerp(1.0, 0.1, fOpening);
  rim.Occlusion *= lerp(1.0, 0.15, fOpening);

  // The rim is a ridge at 0.55 that falls off steeply into the opening.
  const float fRidge = (fDistance - 0.55) / 0.12;
  const float fRidgeSlope = -2.0 * fRidge * exp(-fRidge * fRidge) / 0.12 * 0.13;
  const float fWallSlope = smoothstep(0.24, 0.34, fDistance) * (1.0 - smoothstep(0.4, 0.5, fDistance)) * 2.2;
  rim.Bump = rim.Bump * 0.012 + float3(vOutward, 0.0) * (fRidgeSlope + fWallSlope) * pt.Unit;

  GoreBlend(result, rim, fTorn);
  result.Coverage *= 1.0 - smoothstep(1.2, 1.33, fRadius);
  return result;
}

// A cut: open and deep in the middle, tapered to both ends, with a line of fat along its lips.
plGoreSurfaceData GoreSlash(plGoreStyle style, plGorePoint pt)
{
  const float2 q = pt.Position.xy;
  const float3 vSeed = GoreSeedOffset(pt.Value);
  const float fAlong = saturate(1.0 - q.x * q.x);

  // Units of half the width across and a quarter of half the length along, so patterns are not drawn out.
  const float3 vPattern = float3(q.x * 4.0, q.y, 0.0) + vSeed;
  const float fBend = (GoreNoise(float3(q.x * 1.6, 0.0, 0.0) + vSeed).w - 0.5) * 0.35 * fAlong;
  const float4 vJag = GoreNoise(vPattern, 2.6, pt.Pixel);
  const float4 vFine = GoreNoise(vPattern + float3(0.0, 0.0, 4.0), 7.5, pt.Pixel);

  const float fAcross = q.y - fBend;
  const float fSide = fAcross < 0.0 ? -1.0 : 1.0;
  const float fHalf = 0.5 * pow(fAlong, 0.7) - 0.02;
  // Below 0 inside the opening, in half widths.
  const float fDistance = abs(fAcross) - fHalf + ((vJag.w - 0.5) * 0.24 + (vFine.w - 0.5) * 0.1) * saturate(fAlong * 3.0);
  const float2 vOutward = float2(q.x * 0.5, fSide) + float2(vJag.x * 4.0, vJag.y) * 0.24;

  const float fEnds = 1.0 - smoothstep(0.98, 1.2, abs(q.x));
  const float fThickness = GoreRuns(float2(q.x * 7.0, fSide * 3.7), fDistance / (0.12 + 0.5 * saturate(fAlong * 1.6)), vJag.w, vSeed) * lerp(0.6, 1.0, vJag.w) * fEnds;

  plGoreSurfaceData result = GoreFilm(style, pt, fThickness);

  const float fOpen = 1.0 - smoothstep(-0.03, 0.03, fDistance);
  const float fDeep = 1.0 - smoothstep(-0.42, -0.12, fDistance);
  const float fFat = smoothstep(-0.17, -0.11, fDistance) * smoothstep(0.25, 0.5, vJag.w + 0.12);

  const plGorePlace place = GorePlaceOnSkin(pt, float3(4.0, 1.0, 0.0), vSeed * 0.011, 0.011);
  plGoreSurfaceData cut = GoreMuscle(style, pt, place, fDeep * 0.75);
  GoreAddFat(cut, style, pt, place, fFat * 0.9);
  cut.Color *= lerp(1.0, 0.45, fDeep);
  cut.Occlusion *= lerp(1.0, 0.35, fDeep);

  const float fLip = (fDistance - 0.04) / 0.1;
  const float fLipSlope = -2.0 * fLip * exp(-fLip * fLip) / 0.1 * 0.06;
  const float fWallSlope = (1.0 - smoothstep(-0.14, -0.02, fDistance)) * smoothstep(-0.5, -0.3, fDistance) * 1.6;
  cut.Bump = cut.Bump * 0.011 + float3(vOutward, 0.0) * fWallSlope * pt.Unit;

  GoreBlend(result, cut, fOpen);
  result.Bump += float3(vOutward, 0.0) * fLipSlope * pt.Unit * saturate(fAlong * 4.0);
  result.Coverage *= 1.0 - smoothstep(1.15, 1.32, max(abs(q.x), abs(q.y)));
  return result;
}

// Torn and burnt skin: raw flesh in the middle, char around it that breaks up into patches, and separate small wounds.
plGoreSurfaceData GoreBlast(plGoreStyle style, plGorePoint pt)
{
  const float2 q = pt.Position.xy;
  const float fRadius = length(q);
  const float3 vSeed = GoreSeedOffset(pt.Value);

  const float4 vShape = GoreNoise(float3(q, 0.0) + vSeed, 1.9, pt.Pixel);
  const float4 vPatch = GoreNoise(float3(q, 0.3) + vSeed, 5.0, pt.Pixel);
  const float4 vFine = GoreNoise(float3(q, 0.7) + vSeed, 15.0, pt.Pixel);
  const float fDistance = fRadius + (vShape.w - 0.5) * 0.75 + (vPatch.w - 0.5) * 0.4 + (vFine.w - 0.5) * 0.16;
  const float2 vOutward = q / max(fRadius, 0.0001) + vShape.xy * 0.75 + vPatch.xy * 0.4 + vFine.xy * 0.16;

  const float fSatelliteField = GoreNoise(float3(q, 9.0) + vSeed, 6.0, pt.Pixel).w + (vFine.w - 0.5) * 0.15;
  const float fNear = 1.0 - smoothstep(0.95, 1.28, fRadius);
  const float fSatellite = smoothstep(0.7, 0.75, fSatelliteField) * fNear;
  const float fSatelliteCore = smoothstep(0.76, 0.81, fSatelliteField) * fNear;

  const float fTorn = max(1.0 - smoothstep(0.47, 0.52, fDistance), fSatelliteCore);
  const float fBurnt = max(1.0 - smoothstep(0.72, 0.8, fDistance), fSatellite);

  // Blood seeps out below the crust.
  const float fThickness = saturate((1.12 - fDistance) * 1.8) * smoothstep(0.42, 0.6, vPatch.w) * fNear;
  plGoreSurfaceData result = GoreFilm(style, pt, fThickness * 0.9);

  // Soot thins out into specks.
  const float fSoot = saturate(1.35 - fDistance) * smoothstep(0.5, 0.72, vFine.w) * fNear;

  const plGorePlace place = GorePlaceOnSkin(pt, float3(1.0, 1.0, 1.0), vSeed, 0.05);

  plGoreSurfaceData crust;
  crust.Color = lerp(style.Flesh, float3(0.02, 0.018, 0.017), 0.88);
  crust.Roughness = lerp(0.9, 0.62, vPatch.w);
  crust.Coverage = 1.0;
  crust.Metal = 0.0;
  crust.Glow = 0.0;

  [branch]
  if (style.Textures)
  {
    const float4 vCrust = GoreTexture(BurntTexture, BurntTexture_AutoSampler, place, 1.0 / 0.09);

    // raw flesh shows where the crust has torn open
    crust.Color = crust.Color * GoreVary(style, 0.3, 1.5, vCrust.w) + style.Flesh * (0.5 * smoothstep(0.7, 1.0, vCrust.w) * style.Detail);
    crust.Occlusion = lerp(0.6, 1.0, vCrust.w);
    crust.Bump = (vCrust.xyz * 0.05 + float3(vPatch.xy * 0.09, 0.0) * pt.Unit) * style.Detail;
  }
  else
  {
    crust.Color *= GoreVary(style, 0.4, 1.3, vFine.w);
    crust.Occlusion = lerp(0.7, 1.0, vFine.w);
    crust.Bump = float3(vPatch.xy * 0.09 + vFine.xy * 0.045, 0.0) * pt.Unit * style.Detail;
  }

  GoreBlend(result, crust, max(fBurnt, fSoot));

  plGoreSurfaceData raw = GoreMuscle(style, pt, place, smoothstep(0.45, 0.0, fDistance) * 0.6);
  GoreAddFat(raw, style, pt, place, smoothstep(0.4, 0.46, fDistance) * (1.0 - smoothstep(0.5, 0.56, fDistance)) * smoothstep(0.45, 0.6, vShape.w) * 0.8);
  raw.Bump = raw.Bump * 0.05 + float3(vOutward, 0.0) * smoothstep(0.3, 0.48, fDistance) * (1.0 - smoothstep(0.5, 0.56, fDistance)) * 0.5 * pt.Unit;

  // Burnt crusts stay on the raw flesh.
  const float fCrust = smoothstep(0.58, 0.68, vPatch.w + (fDistance - 0.3) * 0.35) * 0.85;
  GoreBlend(result, raw, fTorn * (1.0 - fCrust));

  result.Coverage *= 1.0 - smoothstep(1.2, 1.33, fRadius);
  return result;
}

// Skin or cloth soaked with blood next to an edge. x is the distance from the edge; y and z only place the pattern.
plGoreSurfaceData GoreSoak(plGoreStyle style, plGorePoint pt)
{
  const float fDistance = pt.Position.x;
  const float3 vPlace = float3(pt.Position.yz, pt.Value * 0.05 + fDistance * 0.025);

  const float4 vBroad = GoreNoise(vPlace, 55.0, pt.Pixel);
  const float4 vThin = GoreNoise(vPlace + float3(1.3, 4.1, 0.0), 190.0, pt.Pixel);

  const float fReach = saturate(0.3 + 0.68 * smoothstep(0.2, 0.8, vBroad.w * 0.65 + pt.Value * 0.35) + (vThin.w - 0.5) * 0.6) * 0.97;
  const float fThickness = saturate((fReach - fDistance) * 2.8) * lerp(0.5, 1.0, vThin.w);

  plGoreSurfaceData result = GoreFilm(style, pt, fThickness);
  result.Coverage *= 1.0 - smoothstep(0.9, 0.98, fDistance);
  return result;
}

plGoreSurfaceData GoreSurface(int iKind, plGoreStyle style, plGorePoint pt)
{
  [branch] if (iKind == GORE_PUNCTURE)
    return GorePuncture(style, pt);
  [branch] if (iKind == GORE_SLASH)
    return GoreSlash(style, pt);
  [branch] if (iKind == GORE_BLAST)
    return GoreBlast(style, pt);
  [branch] if (iKind == GORE_SOAK)
    return GoreSoak(style, pt);
  [branch] if (iKind == GORE_BONE)
    return GoreBone(style, pt);
  [branch] if (iKind == GORE_DROP)
    return GoreDrop(style, pt);

  return GoreFlesh(style, pt);
}

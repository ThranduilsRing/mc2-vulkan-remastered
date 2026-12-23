#pragma once

#include "gos_terrain_water_stream.h"
#include "gos_terrain_lighting.h"
#include <span>

namespace vk_water_detail {

// std140 UBO mirrors (LOCKSTEP with water_geom.vert/.frag). ------------------
struct WaterVsParams {
    float worldToClipGL[16]; // column_major; SAME raw 16 floats as GL GL_FALSE upload  (off 0)
    float p0[4];             // waterElevation, alphaDepth, mapTopLeftX, mapTopLeftY  (off 64)
    float p1[4];             // frameCos, maxMinUV, uvScale, uvOffsetX                (off 80)
    float p2[4];             // uvOffsetY, fudge, alphaEdgeByte, alphaMiddleByte      (off 96)
    float p3[4];             // alphaDeepByte, shoreFlat, shoreDepthK, pad            (off 112)
};
constexpr size_t kWaterVsUboSize = sizeof(WaterVsParams);
static_assert(sizeof(WaterVsParams) == 128, "WaterVsParams std140 size (water_geom.vert)");
static_assert(offsetof(WaterVsParams, p0) == 64 && offsetof(WaterVsParams, p1) == 80 &&
              offsetof(WaterVsParams, p2) == 96 && offsetof(WaterVsParams, p3) == 112, "WaterVsParams offsets");
struct WaterFsParams {
    float fog_color[4];      // off 0   w = WaveTiles (water_atoll_bake.h)
    float f0[4];             // off 16  time, camX, camY, camZ
    float f1[4];             // off 32  alphaDepth, ABSORPTION_DENSITY, WATER_MAX_ALPHA, RIPPLE_GAIN
    float f2[4];             // off 48  GLINT_GAIN, u_waterReflStrength, u_skyYaw, u_waterHdriLod
    float f3[4];             // off 64  screenW, screenH, nightDim, animatedShore
    float DEEP_COLOR[4];     // off 80
    float SHALLOW_COLOR[4];  // off 96 color.rgb, baked reflection weather scale B
    // VK-PARITY-WATER-SHORE-1 (WATER-SHORE-EDGE-1) -- LOCKSTEP with water_geom.frag.
    float f4[4];             // off 112 u_shoreMode, u_hasShoreHeight, u_hasShoreMask, u_shoreFeatherWu
    float f5[4];             // off 128 u_shoreHeightBounds
    float f6[4];             // off 144 u_shoreMaskBounds
    float f7[4];             // off 160 waterElevation, mask span (wu), mask bound (0/1), terrain grid halfMap
    // VK-PARITY-F3: LOCKSTEP with water_geom.frag f8/f9.
    float f8[4];             // off 176 edgeFeather, edgeFeatherStrength, halfMap, skyTintStrength
    float f9[4];             // off 192 skyTintColor.xyz, w waterWaveBreakup (island run overwrites projAspect; shader does not read it)
    float bake[4];           // off 208 world span, halfMap, baked reflection weather scale RG
    float debug[4];          // off 224 x attribution mode (0 = original shader), y waterDetail off, z baked-reflection march steps (0 = 8), w waterGlintWarm strength (0 = legacy additive glint)
    float swash[4];          // off 240 tune-mode shoreline: phase speed, front base, front amplitude, pulse width (wu)
    float foam[4];           // off 256 shore foam strength (0 = off), waterline gain, wash gain, look pick (WATER-SHORE-VARIETY)
    // LOOK-FOG-REFL-1: the post pass's haze inputs (gosPostProcess::fillWorldFogParams), for the reflected leg. LOCKSTEP with water_geom.frag.
    float hazeColor[4];      // off 272 fog colour rgb, fogMax
    float hazeRange[4];      // off 288 hazeStart, hazeFull (source wu), fog profile (4 = Off), horizon clamp on
    float hazeHorizon[4];    // off 304 horizonFadeStartSin, horizonFadeEndSin, reflection haze on (0/1), atoll sea (waterAtoll key: 0 = off, else the swell strength)
    float hazeAtmoParams[4]; // off 320 u_atmoParams
    float hazeAtmoSun[4];    // off 336 u_atmoSun
    float hazeAtmoColor[4];  // off 352 u_atmoColor
};
static_assert(sizeof(WaterFsParams) == 368, "WaterFsParams std140 size (water_geom.frag)");
static_assert(offsetof(WaterFsParams, f0) == 16 && offsetof(WaterFsParams, f3) == 64 &&
              offsetof(WaterFsParams, DEEP_COLOR) == 80 && offsetof(WaterFsParams, f4) == 112 &&
              offsetof(WaterFsParams, f7) == 160 && offsetof(WaterFsParams, f9) == 192 &&
              offsetof(WaterFsParams, hazeColor) == 272 && offsetof(WaterFsParams, hazeAtmoColor) == 352, "WaterFsParams offsets");

int runPatch(int w, int h, std::span<const WaterStream::WaterRecipe> recipes,
             const WaterVsParams& vs, const WaterFsParams& fs,
             const WaterStream::VkNativeInputs& inputs,
             const gos_terrain_lighting::VkProducerSnapshot& lighting);

} // namespace vk_water_detail

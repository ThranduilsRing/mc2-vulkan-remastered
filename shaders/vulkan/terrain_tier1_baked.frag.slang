#include "terrain/glsl_compat.slang"
// slang-allow-glsl: GLSL-style globals/includes remain (bridge); see docs/shaders-slang.md "terrain_tier1_baked".
import terrain_baked_detail;
// LOD terrain patches co-write the shared scene GBuffer in place.
// MRT0: opaque colormap with cement, material detail, shadows and local lighting.
// MRT1: flat-up normal plus alpha=1, the terrain's self-shadowed receiver class.
// Colormap UVs and material shading retain terrain_lod_chunk.frag conventions.
#ifdef MC2_RT_SUN_SHADOWS
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#endif
#ifndef PREC
#define PREC highp
#endif
[[vk::constant_id(10)]] const int kPlanarReflection = 0;
// Prototype cuts: set a feature to 0 to restore it in the reflected pass.
[[vk::constant_id(11)]] const int kReflectCutPom = 1;   // used by the cliff parallax (terrain_cliff_material.slang)
[[vk::constant_id(12)]] const int kReflectCutDetail = 1;
[[vk::constant_id(13)]] const int kReflectCutPools = 1;
[[vk::constant_id(14)]] const int kReflectCutMovers = 1;
// Low preset main view (the player's explicit choice): the reflected pass's parallax and detail cuts, so an integrated GPU keeps its frame rate.
[[vk::constant_id(15)]] const int kLowTerrain = 0;
// TerrainLadder (render_options.h) bits 4 / 2 off: the main view's own parallax and detail-normal cuts, switchable one at a time.
[[vk::constant_id(16)]] const int kReflectNoShore = 0;   // Metal only: no shoreline wet/foam band or coast-dry mottle in the planar-reflection pass
[[vk::constant_id(17)]] const int kLadderCutPom = 0;
[[vk::constant_id(18)]] const int kLadderCutDetail = 0;
#define TERRAIN_CUT_POM (((kPlanarReflection != 0 || kLowTerrain != 0) && kReflectCutPom != 0) || kLadderCutPom != 0)
#define TERRAIN_CUT_DETAIL (((kPlanarReflection != 0 || kLowTerrain != 0) && kReflectCutDetail != 0) || kLadderCutDetail != 0)
#define GROUND_POOL_ENABLED (kPlanarReflection == 0 || kReflectCutPools == 0 || uEnv.sceneLight.x < 1.0)
#define GROUND_MOVER_CONTACT (kPlanarReflection != 0 && kReflectCutMovers != 0 ? 0.0 : uT.moverContactShadow)
#include "terrain/noise.slang"   // VK-PARITY-F3: fbm() for the GL colour break-up (terrain_lod_chunk.frag:1839)
float3 mv_lampPoolNormal(float3 wp, float3 macroN, float lod);
#define TLP_LAMP_NORMAL mv_lampPoolNormal
#include "terrain/terrain_frame.slang"   // TerrainFrameUBO + set-0 resources + CSM shadow helpers
[[vk::constant_id(38)]] const int kSp_debugView = 1;   // 0 = the scene debug views compiled out (host sets it while no debug view is active); the generic pipeline keeps them
#define DV_ENABLED (kSp_debugView != 0)
// LEAN: ground classes (MC2_TERRAIN_LEAN). Each bit compiles one part out, for quads the host proves cannot use it:
// 1 static sun rays, 2 mover rays and mover shadow map, 4 forest floor, 16 shore/sand/sea, 32 steep rock/headland; 64 class tint.
[[vk::constant_id(41)]] const int kSp_lean = 0;
// TRIM (MC2_TERRAIN_TRIM): the hex-tiled rock relief runs only above this weight in percent, rescaled to start from nothing; concrete detail only above the 1/255 weight. 0 = as before.
[[vk::constant_id(42)]] const int kSp_trimRock = 0;
[[vk::constant_id(43)]] const int kSp_trimConcrete = 0;
#ifdef MC2_LEAN_FORCE   // cost probe: the parts off on every pixel
#define LM(b) (((MC2_LEAN_FORCE) & (b)) != 0 && kTerrainCache != 2)
#else
#define LM(b) ((kSp_lean & (b)) != 0 && kTerrainCache != 2)
#endif
#include "terrain/debug_view.slang"
#include "terrain/hard_field.slang"   // the scene debug views 7 / 8 only (dvMode test); a lit pipeline compiles the read out
// kSeaBed (MC2_SEA_BED_SKIP): the water dims what lies under it by exp(-k * colour depth * (1 + 1 / eye.z)). Where colour depth * path, in world
// units, passes this, nothing of the bed can reach the picture: the bed is the map's colour and no more. 0 = as before.
[[vk::constant_id(48)]] const int kSeaBed = 0;
#ifdef MC2_RT_SUN_SHADOWS
#define MC2_TERRAIN_RT_TREE_RECEIVER 1
#define MC2_RT_RAY_CENSUS_PASS 0   // PERF-52 census pass id (rt_ray_census.glsl; inert unless MC2_RT_RAY_CENSUS)
#include "include/rt_sun_shadow.glsl"
#endif
#define TS_authoredMaterialsOnly (uT.reserved220 != 0.0)

// -1 preserves the uniform path for generic and skirt pipelines.
[[vk::constant_id(20)]] const int kSp_colormapReady = -1;
#define TS_colormapReady (kSp_colormapReady < 0 ? uT.colormapReady : kSp_colormapReady)
[[vk::constant_id(21)]] const int kSp_useCement = -1;
#define TS_useCement (kSp_useCement < 0 ? uT.useCement : kSp_useCement)
[[vk::constant_id(22)]] const int kSp_useTransitionMask = -1;
#define TS_useTransitionMask (kSp_useTransitionMask < 0 ? uT.useTransitionMask : kSp_useTransitionMask)
[[vk::constant_id(23)]] const int kSp_cementDiagConnect = -1;
#define TS_cementDiagConnect (kSp_cementDiagConnect < 0 ? uT.cementDiagConnect : kSp_cementDiagConnect)
[[vk::constant_id(24)]] const int kSp_lightingEnabled = -1;
#define TS_lightingEnabled (kSp_lightingEnabled < 0 ? uT.lightingEnabled : kSp_lightingEnabled)
[[vk::constant_id(25)]] const int kSp_enableShadows = -1;
#define TS_enableShadows (kSp_enableShadows < 0 ? uT.enableShadows : kSp_enableShadows)
[[vk::constant_id(26)]] const int kSp_detailEnabled = -1;
#define TS_detailEnabled (kSp_detailEnabled < 0 ? uT.detailEnabled : kSp_detailEnabled)
[[vk::constant_id(27)]] const int kSp_detailReady = -1;
#define TS_detailReady (kSp_detailReady < 0 ? uT.detailReady : kSp_detailReady)
[[vk::constant_id(28)]] const int kSp_concreteDetail = -1;
#define TS_concreteDetail (kSp_concreteDetail < 0 ? uT.concreteDetail : kSp_concreteDetail)
[[vk::constant_id(29)]] const int kSp_visualMode = -1;
#define TS_visualMode (kSp_visualMode < 0 ? uT.visualMode : kSp_visualMode)
[[vk::constant_id(30)]] const int kSp_shorelineOn = -1;
#define TS_shorelineOn (LM(16) ? 0 : (kSp_shorelineOn < 0 ? uT.shorelineOn : kSp_shorelineOn))
[[vk::constant_id(31)]] const int kSp_shorelineHasMask = -1;
#define TS_shorelineHasMask (kSp_shorelineHasMask < 0 ? uT.shorelineHasMask : kSp_shorelineHasMask)
#undef TLP_LAMP_NORMAL
#include "terrain/ground_lighting.slang"
#include "terrain/concrete_detail.slang"
#include "terrain/world_patch_noise.slang"   // GROUND-MOTTLE-REF3: shared world patch field (vegetation colours from it too)
#include "terrain/axis.slang"   // mc2ToRender: the POM view vector is built in the MC2 world frame
#include "terrain/water_reactive.slang"   // gs_terrain / gs_bubbleWalls (glsl-studies 08 stranded froth)
#define SS_OPEN_SEA_PLANE uH_heights   // 1091: the open-sea field follows the heights (declared below)
[[vk::binding(5, 0)]] Sampler2D<float4> u_shoreFoam;   // the lace the water's foam is cut from: the same pattern runs on over the sand
#define SS_FOAM_TEX u_shoreFoam
#define SS_SHORE_PLANE heightsFine   // the baked coast (RenderCore/surf_shore.h) lies behind the fine heights
#define SS_SHORE_SIDE uT.visualSide
#define SS_SHORE_HALF uT.halfMap
#define SS_SHORE_ON (uT.visualMode != 0 && uT.visualSide > 1)
#include "include/shore_surf.slang"   // WATER-SHORE-REDO: the water's own waves wet this ground (shore variety 5)
#include "terrain/edge_haze.slang"   // edgeHazeAmount + EDGE_HAZE_SKY, shared with GL

layout(location = 0) in float3 v_worldPos;
#if defined(MC2_CLIFF_SHADER) || defined(MC2_CLIFF_STRIP)
layout(location = 2) in float3 scanNormal;
layout(location = 3) in float4 scanMaterial;
#endif
layout(location = 1) in float v_cliffShare;   // the vertex relief's share of the cliff parallax depth
[[vk::constant_id(0)]] const int kCsmDebugMode = 0;   // vk-present-instance 8: spec constant from MC2_SHADOW_DEBUG_MODE; mode 0 compiles the debug chain out
layout(location = 0) out float4 fragColor;   // MRT0 color
layout(location = 1) out float4 GBuffer1;    // MRT1 normal + shadow class

[[vk::binding(16, 0)]] Sampler2D<float4> u_macroGradient;
// VK-TERRAIN-DETAIL: the material tangent-space detail-normal array (VK copy-once
// import of GL terrain_normal_array_tex_, a 9-layer RGBA8 GL_TEXTURE_2D_ARRAY,
// GL_REPEAT). Layers per include/terrain_mat_layers.hglsl. Dummy 1x1 until imported
// (TS_detailReady gates the sample).
[[vk::binding(6, 0)]] Sampler2DArray<float4> u_matNormalArray;
[[vk::binding(1, 0)]] StructuredBuffer<float> uH_heights;
// TERRAIN-SHORELINE-V3: optional mask sidecar (G wet, B foam, A valid); read only while TS_shorelineHasMask != 0.
[[vk::binding(14, 0)]] Sampler2D<float4> u_shorelineMask;
[[vk::binding(20, 0)]] Sampler2D<float4> u_forestMask;   // tree-canopy density (R8) over the colormap atlas extent
[[vk::binding(21, 0)]] Sampler2DArray<float4> u_grassAlbedo;

// Material layer indices (mirror shaders/include/terrain_mat_layers.hglsl).
#define MAT_LAYER_ROCK     0
#define MAT_LAYER_GRASS    1
#define MAT_LAYER_DIRT     2
#define MAT_LAYER_CONCRETE 3
#define MAT_LAYER_SNOW     4
#define MAT_LAYER_FOREST   6   // optional 7th layer: under-forest ground (forest_floor_normal.ktx2); absent -> array depth 6
#define MAT_LAYER_MARBLE_CLIFF 5   // mat5_normal.tga: RGB = marble microsurface normal, A = the cooked cliff displacement
#define MAT_LAYER_SAND     7   // optional 8th layer: beach sand (beach_sand_normal.ktx2, A = grain luma); absent -> array depth <= 7

// Profile class controls preserve each texture's authored relative density.
// Flat reference: dirt/snow 768 wu; slope reference: triplanar rock 320 wu;
// cement reference: pad detail 48 wu. Legacy top-down rock remains 2.4x slope.
// TERRAIN-NORMAL-UNIFORM: grass and dirt 0.5: the cooked turf and sand sources have the same fine relief (rms slope
// ~0.27), so flat ground carries ~0.13 slope like the rock band (rock 0.9/3 x 0.3 x crNavigable 0.4/0.3). Dirt was 1.1 on a near-flat source.
#define MATV_NORMAL_BOOST (float4(0.9, 0.5, 0.5, CD_CONCRETE_RELIEF_STRENGTH) * float4(uT.normalSlopeStrength, uT.normalFlatStrength, uT.normalFlatStrength, uT.normalCementStrength))
#define MATV_TILING float4(3.0 * 320.0 / uT.normalSlopePeriod, 2.0 * 768.0 / uT.normalFlatPeriod, 768.0 / uT.normalFlatPeriod, 6.0 * 48.0 / uT.normalCementPeriod)
#define MATV_TILING_SNOW (768.0 / uT.normalFlatPeriod)
static const float GM_STRENGTH       = 0.9;   // ground mottle (world_patch_noise.slang) blend on full natural ground
static const float GM_LUMA_KEEP      = 0.25;   // share of the colormap brightness the mottle keeps (dark soil keeps all of it)
// SHORELINE-SAND-1 beach sand tone: Poly Haven sand_01 mean hue (0.648, 0.586, 0.436); the colormap supplies light and shade.
#ifndef SAND_LUMA_GAIN
#define SAND_LUMA_GAIN 1.30
#endif
#ifndef SAND_LUMA_LIFT
#define SAND_LUMA_LIFT 0.07
#endif
#ifndef SAND_HUE
#define SAND_HUE float3(0.648, 0.586, 0.436)
#endif
#ifndef SAND_MODE
#define SAND_MODE 1            // 0: one constant sand hue; 1: the map's own colormap colour shifted toward sand by the sand weight
#endif
#ifndef SAND_BAND              // transition width scale: 1 = wide irregular drift (default), 0.45 = narrow band
#define SAND_BAND 1.0
#endif
static const float SAND_GRAIN        = 0.55;   // albedo modulation by the sand layer's grain luma
static const float GM_BEACH_WU       = 40.0;  // horizontal run above the waterline that stays clean beach (~10 m)
static const float GM_COAST_DRY_WU   = 400.0;  // straw fades out to the inland sward over this run (~100 m)
static const float MATV_WU_PER_TILE  = 768.0;  // MAT_WORLD_UNITS_PER_TILE (terrain_lod_chunk.frag:240)
#include "terrain/terrain_detail_clamp.slang"

// Central difference commutes with bilinear interpolation; normalize after filtering.
// Call at the point of use: hoisting the result to the top of main() kept it live across the whole shader and cost ~15% at 4K.
// TERRAIN-HIRES-NEAR-1: the 4x visual-height bake (same SSBO the VS displaces with).
[[vk::binding(10, 0)]] StructuredBuffer<float> heightsFine;
#include "terrain/terrain_cliff_surface.slang"
#include "terrain/terrain_hex_tiling.slang"
// The filtered height is baked per bake version (terrain_fine_height_bake.h): plane 3 of heightsFine, (V+2)^2 cells, p = -1..V.
// Outside the apron (only a zero-weight tap at the map edge) the per-tap path gives the exact old value.
float mv_fineH(int2 p) {
    const int V = int(uT.visualSide);
    if (all(((p) >= (int2(-1)))) && all(((p) <= (int2(V)))))
        return heightsFine[3 * V * V + (p.y + 1) * (V + 2) + (p.x + 1)];
    return cliffVisualHeight(p);
}
float2 mv_fineGrad(int2 p) {
    return float2(-(mv_fineH(p + int2(1, 0)) - mv_fineH(p - int2(1, 0))),
                  mv_fineH(p + int2(0, 1)) - mv_fineH(p - int2(0, 1))) / 64.0;
}

float2 mv_cachedFineGrad(int word) {
    return float2(heightsFine[word], heightsFine[word + 1]);
}

// Bilinear height of the 32 wu visual grid at a world XY.
float mv_fineHeightAt(float2 w) {
    float2 fc = float2(w.x + uT.halfMap, uT.halfMap - w.y) / 32.0;
    int2 i0 = int2(floor(fc));
    float2 f = fc - float2(i0);
    return lerp(lerp(mv_fineH(i0), mv_fineH(i0 + int2(1, 0)), f.x), lerp(mv_fineH(i0 + int2(0, 1)), mv_fineH(i0 + int2(1, 1)), f.x), f.y);
}
// Probe downhill along the shaded slope. Coarse steps can miss narrow wet
// dips, but a dry hollow still needs a height sample at or below water level.
float mv_waterRun(float2 w, float waterZ, float2 downhill) {
    if (dot(downhill, downhill) < 1e-8) return 1e4;
    const float stepWU = 28.0;
    float2 stepXY = normalize(downhill) * stepWU;
    float prevH = mv_fineHeightAt(w);
    for (int k = 1; k <= 4; ++k) {
        float h = mv_fineHeightAt(w + stepXY * float(k));
        // Refine the crossing inside this bracket if the swash needs more detail.
        if (h <= waterZ) return stepWU * (float(k) - 1.0 + clamp((prevH - waterZ) / max(prevH - h, 1e-4), 0.0, 1.0));
        prevH = h;
    }
    return 1e4;
}

static float mv_macroGradientB = 0.0;
static float2 mv_coarseGradient = float2(0.0);   // the 128 wu macro gradient before the fine-bake blend: the wide-scale slope (SHORELINE-SAND-1)
float3 mv_smoothTerrainNormal(float2 worldXY) {
    float2 cell = float2(worldXY.x + uT.halfMap, uT.halfMap - worldXY.y) / 128.0;
    float4 macroGradient = u_macroGradient.SampleLevel((cell + 1.5) / float(uT.mapSide + 2), 0.0);
    float2 gradient = macroGradient.rg;
    mv_coarseGradient = gradient;
    mv_macroGradientB = macroGradient.b;
    // TERRAIN-HIRES-NEAR-1: with the 4x bake live, shade from the bake's own gradient
    // (central differences at 32 wu, bilinear between fine vertices), same convention.
    if (TS_visualMode != 0) {
        float2  fc = float2(worldXY.x + uT.halfMap, uT.halfMap - worldXY.y) / 32.0;
        int2 i0 = int2(floor(fc));
        float2  f  = fc - float2(i0);
        const int V = int(uT.visualSide);
        float2 g00, g10, g01, g11;
        if (all(((i0) >= (int2(0)))) && all(((i0) < (int2(V - 1))))) {
            int word = 3 * V * V + (V + 2) * (V + 2) + 2 * (i0.y * V + i0.x);
            g00 = mv_cachedFineGrad(word);
            g10 = mv_cachedFineGrad(word + 2);
            g01 = mv_cachedFineGrad(word + 2 * V);
            g11 = mv_cachedFineGrad(word + 2 * V + 2);
        } else {
            g00 = mv_fineGrad(i0);
            g10 = mv_fineGrad(i0 + int2(1, 0));
            g01 = mv_fineGrad(i0 + int2(0, 1));
            g11 = mv_fineGrad(i0 + int2(1, 1));
        }
        float2 gF = lerp(lerp(g00, g10, f.x), lerp(g01, g11, f.x), f.y);
        gradient = lerp(gradient, gF, clamp(uT.visualDisplaceFar, 0.0, 1.0));
    }
    return normalize(float3(gradient, 1.0));
}

// Gradients come from uniform main() control flow, before cement/material
// selection. Offset anti-tile lookups use the same continuous UV footprint.
float2 mv_hash22(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}
float4 mv_sampleAntiTileArr(int layer, float2 uv, float scale, float2 dx, float2 dy, float fw) {
    // Hex-tiling (Mikkelsen 2022) replaces the cell-offset blend on natural layers; concrete keeps its grid-aligned slabs.
    if (layer != MAT_LAYER_CONCRETE) {
        float wHex = smoothstep(0.4, 0.6, fw);
        float4 hex = hexTileGrad(u_matNormalArray, float(layer), uv, dx, dy, 1.0, true, float4(0.5));
        if (kTerrainTapCull != 0 && wHex >= 1.0) return hex;   // lerp(s0, hex, 1) == hex: the plain tap is not needed
        return lerp(u_matNormalArray.SampleGrad(float3(uv, float(layer)), dx, dy), hex, wHex);
    }
    float4 s0 = u_matNormalArray.SampleGrad(float3(uv,        float(layer)), dx, dy);
    float2 f = frac(uv / scale);
    float w1 = smoothstep(0.2, 0.5, f.x) * smoothstep(0.2, 0.5, f.y);
    float w2 = smoothstep(0.2, 0.5, 1.0 - f.x) * smoothstep(0.2, 0.5, 1.0 - f.y);
    // Independent taps overlap without divergent texture branches on NVIDIA.
    // Explicit gradients and the original zero blend weights preserve the footprint.
    float2 off1 = mv_hash22(floor(uv / scale)) * scale;
    float4 s1 = u_matNormalArray.SampleGrad(float3(uv + off1, float(layer)), dx, dy);
    float2 off2 = mv_hash22(floor(uv / scale) + float2(7.0, 13.0)) * scale;
    float4 s2 = u_matNormalArray.SampleGrad(float3(uv + off2, float(layer)), dx, dy);
    float4 antiTile = (s0 + s1 * w1 + s2 * w2) / (1.0 + w1 + w2);
    return lerp(s0, antiTile, smoothstep(0.4, 0.6, fw));
}

// The stock burnin includes directional shade and cast shadows. Estimate its
// low-frequency attenuation from a spatial neighbourhood, preserving hue.
// Only steep natural terrain calls this; cement and flat ground stay exact.
float cliffReferenceLumaR(float2 worldXY, float radiusWU) {
    float2 uv = float2((worldXY.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits,
                   (uT.atlasTopLeftY - worldXY.y) * uT.atlasOneOverWorldUnits);
    float o = radiusWU * uT.atlasOneOverWorldUnits;
    float3 reference = 0.25 * (u_colormap.SampleLevel(uv + float2(o, 0), 0.0).rgb
                          + u_colormap.SampleLevel(uv - float2(o, 0), 0.0).rgb
                          + u_colormap.SampleLevel(uv + float2(0, o), 0.0).rgb
                          + u_colormap.SampleLevel(uv - float2(0, o), 0.0).rgb);
    return dot(reference, float3(0.299, 0.587, 0.114));
}
float cliffReferenceLuma(float2 worldXY) { return cliffReferenceLumaR(worldXY, 512.0); }
// Mean colour of the stock colormap over a footprint of about `footprintWU` world units, read from its mip chain (a filtered
// neighbourhood mean, not point taps: no aliasing as the camera pans).
float3 colormapMeanColor(float2 worldXY, float footprintWU) {
    float2 uv = float2((worldXY.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits,
                   (uT.atlasTopLeftY - worldXY.y) * uT.atlasOneOverWorldUnits);
    float texelsPerWU = float(texSize2D(u_colormap).x) * uT.atlasOneOverWorldUnits;
    return u_colormap.SampleLevel(uv, max(log2(max(footprintWU * texelsPerWU, 1.0)), 0.0)).rgb;
}

static float mv_cliffRefLuma = 0.0;
static bool mv_deferCliffReference = false;

float cliffToneReferenceLuma() {
    if (mv_deferCliffReference) return cliffReferenceLuma(v_worldPos.xy);
    return mv_cliffRefLuma;
}

#include "terrain/terrain_cliff_material.slang"   // MATV_CLIFF_*, mv_cliffMaterial, crApply

// --- GL detail-normal accumulation (terrain_lod_chunk.frag chunkDetailNormal,
// :341-419). NOW PORTED (this sub-slice): per-layer weighted tangent-space normals
// (rock /3 boost, grass, dirt, ★concrete, snow) + ★per-layer fwidth sub-pixel fades
// (fwRock..fwSnow, GL :353-357) + anti-tile resampling blended over fw 0.4..0.6.
// Concrete layer (MAT_LAYER_CONCRETE, matTiling.w) was
// previously omitted — now included to match GL. POM was removed (1/4 px offset). DEFERRED vs GL: LOD-tier fade, painted-concrete normal, cliff
// albedo re-projection (VK-PARITY-GAPS row 14).
// The legacy composer stays for concrete, snow and any mod/biome normal set without baked layers (uT.bakedDetail == 0).
#include "terrain/terrain_snow.slang"   // MC2_SNOW_LOOK
#include "terrain/terrain_soft_relief.slang"   // GroundRockLook bit 65536: soft sun relief, sky relief in shade
#include "terrain/terrain_base_ground.slang"   // GroundRockLook bit 524288: no two-tone flakes on open ground
static float mv_bgGrain = 0.0;   // lightness grain of the replaced dirt layer
#define mv_detailNormal mv_detailNormalLegacy
#include "terrain/terrain_detail_normal.slang"
#undef mv_detailNormal
// Ground detail repairs, all default off, one GroundRockLook bit each (a define forces one on for test builds):
// 2048 relief where the sun cannot draw it, 512 darker clod flanks, 1024 earth detail stays on slopes.
#define SD_A ((TS_groundLook & 2048) != 0)   // side light on slopes
#define SD_B ((TS_groundLook & 512) != 0)    // darker flanks
#define SD_E ((TS_groundLook & 1024) != 0 && (uT.bakedDetail >> 8) != 0)   // stony earth on slopes
#define SD_OWN ((TS_groundLook & 1024) != 0 && (uT.bakedDetail >> 8) == 0)  // no stony earth (desert): the ground's own sand stays
// The repairs act on painted earth slopes from about 11 degrees to 46-52: flat ground, steep faces, grass and grey ground stay.
float sdBand(float nz) { nz = abs(nz); return (1.0 - smoothstep(0.965, 0.98, nz)) * smoothstep(0.62, 0.69, nz); }
static float sdPaint = 1.0;   // how much the ground is painted as earth (brown), set where the slope share is taken
float sdPainted(float3 c) {   // brown: clearly more red than blue, and green well under red (olive is turf)
    return smoothstep(0.14, 0.30, (c.r - c.b) / max(c.r, 0.02)) * (1.0 - smoothstep(0.87, 0.93, c.g / max(c.r, 0.02)));
}
// mv_groundDetailWeights takes the earth's weight away on slopes and gives it to nothing, so a bare slope has no earth relief at
// all. Put most of it back; blocked cliff faces are still drawn over by the cliff material.
static float sdEarthW = 0.0;   // that share, drawn with the stony-earth layers; the stock layers keep their weights
// Ground sets without stony earth (desert): all natural ground is the sand layer with its ripples, over the slope too, up to a ragged
// line cut by the cliff scan's height (full to about 30 degrees, gone by about 42). The colour classes' rock and grass shares are what
// left smooth grey patches. Colour is left as it is. Returns the share of the finished normal the sand keeps against cliff and rock.
float sdOwnSand(inout float4 w, float dirt, float macroNz, float2 worldXY) {
    const float nz = abs(macroNz);
    if (nz < 0.66) return 0.0;
    float h = 0.5;
    if (nz < 0.96) {
        const float texWU = 700.0;
        const float texels = mv_detailTexelGM * MATV_WU_PER_TILE / max(uT.detailTiling * texWU, 1e-4);
        h = mv_cliffHeight(worldXY / texWU, log2(max(texels, 1.0)));
    }
    const float keep = smoothstep(0.73, 0.85, nz + (h - 0.5) * 0.22);
    const float sand = dirt + w.x + w.y;
    w.z = lerp(w.z, sand, keep);
    w.xy *= 1.0 - keep;
    return keep * saturate(sand * 1.5) * smoothstep(0.0, 0.3, cliffRockWeight(nz));
}
// Grass, the painted turf and the forest floor under the canopy mask, keeps main's look: the repairs fade out over it.
float sdSoil(float grassW) { return (1.0 - smoothstep(0.35, 0.65, max(grassW, mv_forestMix))) * sdPaint; }
// Inside the slope band the whole earth (the stock dirt that is left and the lost part) is drawn as stony earth.
float sdEarth(inout float4 w, float dirt, float macroNz) {
    if ((uT.bakedDetail >> 8) == 0) return 0.0;   // layers not loaded: the stock dirt stays
    const float g = sdBand(macroNz) * sdSoil(w.y);
    const float share = (w.z + 0.85 * dirt * cliffRockWeight(abs(macroNz))) * g;
    w.z *= 1.0 - g;
    return share;
}
// Baked ground detail (terrain_baked_detail.slang): rock/grass/dirt/forest read the cook-time composite in 1-2 fetches each.
float3 mv_detailNormal(float4 w, float snowWeight, float2 worldXY, float macroNz, float2 uvDx, float2 uvDy) {
    if (TS_bakedDetail == 0) return mv_detailNormalLegacy(w, snowWeight, worldXY, macroNz, uvDx, uvDy);
    float forestRock = smoothstep(0.75, 0.95, macroNz);
    // The beach takes its share of the natural ground from every class; the sand itself stays on the legacy taps (the legacy call below).
    float sandKeep = 1.0 - mv_sandW;
    float wForest = mv_forestMix * (w.y + w.z + w.x * forestRock) * sandKeep;
    float wRock = w.x * (1.0 - mv_forestMix * forestRock) * sandKeep;
    float wGrass = w.y * (1.0 - mv_forestMix) * sandKeep;
    float wDirt = w.z * (1.0 - mv_forestMix) * sandKeep;
    BakedCommon c;
    c.uv = worldXY * (uT.detailTiling / MATV_WU_PER_TILE);
    c.uvDx = uvDx; c.uvDy = uvDy;
    c.texelGM = mv_detailTexelGM;
    // The material AO proxy only reads these taps while aoFade (main(), 0 once the turf is 4+ texels per pixel) is above zero; past it the
    // result is a constant, so the fully faded far ground skips the taps it used to force (exact: same pixels as before).
    // The cache bake always takes them: its footprint is the cache texel, and the distance fade is applied when the tile is read.
    c.needAo = kTerrainCache == 2 || (TS_aoMatOn && log2(max(mv_detailTexelGM * MATV_TILING.y, 1e-6)) < 2.0);
    BakedAcc acc;
    acc.dN = float2(0.0); acc.cav = float2(0.0); acc.aoSum = 0.0; acc.aoW = 0.0; acc.grain = 0.0;
    BakedLayer l;
    l.weight = wRock;   l.tiling = MATV_TILING.x / 3.0; l.boost = MATV_NORMAL_BOOST.x / 3.0;
    accumulateBaked<RockMaterial>(acc, c, l);
    l.weight = wForest; l.tiling = MATV_TILING.y * 0.8; l.boost = MATV_NORMAL_BOOST.y * 1.2;
    accumulateBaked<ForestMaterial>(acc, c, l);
    l.weight = wGrass;  l.tiling = MATV_TILING.y;       l.boost = MATV_NORMAL_BOOST.y;
    accumulateBaked<GrassMaterial>(acc, c, l);
    l.weight = wDirt;   l.tiling = MATV_TILING.z;       l.boost = MATV_NORMAL_BOOST.z;
    accumulateBaked<DirtMaterial>(acc, c, l);
    if (bgOn()) mv_bgGrain = acc.grain;
    gEarthBase = int(uT.bakedDetail >> 8) - 1;
    if (SD_E && gEarthBase >= 0) {
        l.weight = sdEarthW * (1.0 - mv_forestMix) * sandKeep;
        accumulateBaked<EarthMaterial>(acc, c, l);
    }
    mv_cavityNormal.xy += acc.cav;
    mv_srcAoSum += acc.aoSum; mv_srcAoW += acc.aoW;
    // Concrete and snow keep their single legacy taps (their weights are the only ones passed in).
    float3 dN = mv_detailNormalLegacy(float4(0.0, 0.0, 0.0, w.w), snowWeight, worldXY, macroNz, uvDx, uvDy);
    dN.xy += acc.dN;
    return dN;
}

// Lamp-only detail uses an isotropic footprint computed in uniform main flow.
// The normal is sampled once at the first unoccluded, nonzero lamp.
static float4 mv_lampMaterials = float4(0.0);   // main()'s material-weights tap at v_worldPos (the lamp's wp); 0 without a colormap
float3 mv_lampPoolNormal(float3 wp, float3 macroN, float lod) {
    if (TS_authoredMaterialsOnly) return macroN;
    // No hard footprint cut: mv_detailFade below reaches 0 (amount <= 0 -> macroN) well before the sampled mip goes whole-texture.
    float4 m = mv_lampMaterials;
    float4 w = float4(max(1.0 - m.x - m.y - m.w, 0.0), m.x, m.y, m.w);
    // Keep the lamp consumer small: one XY-only tap with explicit isotropic
    // LOD, no sun/POM/anti-tile call graph inside the light loop.
    float4 tiling = float4(MATV_TILING.x / 3.0, MATV_TILING.yzw);
    float4 fade = float4(mv_detailFade(mv_detailTexelGM * tiling.x), mv_detailFade(mv_detailTexelGM * tiling.y),
                     mv_detailFade(mv_detailTexelGM * tiling.z), mv_detailFade(mv_detailTexelGM * tiling.w));
    w = mv_groundDetailWeights(w, macroN.z);
    float4 strength = w * MATV_NORMAL_BOOST * float4(1.0 / 3.0, 1, 1, 1) * fade;
    // A lamp needs micro-relief, not a second full material evaluation. Use
    // the strongest visible layer; sun/shore/debug retain the weighted blend.
    int layer = strength.y > strength.x ? 1 : 0;
    if (strength.z > strength[layer]) layer = 2;
    if (strength.w > strength[layer]) layer = 3;
    float scale = tiling[layer];
    float amount = strength[layer];
    float snow = m.z * 0.9 * uT.normalFlatStrength * mv_detailFade(mv_detailTexelGM * MATV_TILING_SNOW);
    if (snow > amount) { layer = MAT_LAYER_SNOW; scale = MATV_TILING_SNOW; amount = snow; }
    if (amount <= 0.0) return macroN;
    float2 detailUV = wp.xy * (uT.detailTiling / MATV_WU_PER_TILE) * scale;
    float2 dN = amount * mv_detailDecode(u_matNormalArray.SampleLevel(float3(detailUV, float(layer)), lod + log2(scale)).rgb).xy;
    return normalize(float3(macroN.xy / max(macroN.z, 0.2) + dN * uT.detailStrength, 1.0));
}

static float2 ffDx, ffDy;
#include "terrain/terrain_cement_art.slang"   // cCutLt, shadeRoadArt, shadeRoadArtTile
#include "terrain/terrain_cache.slang"   // TERRAIN-CACHE-PROTO: kTerrainCache, terrainCacheSample
#include "terrain/terrain_forest_floor.slang"   // GroundRockLook bit 32768: litter under the trees
#include "terrain/terrain_snow_slab.slang"   // snow on paving and roads (GroundRockLook 262144)

// TERRAIN-CACHE-PROTO near detail: the frequencies the finest cache texel cannot hold, as a live high-pass of the baked high band
// (the tap at the pixel footprint minus the same tap at the cache texel footprint), blended by the same material weights as
// mv_detailNormal. Returns slope to add to the cached detail normal; ao gets the high-pass of the source AO. Nothing once a
// pixel covers a texel, or without the baked array.
float2 terrainCacheNearDetail(float4 w, float macroNz, float2 uv, float2 wpDx, float2 wpDy, float2 uvDx, float2 uvDy, inout float ao) {
    const float texel = uCache.level[0].x;
    const float2 lenW = float2(length(wpDx), length(wpDy));
    if (uCache.level[0].w != 1.0 || TS_bakedDetail == 0 || min(lenW.x, lenW.y) >= texel) return float2(0.0);
    const float2 coarse = max(float2(1.0), texel / max(lenW, float2(1e-4)));
    const float forestRock = smoothstep(0.75, 0.95, macroNz);
    const float natural = 1.0 - mv_forestMix;
    const float sandKeep = 1.0 - mv_sandW;
    BakedCommon c;
    c.uv = uv; c.uvDx = uvDx; c.uvDy = uvDy; c.texelGM = mv_detailTexelGM; c.needAo = false;
    float3 acc = float3(0.0);
    BakedLayer l;
    l.weight = w.x * (1.0 - mv_forestMix * forestRock) * sandKeep;
    l.tiling = MATV_TILING.x / 3.0; l.boost = MATV_NORMAL_BOOST.x / 3.0;
    accumulateBakedHighPass<RockMaterial>(acc, c, l, coarse);
    l.weight = mv_forestMix * (w.y + w.z + w.x * forestRock) * sandKeep;
    l.tiling = MATV_TILING.y * 0.8; l.boost = MATV_NORMAL_BOOST.y * 1.2;
    accumulateBakedHighPass<ForestMaterial>(acc, c, l, coarse);
    l.weight = w.y * natural * sandKeep; l.tiling = MATV_TILING.y; l.boost = MATV_NORMAL_BOOST.y;
    accumulateBakedHighPass<GrassMaterial>(acc, c, l, coarse);
    l.weight = w.z * natural * sandKeep; l.tiling = MATV_TILING.z; l.boost = MATV_NORMAL_BOOST.z;
    accumulateBakedHighPass<DirtMaterial>(acc, c, l, coarse);
    ao = saturate(ao + acc.z * uT.groundAoSource);
    return acc.xy;
}

#if defined(MC2_CLIFF_SHADER) || defined(MC2_CLIFF_STRIP)
#include "terrain/headland.slang"
#elif defined(MC2_CLIFF_LIST)
#include "terrain/headland_cut.slang"
#endif

// In a scanned cliff's join the old steep rock is gone at half the new rock's weight: its scan reads are most of what a join pixel costs.
#ifdef MC2_CLIFF_STRIP
#define OLD_ROCK(w) ((w) * saturate(1.0 - 2.0 * rock.weight))
#else
#define OLD_ROCK(w) (w)
#endif

#ifdef MC2_CLIFF_SHADER
#include "terrain/cliff_frag.slang"
#else
[shader("fragment")]
void main() {
    if (kTerrainCache != 2 && dvHidden(DV_TERRAIN)) discard;   // scene debug view: terrain hidden; never into a baked tile, it outlives the view
    // 1083: only the bake (eye above the water) drops the faces it sees from below. The live mirror's eye lies under the water, and there the
    // water's smear and ripple taps reach past the shoreline: the hill's foot must answer them instead of an empty (sky) texel.
    if (kPlanarReflection != 0 && mc2ToRender(uT.cameraPosMC2.xyz).z >= uT.shorelineWaterElev) {
        float3 n = cross(ddx(v_worldPos), ddy(v_worldPos));
        if (dot(n * sign(n.z), mc2ToRender(uT.cameraPosMC2.xyz) - v_worldPos) < 0.0) discard;
    }
    if (kPlanarReflection != 0 && v_worldPos.z < uT.shorelineWaterElev) discard;
#ifdef MC2_CLIFF_STRIP
#ifdef MC2_CLIFF_LIST
    gCliffAsset = cliffAssetAt(v_worldPos.xy);
#endif
    gCliffTurf = scanMaterial.z;
    if (headlandWeight(v_worldPos, normalize(scanNormal + 1e-7).z, mv_smoothTerrainNormal(v_worldPos.xy).z) >= .999) discard;
#elif defined(MC2_CLIFF_LIST)
    if (kTerrainCache != 2 && uT._csmPad1 > 0 && headlandCut(v_worldPos.xy)) discard;
#endif
    if (kSeaBed != 0 && kPlanarReflection == 0 && uT.shorelineWaterElev > v_worldPos.z) {
        const float3 toEye = normalize(mc2ToRender(uT.cameraPosMC2.xyz) - v_worldPos);
        // The water takes its depth where the eye's ray enters it, not over this pixel. The highest of the nine grid heights around that place
        // (less 8 wu for the fine surface) bounds both its true and its soft depth from below.
        const float2 entry = v_worldPos.xy + toEye.xy * ((uT.shorelineWaterElev - v_worldPos.z) / max(toEye.z, 1e-3));
        if (toEye.z > 0.0 && edgeHazeAmount(entry, uT.halfMap) == 0.0) {
            const int2 at = int2(clamp(float2(entry.x + uT.halfMap, uT.halfMap - entry.y) / 128.0, float2(0.0), float2(uT.mapSide - 1)) + 0.5);
            float top = -1e9;
            [unroll] for (int y = -1; y <= 1; ++y)
                [unroll] for (int x = -1; x <= 1; ++x) {
                    const int2 n = clamp(at + int2(x, y), int2(0), int2(uT.mapSide - 1));
                    top = max(top, uH_heights[n.y * uT.mapSide + n.x]);
                }
            if ((uT.shorelineWaterElev - top - 8.0) * (1.0 + 1.0 / max(toEye.z, 0.25)) > float(kSeaBed)) {
                const float2 uv = float2(v_worldPos.x - uT.atlasTopLeftX, uT.atlasTopLeftY - v_worldPos.y) * uT.atlasOneOverWorldUnits;
                fragColor = float4(u_colormap.SampleLevel(uv, 4.0).rgb, 1.0);
                GBuffer1 = float4(0.5, 0.5, 1.0, 1.0);
                return;
            }
        }
    }
    // TERRAIN-CACHE-PROTO: both are spec-constant conditions, so the unused half of the shader is compiled out.
    const bool cached = !TS_authoredMaterialsOnly && (kTerrainCache == 1 || kTerrainCache == 3) && uCache.level[0].x > 0.0;
    const bool baking = kTerrainCache == 2;
    float3 roadAlbedo = float3(0.0); bool roadPad = false;
    float roadCoverage = 0.0;
    if (!cached) roadCoverage = shadeRoadArtTile(roadAlbedo, roadPad);
    float cdRoad = 0.0;   // CONCRETE-ROAD-PBR-DETAIL: the cement atlas texel is asphalt (roads, runway)
    float3 base;
    float cookedBreakup = 0.5;
    float4 materials = float4(0.0);
    // VK-TERRAIN-LIGHTING: track whether this fragment resolved to a solid cement slab.
    // GL treats pure concrete as a flat-lit slab (no NdotL relief) and drops the STATIC
    // self-shadow on it (terrain_lod_chunk.frag:894 + :902-907). We mirror that: on a
    // solid-cement hit -> flat-lit with ordinary static and dynamic shadows. (The GL dynamic building shadow on
    // concrete is a SEPARATE dynamic map, still deferred here.)
    float pureConcrete = 0.0;
    bool cementHit = false;   // a solid cement atlas texel won (the shoreline wet band skips it, as GL)
    // A small material ripple fades out at the waterline, at grazing angles and offshore.
    float2 seabedOffset = float2(0.0);
    if (TS_shorelineOn > 1 && kPlanarReflection == 0 && !baking) {
        float depth = uT.shorelineWaterElev - v_worldPos.z;
        if (depth > 0.0 && depth < 80.0) {
            float3 eye = mc2ToRender(uT.cameraPosMC2.xyz) - v_worldPos;
            float rise = max(eye.z - depth, 0.0);
            float graze = rise * rsqrt(max(dot(eye, eye), 1e-6));
            float strength = 0.45 * smoothstep(0.0, 24.0, depth)
                           * (1.0 - smoothstep(24.0, 80.0, depth)) * smoothstep(0.08, 0.35, graze);
            float phase = dot(v_worldPos.xy, float2(0.003, 0.002)) + uT.shorelineTime * uT.shoreSwashSpeed;
            seabedOffset = float2(sin(phase), cos(phase * 1.37)) * strength;
        }
    }
    if (TS_colormapReady != 0) {
        // The shared cook already applied the original nine-tap blur and coast-color repair.
        float2 uv = float2((v_worldPos.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits,
                       (uT.atlasTopLeftY - v_worldPos.y) * uT.atlasOneOverWorldUnits);
        float2 refractedUV = uv + seabedOffset * float2(1.0, -1.0) * uT.atlasOneOverWorldUnits;
        materials = u_materialWeights.SampleLevel(uv, 0.0);
        if (!cached) {
            float2 macroDx = ddx(refractedUV), macroDy = ddy(refractedUV);
            // GroundRockLook bit 524288: the painted map gives region and mood, not detail -- on open ground it is read no finer
            // than 12 m (its mip chain), so its enlarged pixels do not show as coloured specks; the scans give the detail.
            if (bgOn() && !mv_snowOn() && v_worldPos.z >= uT.shorelineWaterElev && materials.w < 0.5) {
                const float minUV = 60.0 * uT.atlasOneOverWorldUnits;
                macroDx *= max(1.0, minUV / max(length(macroDx), 1e-9));
                macroDy *= max(1.0, minUV / max(length(macroDy), 1e-9));
            }
            float4 macro = u_colormap.SampleGrad(refractedUV, macroDx, macroDy);   // mip chain; the weights below stay LOD 0
            base = macro.rgb;
            cookedBreakup = macro.a;
        }
        mv_lampMaterials = materials;
    } else {
        // Fail-soft olive placeholder (colormap not importable/ready this frame).
        float hMod = clamp(v_worldPos.z / 512.0 + 0.5, 0.35, 1.0);
        base = float3(0.42, 0.40, 0.28) * hMod;
    }

    // ★CEMENT/ROAD sub-slice: concrete apron / roads. Ports the GL LOD-chunk cement
    // branch (terrain_lod_chunk.frag:484-624) VERBATIM: the solid-tile override, the
    // CEMENT-HARD-EDGE-1 marching-squares transition cut, and CEMENT-DIAG-CONNECT-1.
    // Fed by the per-vertex cement-word SSBO (uC) + the REPEAT-sampled cement texture array.
    // The overlay-sidecar composite (GL :626-642) is STILL DEFERRED (not fed here).
    // TS_useCement==0 (gate off / atlas or words not ready) -> whole block skipped ->
    // colormap base only, byte-identical to the colormap-only frame.
    uint dbgCw = 0u;
    float3 seabedBase = base;   // colormap look before any cement/road override
    if (TS_useCement != 0 && !cached) {
        // CEMENT-MIP-EDGE-1: the road "outline". Derivatives come from the CONTINUOUS tile UV in uniform
        // control flow (a frac()ed UV would blow them up at every tile wrap).
        float2  cCont    = float2(v_worldPos.x, -v_worldPos.y) / uT.cementWUPT;
        float2  cGx      = ddx(cCont), cGy = ddy(cCont);
        // CEMENT-MIP-EDGE-1: per-pixel tile-UV footprint, for the antialiased transition cut below
        // (the marching-squares cut was binary, a hard aliased stair along every road side).
        float cFu = abs(cGx.x) + abs(cGy.x);
        float cFv = abs(cGx.y) + abs(cGy.y);
        int  ctX = clamp(int(floor((v_worldPos.x + uT.halfMap) / 128.0)), 0, uT.mapSide - 1);
        int  ctY = clamp(int(floor((uT.halfMap - v_worldPos.y) / 128.0)), 0, uT.mapSide - 1);
        uint cw  = uC_cementWordsF[ctX + ctY * uT.mapSide];
        dbgCw = cw;
        if ((cw & 0x80000000u) != 0u) {
            uint cLayerIdx    = cw & 0xFFFFu;
            bool isTransition = (cw & 0x40000000u) != 0u;
            float2 cTileUV  = frac(float2(v_worldPos.x, -v_worldPos.y) / uT.cementWUPT);
            // CEMENT-ARRAY-1: one array layer per cell, so the tile UV samples directly (no cell borders to inset).
            float4 cementTexel = u_cementArt.SampleGrad(float3(cTileUV, float(cLayerIdx)), cGx, cGy); cdRoad = 1.0 - smoothstep(0.20, 0.30, dot(cementTexel.rgb, float3(0.299, 0.587, 0.114)));
            if (raOn()) raPaving(v_worldPos.xy, cGx, cGy, isTransition, uEnv.sunDirLive.xy, cementTexel.rgb, cdRoad);
            float3 cementColor = cementTexel.rgb * cementReceiverLight();  // CEMENT-NIGHT-LIGHT-1
            // CEMENT-ALPHA-LAND-1 (terrain_lod_chunk.frag:1009-1015): OWN_ALPHA transition.
            // Word bit23 => the atlas cell carries its own coverage in alpha; composite OVER base.
            bool cementOwnAlpha = (cw & 0x00800000u) != 0u;
            if (isTransition && cementOwnAlpha) {
                // Snow on paving: the slab's straight edge frays by about a metre (two sizes of noise move the look-up), only where snow lies: dirt tracks keep their edge.
                const float2 fray = !mv_snowSlabOn() || (dvMode() == 8 && kTerrainCache != 2) || materials.z <= 0.02 ? float2(0.0) : smoothstep(0.02, 0.14, materials.z) * (
                    0.09 * (float2(mv_snowNoise(v_worldPos.xy / 19.0 + 91.0).x, mv_snowNoise(v_worldPos.xy / 19.0 + 37.0).x) - 0.5) +
                    0.035 * (float2(mv_snowNoise(v_worldPos.xy / 4.0 + 13.0).x, mv_snowNoise(v_worldPos.xy / 4.0 + 57.0).x) - 0.5));
                float4 edge = concreteSample(cTileUV + fray, int2(ctX, ctY), 0, cGx, cGy);
                float cOwnA = edge.a;
                cementColor = lerp(edge.rgb * cementReceiverLight(), cementColor, step(0.999, cementTexel.a));
                base = lerp(base, cementColor, cOwnA);
                pureConcrete = cOwnA;
                cementHit = cOwnA > 0.5;
            } else if (isTransition) {
                if (TS_useTransitionMask != 0) {
                    float u = cTileUV.x, v = cTileUV.y;
                    // Cook stores vertex-corner coverage as maskId = cfg-1 (neighbour words would invent corner wedges).
                    int cfg = int((cw >> 24u) & 63u) + 1;
                    float alpha = 0.0;
                    if (cfg == 15) {
                        alpha = 1.0;
                    } else if (cfg == 8) {        // cTL only
                        alpha = cCutLt(u + v, cFu + cFv);
                    } else if (cfg == 4) {        // cTR only
                        alpha = cCutLt((1.0 - u) + v, cFu + cFv);
                    } else if (cfg == 2) {        // cBR only
                        alpha = cCutLt((1.0 - u) + (1.0 - v), cFu + cFv);
                    } else if (cfg == 1) {        // cBL only
                        alpha = cCutLt(u + (1.0 - v), cFu + cFv);
                    } else if (cfg == 7) {        // missing cTL
                        alpha = (1.0 - cCutLt(u + v, cFu + cFv));
                    } else if (cfg == 11) {       // missing cTR
                        alpha = (1.0 - cCutLt((1.0 - u) + v, cFu + cFv));
                    } else if (cfg == 13) {       // missing cBR
                        alpha = (1.0 - cCutLt((1.0 - u) + (1.0 - v), cFu + cFv));
                    } else if (cfg == 14) {       // missing cBL
                        alpha = (1.0 - cCutLt(u + (1.0 - v), cFu + cFv));
                    } else if (cfg == 12) {       // cTL+cTR, top
                        alpha = cCutLt(v, cFv);
                    } else if (cfg == 6) {        // cTR+cBR, right
                        alpha = (1.0 - cCutLt(u, cFu));
                    } else if (cfg == 3) {        // cBR+cBL, bottom
                        alpha = (1.0 - cCutLt(v, cFv));
                    } else if (cfg == 9) {        // cBL+cTL, left
                        alpha = cCutLt(u, cFu);
                    } else if (cfg == 10) {       // cTL+cBR
                        alpha = max(cCutLt(u + v, cFu + cFv), cCutLt((1.0 - u) + (1.0 - v), cFu + cFv));
                    } else if (cfg == 5) {        // cTR+cBL
                        alpha = max(cCutLt((1.0 - u) + v, cFu + cFv), cCutLt(u + (1.0 - v), cFu + cFv));
                    }
                    base = lerp(base, cementColor, alpha);
                    if (alpha > 0.5) { cementHit = true; pureConcrete = 1.0; }
                }
            } else {
                base = cementColor;
                cementHit = true;
                pureConcrete = 1.0;
            }
        }

        // CEMENT-DIAG-CONNECT-1 (gate TS_cementDiagConnect): fill this tile's corner
        // quadrant toward a diagonally adjacent SOLID cement tile. Off by default.
        if (TS_cementDiagConnect != 0 && !cementHit) {
            float2 dTileUV = frac(float2(v_worldPos.x, -v_worldPos.y) / uT.cementWUPT);
            int dnX = (dTileUV.x > 0.5) ? (ctX + 1) : (ctX - 1);
            int dnY = (dTileUV.y > 0.5) ? (ctY + 1) : (ctY - 1);
            if (dnX >= 0 && dnX < uT.mapSide && dnY >= 0 && dnY < uT.mapSide) {
                uint dnw = uC_cementWordsF[dnX + dnY * uT.mapSide];
                bool dnValid      = (dnw & 0x80000000u) != 0u;
                bool dnTransition = (dnw & 0x40000000u) != 0u;
                if (dnValid && !dnTransition) {
                    uint dLayerIdx = dnw & 0xFFFFu;
                    base = u_cementArt.SampleGrad(float3(dTileUV, float(dLayerIdx)), cGx, cGy).rgb * cementReceiverLight();  // CEMENT-NIGHT-LIGHT-1
                    pureConcrete = 1.0;
                    cementHit = true;   // as GL's diag-connect branch
                }
            }
        }
    }

    const float dvSlabCover = pureConcrete, dvRoadCover = roadCoverage;   // the ground's own planes, for the hard mismatch view
    // SEABED-CEMENT-1: cement words that bake under the sea (the mc2_02 dark square) take the seabed look, blending
    // in with water depth from the waterline so a pad that reaches the shore still reads as a pad in the shallows.
    float seaCover = LM(16) ? 0.0 : smoothstep(0.5, 3.0, uT.shorelineWaterElev - v_worldPos.z);
    roadCoverage *= 1.0 - seaCover;
    if (cementHit || pureConcrete > 0.0) {
        base = lerp(base, seabedBase, seaCover);
        pureConcrete *= 1.0 - seaCover;
        cementHit = cementHit && seaCover < 0.5;
    }
    // ROAD-PBR-1: road/pad art enters the terrain base material as albedo + coverage, flat-lit like a cement slab,
    // so the terrain sun, static/RT/dynamic shadows, pool lights, wet sheen and fog apply once (no second composite).
    if (roadCoverage > 0.0) {
        base = lerp(base, roadAlbedo, roadCoverage);
        pureConcrete = lerp(pureConcrete, 1.0, roadCoverage);
        cdRoad = roadCoverage > 0.5 ? (roadPad ? 0.0 : 1.0) : cdRoad;
        cementHit = cementHit || roadCoverage > 0.5;
    }
    // AIRFIELD-WORN: broken-away slab is natural ground from here on (mc2_01 only, bit 64)
    if (!cached && TS_wornTable && pureConcrete > 0.0) {
        cdAirfieldGround(v_worldPos.xy, uEnv.sunDirLive.xy, base, pureConcrete, materials);
        mv_lampMaterials = materials;   // the late detail resolve must see the same ground
        cementHit = cementHit && pureConcrete > 0.5;
    }

    if (kCsmDebugMode == 15) { fragColor = float4(pureConcrete, cementHit ? 1.0 : 0.0, TS_useCement != 0 ? 1.0 : 0.0, 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
    if (kCsmDebugMode == 16) { fragColor = float4(float(dbgCw >> 31u), float((dbgCw >> 30u) & 1u), float((dbgCw >> 23u) & 1u), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
    // ★VK-TERRAIN-LIGHTING compose. Mirrors terrain_lod_chunk.frag:889-928 (the NdotL
    // relief band + baked static sun shadow, cement flat-lit). Terrain
    // normal is the flat-up (0,0,1) the GBuffer1 encodes and GL's calcShadow uses as
    // shadowN. Gate TS_lightingEnabled==0 -> lit==base (identity) -> byte-identical to
    // the pre-lighting frame. DEFERRED vs GL: detail-normal/POM/macro-variation relief,
    // the DYNAMIC (mech/building) shadow, and hemisphere ambient fill.
    // VK-PARITY-F3: GL baseColor pipeline (terrain_lod_chunk.frag:1546-1565,1628,1636-1663,
    // 1838-1845) -- default-ON in GL, previously absent here so VK terrain albedo was the raw
    // colormap (darker and less blue than GL on shaded/grassy ground, day and night):
    //   materialTint blend (tintStrength = lerp(0.18..0.50 by luma, 0.85, snow) * scale),
    //   restore authored cement tone, cliff desaturate+darken toward rock on steep MACRO slope,
    //   world-space break-up noise (0.78..1.18), snow brightness dampen.
    // Overlay-sidecar coverage is 0 in VK (sidecar not fed), matching GL when OVERLAY_V2 is off.
    // One baked blend feeds tint, detail and shoreline affinity.
    if (TS_authoredMaterialsOnly) materials = float4(0.0);
    // AIRFIELD-WORN: the cache holds the broken-away ground's colour; the live ground terms need its material weights too
    uint awWord; float2 awF;
    if (cached && TS_wornTable && cdAirfieldWord(v_worldPos.xy, awWord, awF) && awWord != 0u) {
        float3 awBase = base;
        float awConcrete = 1.0;
        cdAirfieldGround(v_worldPos.xy, uEnv.sunDirLive.xy, awBase, awConcrete, materials);
        mv_lampMaterials = materials;
    }
    // No snow below the water: the cook lays none there, only the paving's share comes from the shore's snow.
    if (mv_snowSlabOn() && v_worldPos.z < uT.shorelineWaterElev) materials.z = 0.0;
    float materialSnow = materials.z;
    float4 materialW = float4(max(1.0 - materials.x - materials.y - materials.w, 0.0), materials.x, materials.y, materials.w);
    float3 baseNormal = mv_smoothTerrainNormal(v_worldPos.xy);
    if (mv_snowOn()) {
        // Snow takes its whole share from the ground classes: without this the rock remainder stays 1 under full snow.
        mv_snowDx = ddx(v_worldPos.xy); mv_snowDy = ddy(v_worldPos.xy);
        const float cover = mv_snowCover(materialSnow) * smoothstep(0.40, 0.65, abs(baseNormal.z));   // walls keep their rock
        materialW.yz *= (1.0 - cover) / max(1.0 - materialSnow, 0.004);
        materialW.x = max(1.0 - materialW.y - materialW.z - materialW.w - cover, 0.0);
        if (TS_colormapReady != 0 && materialW.w < 0.5 && v_worldPos.z >= uT.shorelineWaterElev &&
            !(mv_snowSlabOn() && pureConcrete > 0.0))   // pads and the bed keep their paint
            base = mv_snowBare(base, materials.z, saturate((uEnv.sceneLight.x - 0.55) / 0.45));
        const bool slab = mv_snowSlabOn() && pureConcrete > 0.99;   // its edge shade and specks would pepper the slab
        if (!slab) base = mv_snowGround(base, cover);
        materialSnow = slab ? cover : cover * (1.0 - 0.8 * mv_snowSpeck(cover));
    }
    TerrainCacheSample tc = (TerrainCacheSample)0;
    float2 tcDx = float2(0.0), tcDy = float2(0.0);
    float tcSand = 0.0;
    bool tcDetailPending = false;
    if (cached) {
        tcDx = ddx(v_worldPos.xy); tcDy = ddy(v_worldPos.xy);
        if (kGroundSkipDetail != 0) tc = terrainCacheSamplePart(v_worldPos.xy + seabedOffset, tcDx, tcDy, false);
        else tc = terrainCacheSample(v_worldPos.xy + seabedOffset, tcDx, tcDy);
        base = tc.albedo.rgb;
        // Never zeroed in a lean class: the 8-bit neutral 0.5 reads back as 128/255, a 1/255 concrete weight on all natural ground.
        pureConcrete = saturate(tc.albedo.a * 2.0 - 1.0);
        tcSand = saturate(1.0 - tc.albedo.a * 2.0);
        cementHit = pureConcrete > 0.5;
        if (kGroundSkipDetail != 0 && pureConcrete == 0.0 && TS_lightingEnabled != 0 && TS_detailEnabled != 0 && !TERRAIN_CUT_DETAIL && TS_detailReady != 0 && uT.detailStrength != 0.0)
            tcDetailPending = true;
        else {
            if (kGroundSkipDetail != 0) tc.detail = terrainCacheSamplePart(v_worldPos.xy + seabedOffset, tcDx, tcDy, true).detail;
            cdRoad = tc.detail.a;
            roadCoverage = pureConcrete * cdRoad;   // the road relief weight
        }
    }
    float3 prelitBase = base;
    float delitShare = LM(32) ? 0.0 : (1.0 - pureConcrete) * (1.0 - smoothstep(0.55, 0.85, abs(baseNormal.z)));
    const bool cliffReferenceEligible = !TS_authoredMaterialsOnly && TS_colormapReady != 0 &&
        (delitShare > 0.0 || (TS_lightingEnabled != 0 && TS_detailEnabled != 0 && pureConcrete < 1.0 &&
                             (TS_concreteDetail & 2) != 0 && cliffRockWeight(abs(baseNormal.z)) > 0.01));
    // Cached base color skips delighting. Only a covered cliff can still need the reference.
    mv_deferCliffReference = cached && cliffReferenceEligible;
    if (!cached && cliffReferenceEligible) mv_cliffRefLuma = cliffReferenceLuma(v_worldPos.xy);
    if (!TS_authoredMaterialsOnly && delitShare > 0.0 && TS_colormapReady != 0 && !cached) {
        float gain = cliffDelightGain(dot(base, float3(0.299, 0.587, 0.114)), mv_cliffRefLuma);
        base *= lerp(1.0, gain, delitShare);
    }
    // The stock colormap carries sun-cast shadows baked into the burn-in (broad dark blotches). At night the sun is gone, so
    // flat natural ground relaxes those toward the wide neighbourhood brightness; hue and the bounded gain are the cliff delight's.
    if (!TS_authoredMaterialsOnly && TS_colormapReady != 0 && moverFrame.light.x > 0.0 && !cached) {
        float nightShare = (1.0 - pureConcrete) * moverFrame.light.x * (1.0 - delitShare);
        if (kTerrainTapCull == 0 || nightShare > 0.0) {
            // The baked sun shadow is a broad, hue-neutral darkening: the gain is the wide neighbourhood mean over the ~200 wu mean
            // (not over the texel), so it flattens only what is dark at blotch scale and leaves tracks, burns and rocks their own
            // contrast; a patch whose hue differs from its surroundings (dark soil) is not a shadow and is left alone.
            float3 meanMid = colormapMeanColor(v_worldPos.xy, 192.0), meanWide = colormapMeanColor(v_worldPos.xy, 1536.0);
            float lumMid = dot(meanMid, float3(0.299, 0.587, 0.114)), lumWide = dot(meanWide, float3(0.299, 0.587, 0.114));
            float hueMatch = 1.0 - smoothstep(0.08, 0.25, length(meanMid / max(lumMid, 0.012) - meanWide / max(lumWide, 0.012)));
            float gainN = lerp(1.0, clamp(lumWide / max(lumMid, 0.012), 1.0, 3.0), hueMatch);
            base *= lerp(1.0, gainN, nightShare);
        }
    }
    float3 baseColor = base;
    float F3pc = pureConcrete;
    if (!TS_authoredMaterialsOnly && !cached) {
        float4 f3W = materialW; float f3Snow = materialSnow;
        f3W = lerp(f3W, float4(0.0, 0.0, 0.0, 1.0), F3pc);
        f3Snow *= (1.0 - F3pc);
        float3 materialTint = float3(uT.tintRockR, uT.tintRockG, uT.tintRockB) * f3W.x
                          + float3(uT.tintGrassR, uT.tintGrassG, uT.tintGrassB) * f3W.y
                          + float3(uT.tintDirtR, uT.tintDirtG, uT.tintDirtB) * f3W.z
                          + float3(uT.tintConcreteR, uT.tintConcreteG, uT.tintConcreteB) * f3W.w
                          + float3(uT.tintSnowR, uT.tintSnowG, uT.tintSnowB) * f3Snow;
        float snowPaint = 0.0;
        if (mv_snowOn()) {   // the ground under the snow keeps its own tint; the snow itself is laid on below
            snowPaint = f3Snow; f3Snow = 0.0;
            materialTint = (materialTint - float3(uT.tintSnowR, uT.tintSnowG, uT.tintSnowB) * snowPaint) / max(1.0 - snowPaint, 0.004);
        }
        float colLum    = dot(base, float3(0.299, 0.587, 0.114));
        float tintBase  = lerp(0.18, 0.50, smoothstep(0.1, 0.6, colLum));
        float tintStr   = lerp(tintBase, 0.85, f3Snow) * uT.tintStrengthScale;
        baseColor = lerp(base, materialTint, tintStr);
        // Cement: restore the authored colormap tone (concreteColorBlend = sqrt(pureConcrete)).
        baseColor = lerp(baseColor, base, sqrt(clamp(F3pc, 0.0, 1.0)));
        // Cliff: desaturate + darken toward rock on steep MACRO slope (un-perturbed).
        float macroNzF3 = baseNormal.z;
        float cliffBlend = 1.0 - smoothstep(0.55, 0.85, abs(macroNzF3));
        if (!LM(32) && cliffBlend > 0.01) {
            float luma = dot(baseColor, float3(0.299, 0.587, 0.114));
            float3  cliffColor = lerp(float3(luma), float3(uT.tintRockR, uT.tintRockG, uT.tintRockB), 0.6) * 1.0;   // was 0.8: darkened the slope skirt into a halo around cliffs
            // RAVINE-WEATHER-1: horizontal strata on the wall faces (banded by world height, gently warped in plan).
            float sz = v_worldPos.z + 7.0 * sin(v_worldPos.x * 0.009 + 1.3) + 5.0 * sin(v_worldPos.y * 0.012 + v_worldPos.x * 0.004);
            cliffColor *= 1.0 + 0.18 * (0.55 * sin(sz * 0.17) + 0.3 * sin(sz * 0.43 + 1.7) + 0.15 * sin(sz * 1.07 + 0.4));
            baseColor = lerp(baseColor, cliffColor, cliffBlend * 0.7 * (1.0 - F3pc));
        }
        // World-space two-octave break-up noise (non-snow, non-concrete).
        float noiseBlend = cookedBreakup;
        if (TS_colormapReady < 2) {
            float lowFreq = fbm(v_worldPos.xy * 0.0035, 3) * 0.5 + 0.5;
            float highFreq = fbm(v_worldPos.xy * 0.018, 2) * 0.5 + 0.5;
            noiseBlend = lerp(lowFreq, highFreq, 0.55);
        }
        float breakup = lerp(0.78, 1.18, noiseBlend);
        baseColor *= lerp(1.0, breakup, (1.0 - f3Snow) * (1.0 - F3pc));
        baseColor *= lerp(1.0, uT.snowBrightnessDampen, f3Snow);
        if (snowPaint > 0.0)
            baseColor = lerp(baseColor, mv_snowColour(base, saturate((uEnv.sceneLight.x - 0.55) / 0.45)), snowPaint);
        // GroundRockLook bit 1 (owner 12-09, "isn't it night?"): by night the prelit colormap's bright ground (bare rock, snow) rolls off toward
        // moonlit grey-blue; dark ground is untouched. Pools, mechs and props light separately.
        // Bit 32 is the gentler step of the same roll-off (higher knee, softer curve: bare rock stays readable as moonlit rock instead of near black).
        if ((TS_groundLook & 33) != 0 && uEnv.sceneLight.x < 1.0) {
            float night = saturate((1.0 - uEnv.sceneLight.x) / 0.45);   // 0 by day, 1 at full night (kNightGroundScale 0.55)
            float gl = dot(baseColor, float3(0.299, 0.587, 0.114));
            const bool gentle = (TS_groundLook & 32) != 0;
            const float kKnee = gentle ? 0.32 : 0.18;
            float gc = gl > kKnee ? kKnee * pow(gl / kKnee, gentle ? 0.55 : 0.25) : gl;
            // Owner 12-10 "night ground too blue": the tint was (0.80, 0.93, 1.15), B/R 1.44. Now half the authored hue is kept (the rock's warm brown
            // would otherwise sit under any cool tint) and the moon tint is a faint cool (B/R 1.07), so the lit ground reads neutral grey (B/R ~1.0).
            const float3 kMoonTint = float3(0.97, 1.0, 1.04);
            float3 moonBase = lerp(baseColor, float3(gl), 0.5);
            float3 moonCol = moonBase * (gc / max(gl, 1e-4)) * (kMoonTint / dot(kMoonTint, float3(0.299, 0.587, 0.114)));
            baseColor = lerp(baseColor, moonCol, night * (1.0 - F3pc));
        }
        // GroundRockLook bits 64 / 128 (owner 12-09, "good except the actual ground being too bright"): the ground's own unlit night body is
        // scaled down (x0.55 / x0.35). Lamp pools are added after the lit body, so cones stay bright against the darker ground.
        if ((TS_groundLook & 192) != 0 && uEnv.sceneLight.x < 1.0) {
            float night = saturate((1.0 - uEnv.sceneLight.x) / 0.45);
            baseColor *= lerp(1.0, (TS_groundLook & 128) != 0 ? 0.35 : 0.55, night * (1.0 - F3pc));
        }
    }
    // GROUND-MOTTLE-REF3 (owner ref 3): a world-space olive / yellow-green sward mottled with dry straw patches
    // (5-30 m) on natural ground, straw toward the coast, never on concrete/roads/runway, rock, cliffs, snow or
    // the beach band. The field is shared with the vegetation shaders (include/world_patch_noise.slang).
    float gmFootprint = wpnFootprint(v_worldPos.xy);   // derivatives outside the branches below
    const float2 surfDx = ddx(v_worldPos.xy), surfDy = ddy(v_worldPos.xy);

    // SHORELINE-SAND-1: the beach is sand, a ground material of its own blended in toward the waterline (see terrain_tier1.frag).
    float sandW = 0.0, sandWet = 0.0;
    if (cached) {
        sandW = tcSand;
        if (TS_shorelineOn > 1 && sandW > 0.001) {   // the wet band moves with the swash: evaluated live
            float aboveS = v_worldPos.z - uT.shorelineWaterElev;
            float nFine = fbm(v_worldPos.xy * 0.063 + 11.0, 2);
            float swashPh = uT.shorelineTime * uT.shoreSwashSpeed + dot(v_worldPos.xy, float2(0.003, 0.002));
            float runUp = 2.6 * (0.52 + 0.48 * max(sin(swashPh), 0.85 * sin(swashPh - 1.0)));
            sandWet = sandW * (1.0 - smoothstep(runUp * 0.5, runUp + 0.8, aboveS + nFine * 0.6));
        }
    } else if (TS_shorelineOn > 1 && kPlanarReflection == 0 && !TS_authoredMaterialsOnly) {
        float aboveS = v_worldPos.z - uT.shorelineWaterElev;
        if (aboveS < 8.0 && aboveS > -40.0) {
            float tanS = length(mv_coarseGradient);
            float nSlow = fbm(v_worldPos.xy * 0.017 + 3.0, 2), nFine = fbm(v_worldPos.xy * 0.063 + 11.0, 2);
            float runS = max(aboveS, 0.0) / max(tanS, 0.05);
            float rise = 1.0 - smoothstep(1.0 * SAND_BAND, 5.0 * SAND_BAND, aboveS + (nFine * 1.7 + nSlow * 1.4) * SAND_BAND);
            float reach = 1.0 - smoothstep(22.0 * SAND_BAND, 95.0 * SAND_BAND, runS + (nSlow * 36.0 + nFine * 14.0) * SAND_BAND);
            float gentle = 1.0 - smoothstep(0.23, 0.42, tanS);
            float dry = smoothstep(0.12, 0.55, clamp(materialW.x + materialW.z + 0.35 * materialW.y, 0.0, 1.0));
            float sub = 1.0 - smoothstep(4.0, 40.0, -aboveS);
            sandW = rise * reach * gentle * dry * sub * (1.0 - F3pc) * (1.0 - materialSnow);
            // Wet sand: sand-coloured and darker, a pure function of the wave phase (the water shader's swashPhase); no frame history.
            float swashPh = uT.shorelineTime * uT.shoreSwashSpeed + dot(v_worldPos.xy, float2(0.003, 0.002));
            float runUp = 2.6 * (0.52 + 0.48 * max(sin(swashPh), 0.85 * sin(swashPh - 1.0)));
            sandWet = sandW * (1.0 - smoothstep(runUp * 0.5, runUp + 0.8, aboveS + nFine * 0.6));
        }
    }
    const bool surfGround = uT.shoreSwashRunAmp < 0.0;   // WATER-SHORE-REDO (shore variety 5): ssGround below replaces this wet band
    if (baking || surfGround) sandWet = 0.0;
    if (texSize3D(u_matNormalArray).z > MAT_LAYER_SAND) mv_sandW = sandW;

    if (uT.groundMottleOn != 0 && !cached) {
        float natural = materialW.y + materialW.z;   // grass + dirt: the natural-ground weight
        float slopeClean = smoothstep(0.80, 0.92, abs(baseNormal.z));   // steep ground keeps the cliff/rock look
        // uT.vegetationEnabled carries the vegetation switch (see vulkan_terrain_island_run.cpp): the mottle is vegetation, off with it.
        float wMottle = (uT.vegetationEnabled != 0 ? 1.0 : 0.0) * clamp(natural, 0.0, 1.0) * (1.0 - materialSnow) * (1.0 - F3pc) * slopeClean;
        float coastDry = 0.0;
        if (TS_shorelineOn != 0 && !(kPlanarReflection != 0 && kReflectNoShore != 0)) {
            float aboveW = v_worldPos.z - uT.shorelineWaterElev;
            float nzm = clamp(abs(baseNormal.z), 0.0, 0.9995);
            float horiz = max(aboveW, 0.0) * (nzm / max(sqrt(max(1.0 - nzm * nzm, 1e-6)), 0.03));
            wMottle *= smoothstep(GM_BEACH_WU * 0.5, GM_BEACH_WU, horiz);   // the beach sand band stays clean
            coastDry = 1.0 - smoothstep(GM_BEACH_WU, GM_COAST_DRY_WU, horiz);
        }
        if (wMottle > 0.001) {
            float2 gmField = worldPatchField(v_worldPos.xy, gmFootprint);
            float3 gmCol = worldPatchColor(gmField, coastDry * 0.7);
            // Keep part of the authored colormap brightness variation (luma transfer), take the palette hue.
            float lb = dot(baseColor, float3(0.299, 0.587, 0.114));
            float lt = dot(gmCol, float3(0.299, 0.587, 0.114));
            // Dark soil (night maps, scorched or shaded colormap) keeps its own brightness: the mottle never lightens it.
            float keep = lerp(1.0, GM_LUMA_KEEP, smoothstep(0.12, 0.26, lb));
            gmCol *= lerp(1.0, clamp(lb / max(lt, 1e-3), 0.3, 1.5), keep);
            baseColor = lerp(baseColor, gmCol, wMottle * GM_STRENGTH * (1.0 - sandW));
        }
    }
    if (cached) baseColor *= 1.0 - 0.34 * sandWet;
    else if (sandW > 0.001) {
        // Sand colour: the colormap's own light and shade (luma) carries over, the hue is sand; wet sand is darker and a little more saturated.
        float lbS = dot(baseColor, float3(0.299, 0.587, 0.114));
        float lS = clamp(lbS * SAND_LUMA_GAIN + SAND_LUMA_LIFT, 0.0, 0.9);
        lS *= 1.0 - 0.34 * sandWet;
#if SAND_MODE == 1
        float3 cmChroma = baseColor / max(lbS, 0.02);
        float3 sandChroma = SAND_HUE / dot(SAND_HUE, float3(0.299, 0.587, 0.114));
        float3 sandCol = lS * lerp(clamp(cmChroma, float3(0.5), float3(1.7)), sandChroma, 0.5);
#else
        float3 sandCol = SAND_HUE * (lS / dot(SAND_HUE, float3(0.299, 0.587, 0.114)));
#endif
        sandCol = lerp(float3(dot(sandCol, float3(0.299, 0.587, 0.114))), sandCol, 1.0 + 0.25 * sandWet);
        baseColor = lerp(baseColor, sandCol, sandW * 0.92);
    }

    ffDx = ddx(v_worldPos.xy); ffDy = ddy(v_worldPos.xy);   // litter: gradients from before any divergent branch
    // Uniform flow, close to use: avoid keeping the footprint live through cement/tint work.
    float2 detailUv = (v_worldPos.xy + seabedOffset) * (uT.detailTiling / MATV_WU_PER_TILE);
    float2 detailUvDx = ddx(detailUv), detailUvDy = ddy(detailUv);
    mv_detailTexelGM = sqrt(abs(detailUvDx.x * detailUvDy.y - detailUvDx.y * detailUvDy.x)) * float(texSize2D(u_matNormalArray).x);
    if (!TS_authoredMaterialsOnly && !TERRAIN_CUT_DETAIL && TS_lightingEnabled != 0 &&
        TS_detailEnabled != 0 && TS_detailReady != 0 && uT.detailStrength != 0.0 && pureConcrete < 1.0) {
        // The canopy mask shares the colormap atlas UVs and the forest normal layer's availability.
        if (!LM(4) && TS_colormapReady != 0 && texSize3D(u_matNormalArray).z > MAT_LAYER_FOREST)
            mv_forestMix = u_forestMask.SampleLevel(float2((v_worldPos.x - uT.atlasTopLeftX) * uT.atlasOneOverWorldUnits,
                                                       (uT.atlasTopLeftY - v_worldPos.y) * uT.atlasOneOverWorldUnits), 0.0).r;
        float grass = materialW.y * (1.0 - mv_forestMix) * (1.0 - pureConcrete) * (1.0 - seaCover)
                    * smoothstep(0.75, 0.95, baseNormal.z);
        int3 grassSize = texSize3D(u_grassAlbedo);
        if (!cached && grass > 0.001 && grassSize.x > 1 && grassSize.z == 1) {
            float scale = MATV_TILING.y;
            float4 mean = u_grassAlbedo.SampleLevel(float3(0.5, 0.5, 0.0), float(textureQueryLevels(u_grassAlbedo) - 1));
            float3 turf = hexTileGrad(u_grassAlbedo, 0.0, detailUv * scale, detailUvDx * scale,
                                    detailUvDy * scale, 1.0, false, mean).rgb;
            // Keep the prelit macro colour while the turf supplies local albedo variation.
            baseColor *= lerp(float3(1.0), clamp(turf / max(mean.rgb, float3(0.01)), 0.35, 1.65), grass);
        }
    }
    if (ffOn() && !baking && !TS_authoredMaterialsOnly && TS_colormapReady != 0)   // live only: a cache texel cannot hold a leaf
        ffApply(v_worldPos, baseNormal.z, sandW, seaCover, materialSnow, pureConcrete, baseColor);
    if (baking) {
        float2 bakeN = float2(0.0);
        float bakeAo = 1.0;
        if (!TS_authoredMaterialsOnly && TS_lightingEnabled != 0 && TS_detailEnabled != 0 && TS_detailReady != 0 &&
            uT.detailStrength != 0.0 && pureConcrete < 1.0) {
            float4 bakeW = mv_groundDetailWeights(materialW, baseNormal.z);
            if (SD_A || SD_B || SD_E) sdPaint = sdPainted(baseColor);
            if (SD_E) sdEarthW = sdEarth(bakeW, materialW.z, baseNormal.z);
            if (SD_OWN) sdOwnSand(bakeW, materialW.z, baseNormal.z, v_worldPos.xy);
            float3 dN = mv_detailNormal(bakeW, materialSnow, v_worldPos.xy, baseNormal.z, detailUvDx, detailUvDy);
            bakeN = dN.xy;
            bakeAo = 1.0 - 0.45 * clamp(length(mv_cavityNormal.xy * uT.detailStrength) * 1.2, 0.0, 1.0);
            bakeAo = lerp(bakeAo, lerp(bakeAo, mv_srcAoSum / max(mv_srcAoW, 1e-4), clamp(mv_srcAoW, 0.0, 1.0)), uT.groundAoSource);
            baseColor *= 1.0 + mv_sandGrain * SAND_GRAIN * mv_sandW;
        }
        fragColor = float4(saturate(baseColor), 0.5 + 0.5 * saturate(pureConcrete) - 0.5 * saturate(sandW));
        GBuffer1 = float4(saturate(bakeN * (0.5 / kCacheSlopeRange) + 0.5), saturate(bakeAo), saturate(cdRoad));
        return;
    }
    // Continuous world derivatives, before any divergent material branch or POM.
    float3 cliffDx = ddx(v_worldPos) / MATV_CLIFF_TS;
    float3 cliffDy = ddy(v_worldPos) / MATV_CLIFF_TS;
    float cliffSize = float(texSize2D(u_matNormalArray).x);
    float3 cliffLod = max(float3(0.0), 0.5 * log2(max(float3(1e-12), cliffSize * cliffSize * float3(
        max(dot(cliffDx.yz, cliffDx.yz), dot(cliffDy.yz, cliffDy.yz)),
        max(dot(cliffDx.xz, cliffDx.xz), dot(cliffDy.xz, cliffDy.xz)),
        max(dot(cliffDx.xy, cliffDx.xy), dot(cliffDy.xy, cliffDy.xy))))));
    float snowOnSlab = 0.0;
    if (mv_snowSlabOn() && pureConcrete > 1.5 / 255.0 && v_worldPos.z >= uT.shorelineWaterElev)
        snowOnSlab = mv_snowSlab(materials, pureConcrete,baseColor, materialSnow);
#ifdef MC2_CLIFF_STRIP
    HeadlandRock rock = headlandRock(v_worldPos, v_cliffShare, scanNormal, scanMaterial, baseNormal.z);
    const float3 dvSrcAlbedo = lerp(baseColor, rock.albedo, rock.weight);
    base = lerp(base, rock.albedo, rock.weight);
#else
    const float3 dvSrcAlbedo = baseColor;   // scene debug views: clay / lighting only shade a constant albedo
#endif
    baseColor = dvAlbedo(baseColor);
    base = dvAlbedo(base);
    float3 lit = base;
    float3 gbufN = float3(0.0, 0.0, 1.0);   // GBuffer1 rgb: the lit surface normal (flat-up when lighting is off)
    float gbufShadow = 1.0;                 // the sun/moon shadow term, kept for screen_shadow_soften.frag
    if (TS_lightingEnabled != 0) {
        float3 lightDir = uEnv.sunDirLive.xyz;
        // Colormaps are prelit: authored burnins, or sources baked by the loader.
        // Only detail relative to the macro normal may modulate that illumination.
        // Cement retains its authored slab normal and receives the same visibility.
        float3 N = float3(0.0, 0.0, 1.0);                            // flat-up terrain normal (default)
        bool resolveLampNormal = false;
        float3 dbgBaseN = float3(0.0, 0.0, 1.0); float3 dbgDN = float3(0.0);  // CSM-BLACKOUT-RECON-1 taps
        float cacheSrcAoW = 0.0;
        float cacheAo = cached && !tcDetailPending ? tc.detail.b : 1.0;   // TERRAIN-CACHE-PROTO: cached material AO, plus the near high-pass below
        if (TS_detailEnabled != 0 && pureConcrete < 1.0) {
            float3 baseN = baseNormal;
            float4 detailW = mv_groundDetailWeights(materialW, baseN.z);
            if (SD_A || SD_B || SD_E) sdPaint = sdPainted(baseColor);
            if (SD_E) sdEarthW = sdEarth(detailW, materialW.z, baseN.z);
            float sdOwn = 0.0;
            if (SD_OWN) sdOwn = sdOwnSand(detailW, materialW.z, baseN.z, v_worldPos.xy);
            float3 dN    = float3(0.0);
            if ((TS_groundLook & 4) != 0 && !TS_authoredMaterialsOnly && !TERRAIN_CUT_DETAIL && TS_detailReady != 0 && detailW.x > 0.02)
                mv_groundPomShift = mv_groundParallax(v_worldPos.xy + seabedOffset, max(log2(max(mv_detailTexelGM, 1e-6)), 0.0)) * detailW.x;
            float liveShare = 0.0;   // mode 2: share of the live detail normal and material AO over the cached ones
            bool skipStoredDetail = false;
            if (cached && !TERRAIN_CUT_DETAIL && TS_detailReady != 0) {
                // Both detail paths take source AO only from turf above the layer cutoff.
                float turf = detailW.y * (1.0 - mv_forestMix) * (1.0 - mv_sandW);
                if (uT.detailStrength != 0.0 && turf > 0.01) cacheSrcAoW = turf;
                if (uCache.level[0].w > 1.5 && uT.detailStrength != 0.0)   // full once a texel spans 2 pixels on the finer axis, none at 1
                    liveShare = saturate((uCache.level[1].w > 1.5 ? uCache.level[2].x : uCache.level[1].w > 0.5 ? uCache.level[1].x : uCache.level[0].x) / max(min(length(tcDx), length(tcDy)), 1e-4) - 1.0);   // level[1].w: reach the live detail out to the level 1 (1) or level 2 (2) texel (MC2_TERRAIN_CACHE_LIVE_REACH)
                if (tcDetailPending) {
                    skipStoredDetail = liveShare == 1.0 && !any(mv_groundPomShift != float2(0.0));
                    if (!skipStoredDetail) {
                        tc.detail = terrainCacheSamplePart(v_worldPos.xy + seabedOffset, tcDx, tcDy, true).detail;
                        cacheAo = tc.detail.b;
                        cdRoad = tc.detail.a;
                    }
                    tcDetailPending = false;
                }
                float2 n2 = tc.detail.rg;
                if (any(mv_groundPomShift != float2(0.0)))   // the parallax shift moves the normal lookup only
                    n2 = terrainCacheSample(v_worldPos.xy + seabedOffset + mv_groundPomShift, tcDx, tcDy).detail.rg;
                dN = float3((n2 * 2.0 - 1.0) * kCacheSlopeRange, 0.0);
                dN.xy += terrainCacheNearDetail(detailW, baseN.z, detailUv + mv_groundPomShift * (uT.detailTiling / MATV_WU_PER_TILE),
                                                tcDx, tcDy, detailUvDx, detailUvDy, cacheAo);
            }
            if (!cached && TS_authoredMaterialsOnly && uT.reserved220 > 1.0 && TS_detailReady != 0 &&
                !TERRAIN_CUT_DETAIL && uT.detailStrength != 0.0)
                dN = mv_authoredDetailNormal(v_worldPos.xy, detailUvDx, detailUvDy);
            if ((!cached || liveShare > 0.0) && !TS_authoredMaterialsOnly && !TERRAIN_CUT_DETAIL && TS_detailReady != 0 && uT.detailStrength != 0.0) {
                if (cached || TS_aoMatOn || mv_needDetail(baseN, lightDir, detailW, materialSnow, v_worldPos, normalLightFloor)) {
                    float3 live = mv_detailNormal(detailW, materialSnow, v_worldPos.xy + seabedOffset + mv_groundPomShift, baseN.z, detailUvDx, detailUvDy);
                    if (cached) {
                        float liveAo = 1.0 - 0.45 * clamp(length(mv_cavityNormal.xy * uT.detailStrength) * 1.2, 0.0, 1.0);
                        liveAo = lerp(liveAo, lerp(liveAo, mv_srcAoSum / max(mv_srcAoW, 1e-4), clamp(mv_srcAoW, 0.0, 1.0)), uT.groundAoSource);
                        if (skipStoredDetail) { cacheAo = liveAo; dN = live; }
                        else {
                            cacheAo = lerp(cacheAo, liveAo, liveShare);
                            dN = lerp(dN, live, liveShare);
                        }
                    } else dN = live;
                } else {
                    resolveLampNormal = true;
                }
            }
            float3 macroPert = float3(baseN.xy / max(baseN.z, 0.2) * uT.nfhStrength, 1.0);
            float3 pert = macroPert + float3(dN.xy * uT.detailStrength * (((TS_groundLook & 16) != 0) ? lerp(1.0, 0.45, detailW.x) : 1.0), 0.0);
            N = normalize(pert);
            const float3 sdSandN = N;
            if (!TS_authoredMaterialsOnly) {
                // Side projection: the detail normal laid from above is taken off the faces the rock is projected onto from the side.
                const float sdSide = crSideShare(baseN.z);
                if (sdSide > 0.0) N = normalize(lerp(N, normalize(macroPert), sdSide));
                // TERRAIN-TAP-CULL: every reader of `blocked` returns early without rock or navigable weight (desert uses it on flats).
                bool cliffRead = kTerrainTapCull == 0 || (TS_concreteDetail & 4) != 0 || detailW.x > 0.01 || cliffRockWeight(abs(baseN.z)) > 0.01;
                float blocked = cliffRead ? crTerrainCliff(v_worldPos.xy) : 0.0;
                // Earth banks up to about 35 degrees: the cliff material stays only as ledges that follow the height (ragged by noise).
                const float sdBlocked0 = blocked;
                if (SD_E) {
                    const float ledge = smoothstep(0.40, 0.66, wpn_value(float2((v_worldPos.x + v_worldPos.y) / 620.0,
                                                   v_worldPos.z / 17.0 + wpn_value(v_worldPos.xy / 75.0) * 1.3)));
                    // Only from about 33 degrees up: on gentler blocked ground the cliff material's own grain is the only one there is.
                    blocked *= 1.0 - saturate(materialW.z * 1.5) * sdBand(baseN.z) * (1.0 - smoothstep(0.81, 0.85, abs(baseN.z))) *
                                         sdSoil(materialW.y) * (1.0 - ledge);
                }
                if ((TS_concreteDetail & 2) != 0) crApply(baseN, cliffDx * MATV_CLIFF_TS, cliffDy * MATV_CLIFF_TS, cliffLod, OLD_ROCK(blocked), N, baseColor);
                else if (TS_detailReady >= 2) mv_cliffMaterial(baseN, cliffLod, OLD_ROCK(blocked), N, baseColor);
                // Where the cliff material gave way, keep its darker average, so the bank is as bright as before.
                if (SD_E) baseColor *= 1.0 - 0.25 * (sdBlocked0 - blocked) * cliffRockWeight(abs(baseN.z));
                if (TS_detailReady != 0) crNavigable(baseN, cliffDx * MATV_CLIFF_TS, cliffDy * MATV_CLIFF_TS,
                                                   OLD_ROCK(1.0 - blocked) * saturate((max(detailW.x, cliffRockWeight(abs(baseN.z))) - float(kSp_trimRock) * 0.01) / (1.0 - float(kSp_trimRock) * 0.01)) *
                                                   (mv_snowOn() ? 1.0 - materialSnow : 1.0), N, baseColor);
                if ((TS_concreteDetail & 4) != 0) crDesert(baseN, max(length(cliffDx), length(cliffDy)) * MATV_CLIFF_TS, gmFootprint, (bgOn() ? 0.0 : (1.0 - blocked) * (1.0 - pureConcrete)), (TS_concreteDetail & 16) != 0, N, baseColor);
            }
            else if ((TS_concreteDetail & 8) != 0)   // authored-only biome (moon): its crater rock on the steep faces, everything else stays authored
                crApply(baseN, cliffDx * MATV_CLIFF_TS, cliffDy * MATV_CLIFF_TS, cliffLod, crTerrainCliff(v_worldPos.xy), N, baseColor);
            if (TERRAIN_CUT_DETAIL) N = normalize(macroPert);
            else if (sdOwn > 0.0) N = normalize(lerp(N, sdSandN, sdOwn));
            // Dirt and rock have no colour layer: where the drawn normal leans off the smooth slope (clod flanks, joints) the ground
            // is a little darker and redder, flat tops lighter. No read; works from the cache's normal and the rock's alike.
            if (SD_B) {
                const float3 flank = N / max(N.z, 0.2) - normalize(macroPert) / max(normalize(macroPert).z, 0.2);
                const float lean = saturate(length(flank.xy) * 1.6);
                baseColor *= lerp(float3(1.0), lerp(float3(1.13, 1.12, 1.10), float3(0.72, 0.70, 0.67), lean), sdBand(baseN.z) * sdSoil(detailW.y) * (mv_snowOn() ? 1.0 - materialSnow : 1.0));
            }
            if (ffWeight > 0.0 || ffOutW > 0.0) ffGround(macroPert, N, baseColor);   // forest floor under the crowns
            dbgBaseN = baseN; dbgDN = dN;                        // CSM-BLACKOUT-RECON-1 taps
            N = normalize(lerp(N, float3(0.0, 0.0, 1.0), pureConcrete));
            // Live only, never in the cache: where the live detail has faded out a pixel covers more than the grain.
            if (bgOn()) baseColor *= 1.0 + mv_bgGrain * (cached ? liveShare : 1.0) * (1.0 - pureConcrete) * (mv_snowOn() ? 1.0 - materialSnow : 1.0);
        }
        // Evaluate the ratio after material sampling so its inputs do not stay
        // live across the detail/cliff texture walks. dbgBaseN already retains
        // the macro normal; flat receivers keep its default (0,0,1).
        if (snowOnSlab > 0.0 && TS_detailEnabled != 0 && !TERRAIN_CUT_DETAIL)
            N = normalize(N + float3(snowOnSlab * uT.normalFlatStrength * uT.detailStrength * mv_snowSlope(), 0.0));
        float3 macroN = normalize(float3(dbgBaseN.xy / max(dbgBaseN.z, 0.2) * uT.nfhStrength, 1.0));
        float macroNdotL = max(dot(macroN, lightDir), normalLightFloor);
        // Equal normals give exactly one, including when detail is disabled.
        // Bound the grazing/back-facing ratio rather than re-lighting macro relief.
        float normalLight = clamp(max(dot(N, lightDir), normalLightFloor) / macroNdotL, 0.5, 1.5);
        if (srOn() && ffWeight > 0.0) normalLight = lerp(normalLight, srSunRelief(dot(N, lightDir), dot(macroN, lightDir), macroNdotL, 1.0), ffWeight);
        const float bgShare = bgOn() ? (1.0 - pureConcrete) * (mv_snowOn() ? 1.0 - materialSnow : 1.0) : 0.0;
        if (bgShare > 0.0) normalLight = lerp(normalLight, bgSunRelief(dot(N, lightDir), dot(macroN, lightDir), macroNdotL, lightDir.z), bgShare);
        // The cliff burnin already carries ambient. Only its sun share receives
        // another directional modulation; a back-facing face has no sun to occlude.
        float cliffShare = LM(32) ? 0.0 : (1.0 - pureConcrete) * (1.0 - smoothstep(0.55, 0.85, abs(baseNormal.z)));
        float cliffSun = cliffDirectShare(dot(macroN, lightDir), normalLightFloor);
        normalLight = lerp(normalLight, lerp(1.0, normalLight, cliffSun), cliffShare);
        // Where the slope turns from the sun the ratio above is exactly 1 and the detail is lost: a soft sky-and-side light draws it.
        // It is taken across the macro slope, so the mean brightness stays.
        float sdFill = 1.0;
        if (SD_A) {
            const float3 fill = normalize(float3(-0.5 * lightDir.xy, 1.0));
            float3 across = fill - macroN * dot(fill, macroN);
            // Where the slope nearly faces the fill light there is no across direction: fade the light out. (A level vector there
            // leans against the slope and lifted it by up to 45 % inside a hard edge.)
            across /= max(length(across), 0.1);
            sdFill = clamp(1.0 + 1.3 * dot(N, across), 0.6, 1.45);
        }
        float snowLight = 1.0;   // MC2_SNOW_LOOK: snow carries no painted shade, so the land's own shape gets the real sun
        if (mv_snowOn()) {
            snowLight = clamp(max(dot(macroN, lightDir), normalLightFloor) / max(max(lightDir.z, normalLightFloor), 0.05), 0.45, 1.35);
            // Light scatters inside snow: near, fine and middle relief gets a wrapped light and never a dark flank
            // (about 14 % in the sun, 6 % in shade).
            const float wrapped = (max(dot(N, lightDir), 0.0) + 0.4) / (max(dot(macroN, lightDir), 0.0) + 0.4);
            const float soft = mv_snowNearAmount() * materialSnow;
            normalLight = lerp(normalLight, clamp(wrapped, lerp(0.94, 0.86, saturate(2.0 * snowLight - 1.0)), 1.10), soft);
            normalLight *= lerp(1.0, snowLight, materialSnow * saturate((uEnv.sceneLight.x - 0.55) / 0.45));
            N = normalize(lerp(N, macroN, 0.6 * soft));   // what else reads the normal sees the same soft relief
            // The scans' fine grain is not part of that limit: it shades to about .7 / 1.2.
            if (materialSnow > 0.0) mv_snowNear();   // bare walls keep their rock: the result would be multiplied by 0
            normalLight *= 1.0 + materialSnow * clamp(dot(mv_snowGrain + 0.45 * mv_snowRidge, lightDir.xy) / max(lightDir.z, 0.3), -0.3, 0.2) *
                                     saturate((uEnv.sceneLight.x - 0.55) / 0.45);
        }

        // CONCRETE-ROAD-PBR-DETAIL: detail only (AO, relative sun shading, sheen), MC2 colour stays. Solid slabs only: those
        // fragments skip the material detail-normal fetches, so the two concrete fetches replace them (no net fetch increase).
        float3 cdSpec = float3(0.0);
        float2 cdWpDx = ddx(v_worldPos.xy), cdWpDy = ddy(v_worldPos.xy);   // uniform flow, late: nothing extra stays live through the detail-normal block
#ifdef MC2_RT_SUN_SHADOWS
        rtSunPixelWorld = rtSunFinestPixelWorld(cdWpDx, cdWpDy);   // sun cache screen-footprint switch (rt_terrain_sun_cache.glsl)
        rtSunPixelDx = ddx(v_worldPos); rtSunPixelDy = ddy(v_worldPos);   // the pixel's ground footprint for the cutout filter
#endif
        const float slabBare = pureConcrete - snowOnSlab;   // the concrete relief fades under the snow
        if (!TS_authoredMaterialsOnly && !TERRAIN_CUT_DETAIL && TS_concreteDetail != 0 && slabBare > (kSp_trimConcrete != 0 ? 1.5 / 255.0 : 0.0)) cdApply(cdRoad > 0.5 ? CD_LAYER_ROAD : CD_LAYER_PAD, v_worldPos.xy, cdWpDx, cdWpDy, lightDir, slabBare, baseColor, normalLight, cdSpec, N, normalize(mc2ToRender(uT.cameraPosMC2.xyz) - v_worldPos));
        roadCoverage *= 1.0 - snowOnSlab;
        if (roadCoverage > 0.0) {
            // The road follows the real terrain: carry the macro tilt through the detail normal and take the sun
            // relief relative to the flat slab the other cement receives (the albedo is unlit, unlike the colormap).
            float3 roadN = normalize(float3(N.xy / max(N.z, 0.2) + baseNormal.xy / max(baseNormal.z, 0.2) * uT.nfhStrength, 1.0));
            float roadRelief = clamp(max(dot(roadN, lightDir), normalLightFloor) / max(lightDir.z, normalLightFloor), 0.5, 1.5);
            N = normalize(lerp(N, roadN, roadCoverage));
            normalLight *= lerp(1.0, roadRelief, roadCoverage);
        }
#ifdef MC2_CLIFF_STRIP
        applyHeadland(rock, N, macroN, baseNormal, resolveLampNormal);
#endif
        gbufN = N;

        // Static ground mask and current-frame movers share the same visibility
        // floor. Cement receives both, exactly like the surrounding terrain.
        float3 shadowN=baseNormal;
        float staticS=TS_enableShadows!=0?terrainStaticShadow(v_worldPos):1.0;
        float dynS=(LM(2) || (kPlanarReflection != 0 && kReflectCutMovers != 0)) ? 1.0 : terrainDynamicShadow(v_worldPos,shadowN);
#ifdef MC2_RT_SUN_SHADOWS
        // The ray result only matters below min(staticS, dynS) (shadow = min(M(staticS), dynS), M(x) >= x): that is its ceiling.
        RT_CENSUS_IF(TS_enableShadows!=0, RT_CENSUS_PIXELS);
        if (!LM(1) && TS_enableShadows!=0)
            staticS=rtSunTerrainTreeShadow(v_worldPos,shadowN,staticS,1.0);   // sun weight is world-fixed (a29940ac6): no screen-footprint fade
        if ((!LM(1) || !LM(2)) && TS_enableShadows!=0 && v_worldPos.z>=uT.shorelineWaterElev) {
            const float ceil0 = min(staticS,dynS);
            float term = 1.0;
            if (!LM(1) && !LM(2)) term = rtSunShadowFactorCeil(v_worldPos,shadowN,moverFrame.sun.xyz,false,ceil0);
            else if (!LM(1)) term = rtSunShadowFactorCeilMover(v_worldPos,shadowN,shadowN,0.0,moverFrame.sun.xyz,false,ceil0,false,false);   // mover weight 0: no mover ray
            else if (moverShadowFloor(0.4) < ceil0 && moverShadowFloor(0.4) < 0.999 && dot(shadowN,moverFrame.sun.xyz) > 0.0)   // the mover term alone
                term = min(ceil0, lerp(moverShadowFloor(0.4), 1.0, rtSunMoverVisibilityEx(rtSunRing(v_worldPos,shadowN,moverFrame.sun.xyz,0.0,moverFrame.sun.w),false)));
            else term = ceil0;
            staticS=min(staticS,term);
        }
#endif
        float shadow = min(lerp(staticS, lerp(1.0, staticS, cliffSun), cliffShare), dynS);
        gbufShadow = shadow;
#ifdef MC2_CLIFF_STRIP
        lightHeadland(rock, lightDir, staticS, dynS, baseColor, normalLight, cliffSun, shadow);
#endif
        // CSM-BLACKOUT-RECON-1: one-shot debug viz (env MC2_SHADOW_DEBUG_MODE=N).
        // Resolve before local lighting so the debug inputs do not stay live through its loop. Bypasses the normal composite so each channel can be inspected in
        // isolation on a live capture. No effect when kCsmDebugMode==0.
        if (kCsmDebugMode == 1)      { fragColor = float4(float3(normalLight), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
        else if (kCsmDebugMode == 2) { fragColor = float4(lightDir * 0.5 + 0.5, 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
        else if (kCsmDebugMode == 3) { fragColor = float4(float3(staticS), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
        else if (kCsmDebugMode == 4) { fragColor = float4(float3(dynS), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
        else if (kCsmDebugMode == 5) { fragColor = float4(float3(shadow), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
#ifdef MC2_RT_SUN_SHADOWS
        // Ray-traced sun paths in isolation: 21 the static props (cache or per-pixel rays), 22 the movers TLAS ray (turrets, mechs).
        else if (kCsmDebugMode == 21) { fragColor = float4(float3(rtSunVisibilityMasked(v_worldPos, shadowN, moverFrame.sun.xyz, 0x04u, false)), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
        else if (kCsmDebugMode == 22) { fragColor = float4(float3(rtSunVisibilityMasked(v_worldPos, shadowN, moverFrame.sun.xyz, 0x02u, false)), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
        // 23: which path answers the static-prop sun term: green cache, red traced (texel above the footprint limit), yellow traced
        // (edge test or height check), blue traced (cache not ready), black back-facing.
        else if (kCsmDebugMode == 23) {
            rtSunPath = 0;
            if (dot(shadowN, moverFrame.sun.xyz) > 0.0) terrainSunVisibility(v_worldPos, moverFrame.sun);
            static const float3 pathColor[5] = { float3(0.0), float3(0.0, 1.0, 0.0), float3(1.0, 0.0, 0.0), float3(1.0, 1.0, 0.0), float3(0.0, 0.0, 1.0) };
            fragColor = float4(pathColor[clamp(rtSunPath, 0, 4)], 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return;
        }
#endif
        else if (kCsmDebugMode == 6) { fragColor = float4(baseColor, 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }   // VK-PARITY-F3: albedo (GL MC2_LIGHTING_DEBUG_VIEW=40)
        else if (kCsmDebugMode == 7) { fragColor = float4(float3(clamp(dot(N, lightDir), 0.02, 1.0)), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }   // sun N.L diffuse (GL MC2_LIGHTING_DEBUG_VIEW=sun)
        else if (kCsmDebugMode == 8) { fragColor = float4(N * 0.5 + 0.5, 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }   // surface normal (GL ...=normal)
        else if (kCsmDebugMode == 9) { fragColor = float4(dbgBaseN * 0.5 + 0.5, 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
        else if (kCsmDebugMode == 10) { fragColor = float4(dbgDN * 0.5 + 0.5, 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
        else if (kCsmDebugMode == 13) { float2 rel = N.xy / max(N.z, 0.2) - dbgBaseN.xy / max(dbgBaseN.z, 0.2); fragColor = float4(float3(clamp(length(rel) * 4.0, 0.0, 1.0)), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }   // total detail relief (all classes + rock) over the macro slope, x4
        else if (kCsmDebugMode == 12) { fragColor = float4(prelitBase, 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; } // raw prelit before material/lighting
        // Material weights false colour: rock grey, grass green (forest-floor share yellow), dirt red, concrete blue, snow white.
        else if (kCsmDebugMode == 11) { fragColor = float4(materialW.x * (1.0 - mv_forestMix * smoothstep(0.75, 0.95, dbgBaseN.z)) * float3(0.35) + (materialW.y + materialW.z + materialW.x * smoothstep(0.75, 0.95, dbgBaseN.z)) * mv_forestMix * float3(1.0, 0.9, 0.0) + (1.0 - mv_forestMix) * (materialW.y * float3(0.1, 0.9, 0.1) + materialW.z * float3(0.9, 0.2, 0.1)) +
                                                         materialW.w * float3(0.1, 0.3, 1.0) + float3(materialSnow), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }
        // TERRAIN-26 S1: cliff coverage on the triangles this pass draws (every LOD, morph and patch stitch: no offline surface to drift from).
        // Red = the gameplay blocked-cliff mask, green = CANDIDATE cliff-material coverage (blocked x steep slope weight; not the height blend or detail admission crApply applies), blue = steep navigable rock
        // (crNavigable slopes); red without green = blocked ground the cliff material skips. Under the water plane: dimmed, cyan cast.
        else if (kCsmDebugMode == 30) {   // 30, not 2x: gos_postprocess opens the CSM inset for any value starting with 1 or 2
            float covBlocked = crTerrainCliff(v_worldPos.xy), covSteep = cliffRockWeight(abs(baseNormal.z));
            float3 cov = float3(covBlocked, covBlocked * covSteep, (1.0 - covBlocked) * covSteep);
            if (TS_shorelineOn != 0 && v_worldPos.z < uT.shorelineWaterElev) cov = cov * 0.35 + float3(0.0, 0.08, 0.1);  // encoded: exclude from threshold measurements
            fragColor = float4(cov, 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return;
        }

        float normalSize = float(texSize2D(u_matNormalArray).x);
        float lampLod = resolveLampNormal ? 0.5 * log2(max(max(dot(detailUvDx, detailUvDx), dot(detailUvDy, detailUvDy))
                                                       * normalSize * normalSize, 1e-12)) : 0.0;
        // GROUND-AO-1: occlusion of the ambient/sky share only. The prelit colour carries ambient and sun together, so the sun's
        // share (the cliff split, zero in shadow) is exempt. Shape = the per-mission baked horizon AO (macro-gradient texture, .b);
        // material = the cooked source AO where the layer carries it (grass turf, normal-texel B), else a cavity proxy from the detail-normal tilt (the stock sets have no AO map).
        if (TS_aoShapeOn || TS_aoMatOn) {
            float aoShape = mv_macroGradientB;
            float aoMat = 1.0 - 0.45 * clamp(length(mv_cavityNormal.xy * uT.detailStrength) * 1.2, 0.0, 1.0);
            aoMat = lerp(aoMat, lerp(aoMat, mv_srcAoSum / max(mv_srcAoW, 1e-4), clamp(mv_srcAoW, 0.0, 1.0)), uT.groundAoSource);
            // The turf's AO lattice (a hex-untiled texture stretched over ~100 m) is only resolved near: as it is minified
            // it relaxes to the texture's mean (same average darkness) instead of drawing a polka lattice of dark dots.
            float aoFade = 1.0 - smoothstep(0.0, 2.0, log2(max(mv_detailTexelGM * MATV_TILING.y, 1e-6)));
            if (cached) aoMat = cacheAo;   // baked unfaded: the same distance relaxation applies here
            if (aoFade < 1.0) {
                float srcShare = clamp(cached ? cacheSrcAoW : mv_srcAoW, 0.0, 1.0);
                // TERRAIN-TAP-CULL: the texture mean is read only when its lerp weight is nonzero (grass source AO).
                float srcMean = kTerrainTapCull == 0 || srcShare * uT.groundAoSource > 0.0 ? u_matNormalArray.SampleLevel(float3(0.5, 0.5, float(MAT_LAYER_GRASS)), 12.0).b : 0.0;
                aoMat = lerp(lerp(0.9, srcMean, srcShare * uT.groundAoSource), aoMat, aoFade);
            }
            float aoAll = clamp(lerp(1.0, aoShape, uT.groundAoShape), 0.0, 1.0) * clamp(lerp(1.0, aoMat, uT.groundAoMaterial * (1.0 - ffWeight)), 0.0, 1.0);
            g_groundAoMul = lerp(1.0, aoAll, 1.0 - cliffSun * shadow);
        }
        if (kCsmDebugMode == 14) { fragColor = float4(float3(g_groundAoMul), 1.0); GBuffer1 = float4(0.5,0.5,1.0,1.0); return; }   // ground AO multiplier
        baseColor *= 1.0 + mv_sandGrain * SAND_GRAIN * mv_sandW;   // SHORELINE-SAND-1: the sand layer's own grain
        SurfGround surfG; surfG.wet = 0.0; surfG.gloss = 0.0; surfG.film = 0.0; surfG.pale = 0.0;
        float surfFoam = 0.0;
        if (surfGround && TS_shorelineOn > 1 && kPlanarReflection == 0 && !baking && v_worldPos.z < uT.shorelineWaterElev + 17.0 && v_worldPos.z > uT.shorelineWaterElev - 40.0) {
            float2 down = baseNormal.xy / max(length(baseNormal.xy), 1e-4);
            const float openSea = ssOpenSea(v_worldPos.xy, uT.mapSide, uT.halfMap);   // 1091: still water has no surf
            surfG = ssGround(v_worldPos.xy, v_worldPos.z - uT.shorelineWaterElev, down, max(length(mv_coarseGradient), 0.03), gmFootprint, uT.shorelineTime, openSea);
            surfFoam = ssGroundFoam(v_worldPos.xy, v_worldPos.z - uT.shorelineWaterElev, down, max(length(mv_coarseGradient), 0.03), gmFootprint, surfDx, surfDy, uT.shorelineTime, openSea);
            float bare = cementHit ? 0.0 : (1.0 - F3pc) * (1.0 - materialSnow);
            surfG.wet *= bare; surfG.gloss *= bare; surfG.film *= bare; surfFoam *= bare; surfG.pale *= bare;
            // Wet sand is darker and a little warmer, never blue: water between the grains sends less light back out.
            baseColor *= lerp(float3(1.0), float3(0.56, 0.53, 0.49), surfG.wet);
            baseColor = lerp(baseColor, baseColor * float3(1.30, 1.24, 1.12) + float3(0.060, 0.052, 0.038), 0.75 * surfG.pale);   // rock the sea keeps washing
            // The bed seen through moving water is soft: its fine relief goes with the first metre. A film of water smooths the sand too.
            float under = bare * smoothstep(0.0, 5.0, uT.shorelineWaterElev - v_worldPos.z) * (1.0 - smoothstep(25.0, 40.0, uT.shorelineWaterElev - v_worldPos.z));
            N = normalize(lerp(N, macroN, max(0.88 * under, 0.6 * surfG.film)));
            normalLight = lerp(normalLight, 1.0, max(0.85 * under, 0.55 * surfG.film));   // the relief light was taken from N above
            g_groundAoMul = lerp(g_groundAoMul, 1.0, 0.85 * under);
        }
        if (SD_A) {
            float shade = max(max(1.0 - smoothstep(normalLightFloor, normalLightFloor + 0.4, dot(macroN, lightDir)), 1.0 - shadow),
                              cliffShare);
            // A slope that looks straight into the sun shows no relief either (small tilts hardly change N.L): draw it there too.
            if (SD_E) shade = 1.0;
            normalLight *= lerp(1.0, sdFill, shade * sdBand(baseNormal.z) * sdSoil(materialW.y) * (1.0 - pureConcrete) *
                                             (mv_snowOn() ? 1.0 - materialSnow : 1.0) * (1.0 - ffWeight));   // snow brings its own relief light
        }
        if (srOn() && ffWeight > 0.0) normalLight = lerp(normalLight, srInShade(normalLight, N, macroN, shadow), ffWeight * (1.0 - cliffShare));
        if (bgShare > 0.0) normalLight = lerp(normalLight, bgInShade(normalLight, N, macroN, shadow), bgShare * (1.0 - cliffShare));
        lit = shadeGround(baseColor, N, normalLight, shadow, pureConcrete, v_worldPos, macroN, resolveLampNormal, lampLod);
        if (mv_snowOn()) {   // shade on snow takes its light from the sky: bluish, not grey
            const float snowDay = saturate((uEnv.sceneLight.x - 0.55) / 0.45);
            lit *= lerp(float3(1.0), float3(0.88, 1.00, 1.24), materialSnow * max(saturate(1.0 - shadow), saturate((1.0 - snowLight) * 1.8)) * snowDay);
            // In a cast shadow only the sky lights the snow: a little bluer, and its forms stay readable.
            const float cast = materialSnow * saturate(1.0 - shadow) * snowDay;
            lit *= lerp(float3(1.0), float3(0.93, 1.0, 1.09) * (1.0 + 1.2 * (mv_snowNearTint.g - 1.0)), cast);
            // The brightest snow stays about 9 % under white on every mission's sun, so it keeps its drawing.
            const float3 over = max(lit - 0.78, float3(0.0));
            lit = lerp(lit, min(lit, float3(0.78)) + 0.13 * (1.0 - exp(-over / 0.13)), materialSnow);
        }
        if (surfG.gloss + surfG.film + surfFoam > 0.002) {
            float light = clamp(dot(lit, float3(0.299, 0.587, 0.114)) / max(dot(baseColor, float3(0.299, 0.587, 0.114)), 0.04), 0.0, 2.5);
            float foamNight = clamp(uEnv.nightState.z, 0.0, 1.0);   // the foam's light and night are the sea's (water_geom.frag), so no line parts them
            float3 eyeW = normalize(mc2ToRender(uT.cameraPosMC2.xyz) - v_worldPos), sunW = normalize(uEnv.sunDirLive.xyz);
            float3 wetN = normalize(lerp(N, macroN, 0.45));
            float fr = min(0.05 + 1.1 * pow(1.0 - saturate(dot(eyeW, wetN)), 4.0), 0.30);   // more made a far, flat sheet a pale slab beside the sea
            float spec = pow(saturate(dot(wetN, normalize(eyeW + sunW))), 220.0) * shadow;
            lit = lerp(lit, float3(0.60, 0.64, 0.66) * light, fr * surfG.gloss);   // the sky in the wet film
            lit += float3(0.17, 0.16, 0.14) * (spec * surfG.gloss * light);
            lit = lerp(lit, lit * float3(0.72, 0.84, 0.84) + float3(0.006, 0.018, 0.020) * light, surfG.film);
            lit = lerp(lit, lerp(float3(0.82, 0.88, 0.83), float3(0.62, 0.66, 0.70), foamNight) * min(light, 1.0), surfFoam * (1.0 - 0.65 * foamNight));
        }
        lit = max(lit + cdSpec * shadow, float3(0.0));

        // Map-edge and range fog belong to the opaque fog pass.


        // TERRAIN-SHORELINE-V3/V4 (terrain_lod_chunk.frag, after the edge feather): wet and foam bands measured as the
        // HORIZONTAL run from the waterline through the macro slope, with static fbm jitter on the run, a fade-in over the
        // first 1.5 wu above the water, the optional mask modulator, a 12-20 deg slope guard and a beach affinity term.
        if (TS_shorelineOn != 0 && !(kPlanarReflection != 0 && kReflectNoShore != 0)) {
            float aboveWater = v_worldPos.z - uT.shorelineWaterElev;
            float3  macroN     = baseNormal;
            float nzc        = clamp(abs(macroN.z), 0.0, 0.9995);
            float sinSlope   = max(sqrt(max(1.0 - nzc * nzc, 1e-6)), 0.03);
            float horizDist  = max(aboveWater, 0.0) * (nzc / sinSlope);
            if (TS_visualMode != 0 && aboveWater > 0.0 && aboveWater < (TS_shorelineOn == 1 ? 0.4 * 120.0 : 1.0))
                horizDist = mv_waterRun(v_worldPos.xy, uT.shorelineWaterElev, macroN.xy);
            if (sandWet > 0.01) {   // wet sand is a little glossier: a grazing sheen in the sand's own colour, never blue
                float3 eyeW = normalize(mc2ToRender(uT.cameraPosMC2.xyz) - v_worldPos);
                float sheenW = pow(1.0 - clamp(dot(eyeW, N), 0.0, 1.0), 4.0);
                lit += baseColor * sandWet * sheenW * 0.35 * shadow;
            }
            // SHORELINE-SAND-1: the beach itself is ground material, composed before lighting (sandW above); only the swash froth remains.
            if (TS_shorelineOn == 2 && horizDist < 60.0 && aboveWater > 0.0 && aboveWater < 1.0) {
                float lumR = clamp(dot(lit, float3(0.299, 0.587, 0.114)) / max(dot(baseColor, float3(0.299, 0.587, 0.114)), 0.04), 0.0, 2.5);
                float beachNight = clamp((1.0 - uEnv.sceneLight.x) * 2.5, 0.0, 1.0);
                float mask = (1.0 - smoothstep(0.23, 0.42, length(mv_coarseGradient))) * (cementHit ? 0.0 : 1.0) * (1.0 - F3pc) * (1.0 - materialSnow)
                           * (1.0 - beachNight);
                float above = smoothstep(0.0, 0.3, aboveWater) * mask;
                // Stranded froth on the draining film: glsl-studies liquids/lib/08 `residual` (MIT-adapted), the water
                // shader's swash front re-derived on the sand side so both agree on phase.
                if (uT.shorelineFoamStrength > 0.0) {
                    const float S = 100.0;
                    float2  p = v_worldPos.xy / S, down = normalize(macroN.xy + float2(1e-4)), tang = float2(-down.y, down.x);
                    float along = dot(p, tang), across = dot(p, down), tS = uT.shorelineTime + 4.25;
                    float phase = 0.84 * tS + 0.13 * sin(2.6 * along);
                    float exc = -0.34 * cos(phase) - 0.085 * cos(2.0 * phase + 0.35);
                    float d = -horizDist / S - (0.30 * exc + 0.13) + 0.058 * (gs_terrain(float2(11.0 * along, 4.0 * across)) - 0.5);
                    float2  flow = float2(along, d) + 0.076 * float2(gs_terrain(12.0 * p + 0.27 * tS), gs_terrain(8.0 * p - 0.22 * tS));
                    float cluster = gs_terrain(float2(7.0, 19.0) * flow + float2(0.07 * tS, 0.0));
                    float retreat = smoothstep(-0.13, 0.36, sin(phase));
                    float residual = exp(-abs(d + 0.050) / 0.064) * retreat * smoothstep(0.52, 0.70, cluster);
                    if (residual > 0.01) {
                        float cells = gs_bubbleWalls(flow * float2(20.0, 31.0) + 1.8 * gs_terrain(18.0 * flow));
                        residual *= 1.0 - smoothstep(0.045, 0.16, cells);
                        lit = lerp(lit, float3(0.82, 0.84, 0.74) * lumR, clamp(uT.shorelineFoamStrength * 0.55 * residual * above, 0.0, 1.0));
                    }
                }
            }
            // Both bands are zero outside (0, reach): aboveFade is 0 at the waterline and the smoothsteps are 0 past the runs, and
            // |fbm(.., 2)| <= 0.75, so the jittered run cannot re-enter. Skipping there is exact and saves the noise on most pixels.
            float shoreReach = max(uT.shorelineWetRun, uT.shorelineFoamRun) + abs(uT.shorelineEdgeJitter);
            // horizDist projects the height through the MACRO slope, so a steep macro normal over a gentle detail normal puts
            // hillsides far above the river inside the run. A pixel within the run of a <=20 deg shore (the slope guard below) is
            // at most tan(20 deg) * run above the water; anything higher is not at the water's edge.
            if (TS_shorelineOn == 1 && horizDist > 0.0 && horizDist < shoreReach && aboveWater < 0.4 * shoreReach) {
                float horizDistJ = max(horizDist + fbm(v_worldPos.xy * 0.055, 2) * uT.shorelineEdgeJitter, 0.0);
                float slWet  = 1.0 - smoothstep(0.0, max(uT.shorelineWetRun, 1e-4), horizDistJ);
                float slFoam = 1.0 - smoothstep(0.0, max(uT.shorelineFoamRun, 1e-4), horizDistJ);
                float aboveFade = smoothstep(0.0, 1.5, horizDist);
                slWet  *= aboveFade;
                slFoam *= aboveFade;
                if (TS_shorelineHasMask != 0) {
                    float2 slUV = float2((v_worldPos.x - uT.shorelineBoundsX) / max(uT.shorelineBoundsW, 1e-5),
                                     (uT.shorelineBoundsY - v_worldPos.y) / max(uT.shorelineBoundsH, 1e-5));
                    if (slUV.x >= 0.0 && slUV.x <= 1.0 && slUV.y >= 0.0 && slUV.y <= 1.0) {
                        float4 sl = u_shorelineMask.Sample(slUV);
                        slWet  *= lerp(1.0, clamp(sl.g, 0.0, 1.0), sl.a);
                        slFoam *= lerp(1.0, clamp(sl.b, 0.0, 1.0), sl.a);
                    }
                }
                float slopeAtten = clamp((N.z - 0.940) / (0.978 - 0.940), 0.0, 1.0);   // full at 12 deg, zero at 20 deg
                float4 slW = materialW; float slSnow = materialSnow;
                slW = lerp(slW, float4(0.0, 0.0, 0.0, 1.0), F3pc);
                slSnow *= (1.0 - F3pc);
                float litLuma       = dot(lit, float3(0.299, 0.587, 0.114));
                float shoreAffinity = smoothstep(0.08, 0.26, litLuma) * clamp(1.0 - slW.x - slSnow, 0.0, 1.0);
                if (slWet > 0.001 && !cementHit && slopeAtten > 0.0 && shoreAffinity > 0.001) {
                    float wetAmt = clamp(slWet, 0.0, 1.0) * (1.0 - F3pc) * slopeAtten * shoreAffinity * uT.shorelineStrength;
                    float3 wetSand = float3(1.16, 1.06, 0.78) * (litLuma * 0.90);
                    lit = lerp(lit, wetSand, clamp(wetAmt, 0.0, 1.0) * 0.85);
                }
                if (slFoam > 0.001 && slopeAtten > 0.0 && shoreAffinity > 0.001) {
                    float foamScroll = fbm(v_worldPos.xy * 0.09 + uT.shorelineTime * 0.15, 3) * 0.5 + 0.5;
                    float foamPulse  = fbm(v_worldPos.xy * 0.20 - uT.shorelineTime * 0.22 + 19.0, 2) * 0.5 + 0.5;
                    float foamNoise  = clamp(lerp(foamScroll, foamPulse, 0.5), 0.0, 1.0);
                    float slF        = clamp(slFoam, 0.0, 1.0);
                    float coverage   = smoothstep(1.0 - slF * 0.85, 1.0, foamNoise + (1.0 - slF) * 0.15);
                    float foamAmt    = coverage * slopeAtten * uT.shorelineFoamStrength * shoreAffinity;
                    float3 foamLight = uEnv.sceneLight.x < 1.0 ? float3(uT.missionFlatR, uT.missionFlatG, uT.missionFlatB) : float3(1.0);
                    lit = lerp(lit, float3(0.92) * foamLight, clamp(foamAmt, 0.0, 1.0) * (1.0 - F3pc));
                }
            }
        }
    }

    // Coastal look (FoamFirst): reef tint. Water absorption
    // lives in water_geom.frag so it also covers submerged objects.
    if (uT.shorelineOn == 2 && kPlanarReflection == 0 && v_worldPos.z < uT.shorelineWaterElev) {
        float wd = uT.shorelineWaterElev - v_worldPos.z;
        float reef = smoothstep(0.1, 0.4, fbm(v_worldPos.xy / 380.0 + 7.3, 3)) * smoothstep(3.0, 9.0, wd) * (1.0 - smoothstep(45.0, 90.0, wd));
        // Night: little light reaches the seabed and back, leaving a dim, mostly desaturated cool teal-green.
        float seaNight = clamp((1.0 - uEnv.sceneLight.x) * 2.5, 0.0, 1.0);
        lit *= lerp(float3(1.0), float3(0.42, 0.52, 0.46), reef * 0.75);   // darker reef/weed patches inside the shallows (owner refs)
        lit = lerp(lit, dot(lit, float3(0.299, 0.587, 0.114)) * float3(0.80, 0.98, 1.0) * 0.6, 0.75 * seaNight);
    }

    if (cached && kTerrainCache == 3) lit *= tc.weight.x * float3(0.6, 1.0, 0.6) + tc.weight.y * float3(1.0, 1.0, 0.5) + tc.weight.z * float3(1.0, 0.6, 0.6);
    float3 dvRgb;
    if (dvUnlit(dvSrcAlbedo, gbufN, dvRgb)) lit = dvRgb;
    if (dvMode() == 7) lit = hfBandsColor(hardGround(v_worldPos.xy));
    if (dvMode() == 8) lit = hfMismatchColor(hardGround(v_worldPos.xy), lit, dvSlabCover, dvRoadCover, !cached);
    if (LM(64))   // class picture: magenta = everything off, yellow = shore kept
        lit = lit * 0.35 + 0.65 * ((kSp_lean & 16) != 0 ? float3(1.0, 0.0, 1.0) : float3(1.0, 1.0, 0.0));
    fragColor = float4(lit, 1.0);   // opaque in-place (a=1, NOT premult)

    // ★TERRAIN GBuffer1: the real shading normal in rgb (guide buffer for temporal/denoise consumers) and
    // a=1.0 (handles own shadow, the class every consumer keys on; screen_shadow skips a>0.5 before reading rgb).
    GBuffer1 = float4(gbufN * 0.5 + 0.5, (248.0 + 7.0 * gbufShadow) / 255.0);   // 248..255 of 255 (terrain class, shadow term in the low levels): above trees 247, water 0.875 and the 0.75 / 0.5 thresholds; an 8-bit target keeps it apart from trees
}
#endif

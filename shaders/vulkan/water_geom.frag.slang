#include "include/retain_bindings.slang"
#define PREC
#define const static const
#include "../include/water_planar.hglsl"
#undef const

// 1083: the live mirror is drawn with a rim as wide as the lookup reach. Screen UV stays the unit of the wave offsets; only the final lookup
// maps into the enlarged image. The rim comes from the image itself (live size = screen rounded to the divisor + 2 rims), and the shift is
// clamped to the reach the scissor, the cull and the wet mask promise, so no tap can read past what was drawn.
float2 planarLookupUV(float2 screenUV, float2 shift, float2 screenSize, float2 imageSize) {
    float2 reach = float2(WP_REACH_X, WP_REACH_Y);
    float2 rim = 0.5 * (imageSize * float(WP_LIVE_DIVISOR) - ceil(screenSize / float(WP_LIVE_DIVISOR)) * float(WP_LIVE_DIVISOR));
    float2 uv = ((screenUV + clamp(shift, -reach, reach)) * screenSize + rim) / (imageSize * float(WP_LIVE_DIVISOR));
    float2 halfTexel = 0.5 / imageSize;
    return clamp(uv, halfTexel, 1.0 - halfTexel);
}
// VK-P9a WATER-INTEROP -- Vulkan port of the MC2 armed water FS
// (shaders/gos_terrain_water_mdi.frag), BASE-LAYER (o_isWater==1) subset with
// Writes MRT: FragColor(0) + GBuffer1(1); spatial water reflection over HDRI/SH sky.
//
// PARITY CONTRACT: reproduces the o_isWater==1 base-water branch VERBATIM with
// reflection disabled by the Off quality setting. Sky only uses HDRI/SH; Half-res
// adds current-frame reflected terrain/props with sky fallback for missing hits.
// Material params (DEEP/SHALLOW/ABSORPTION/etc.) are the exact former-const
// defaults seeded by the C++ upload (WATER-TUNING-UI-1). fog_color is uploaded as
// the current render state (CINEMATIC-WATER-WHITE-1 gives vec4(0) by water time).
//
// GBuffer1 = rc_gbuffer1_screenShadowEligible(float3(0,0,1)) = vec4(0.5,0.5,1.0,0.0)
// -- value inlined (render_contract.hglsl) so the VK shader needs no GL include.
[[vk::constant_id(11)]] const int kReflectionCoverage = 0;
[[vk::constant_id(13)]] const int kWaterDbgPass = 0;
[[vk::constant_id(14)]] const int kWaterAbsorption = 0;
// Low compiles out shoreline detail; reflection quality remains the player's choice.
[[vk::constant_id(15)]] const int kLowWater = 0;
[[vk::constant_id(16)]] const int kSwellFade = 0;   // Metal only: fade each swell train by pixel footprint and cap the central-difference step (grazing aliasing is far stronger on KosmicKrisp)
// MC2_WATER_SEA_CONST: 1 compiles the atoll sea in (variety 5, shoreline look 1) instead of reading it per pixel.
[[vk::constant_id(18)]] const int kWaterSea = 0;
// White shore foam (waterline, swash, breakers, wash) is off (owner 11-28: shoreFoamStrength 0); twin of kShoreFoam in
// gos_postprocess.h. Tune mode can raise the strength. Open-water whitecaps and actor wakes are not shore foam and stay.
#define kShoreFoam (F.foam.x > 0.0)
#define TERRAIN_COMPATIBILITY 1
#define TERRAIN_RESOURCE_SET 1
#define TERRAIN_OBJECT_RECEIVER 1
#include "include/terrain_frame_vk_set1.slang"
#include "terrain/debug_view.slang"
#ifdef MC2_RT_SUN_SHADOWS
#include "include/receiver_sun_shadow.slang"
// PERF-55 S1: false only where no sun-cone ray from p can reach a static caster's box, so the prop rays could only answer "lit".
bool waterSunPropMayHit(float3 p) {
    // Runtime SSBO length, identical to GLSL sunWaterOcc.length(); member 12 starts at byte 60 + 8192 (the 15 header words, the mover mask).
    uint occupancyWords = spirv_asm { result : $$uint = OpArrayLength $sunParams 12 };
    if (occupancyWords < 10) return true;
    if (any(asuint(moverFrame.sun) != uint4(sunParams.sunWaterOcc[0], sunParams.sunWaterOcc[1], sunParams.sunWaterOcc[2], sunParams.sunWaterOcc[3]))) return true;
    if (p.z < asfloat(sunParams.sunWaterOcc[9])) return true;
    float2 c = (p.xy - float2(asfloat(sunParams.sunWaterOcc[4]), asfloat(sunParams.sunWaterOcc[5]))) * asfloat(sunParams.sunWaterOcc[6]);
    uint2 n = uint2(sunParams.sunWaterOcc[7], sunParams.sunWaterOcc[8]);
    if (any(c < float2(0.0)) || any(c >= float2(n))) return false;
    uint bit = uint(c.x) + uint(c.y) * n.x;
    return (sunParams.sunWaterOcc[10u + (bit >> 5)] & (1u << (bit & 31u))) != 0u;
}
// rtMoverSunVisibility with the static-prop rays (mask 0x04) left out where they cannot hit; the mover ray is unchanged.
float waterRtSunVisibility(float3 p) {
    if (waterSunPropMayHit(p)) return rtMoverSunVisibility(p, float3(0.0, 0.0, 1.0), moverFrame.sun.xyz);
    return moverShadowFloor(0.4) >= 0.999 ? 1.0 : rtSunVisibilityMasked(p, float3(0.0, 0.0, 1.0), moverFrame.sun.xyz, 0x02u, false);
}
#endif
#include "include/water_haze.slang"   // LOOK-FOG-REFL-1: shared haze helpers (mc2ReflectionLegHaze)
[[vk::binding(1, 1)]] StructuredBuffer<float> uH_heights;
[[vk::binding(10, 1)]] StructuredBuffer<float> heightsFine;
float sampleH(int x, int y) {
    return uH_heights[clamp(x, 0, uT.mapSide - 1) + clamp(y, 0, uT.mapSide - 1) * uT.mapSide];
}
#include "terrain/terrain_cliff_surface.slang"
#ifdef MC2_CLIFF_LIST
#include "terrain/cliff_assets.slang"
#endif
float hiresBlendW() { return clamp(uT.visualDisplaceFar, 0.0, 1.0); }
float hiresEdgeW(int fx, int fy) {
    int maxF = (uT.mapSide - 1) * 4;
    int d = min(min(fx, fy), min(maxF - fx, maxF - fy));
    return clamp(float(d) * 0.125, 0.0, 1.0);
}
[[vk::binding(14, 0)]] StructuredBuffer<float> shoreSurface;
float waterBakedHeight(int2 p) {
    p = clamp(p, int2(0), int2(uT.visualSide - 1));
    return shoreSurface[p.x + p.y * uT.visualSide];
}
float waterSurfaceHeight(int fx, int fy) {
    float fine = waterBakedHeight(int2(fx, fy));
    if (hiresBlendW() == 1.0 && hiresEdgeW(fx, fy) == 1.0) return fine;
    int cx = min(fx / 4, uT.mapSide - 2), cy = min(fy / 4, uT.mapSide - 2);
    float u = float(fx - cx * 4) * 0.25, v = float(fy - cy * 4) * 0.25;
    float h00 = sampleH(cx, cy), h10 = sampleH(cx + 1, cy);
    float h01 = sampleH(cx, cy + 1), h11 = sampleH(cx + 1, cy + 1);
    float hc = (v >= u) ? h00 + (h11 - h01) * u + (h01 - h00) * v
                        : h00 + (h10 - h00) * u + (h11 - h10) * v;
    return lerp(hc, fine, hiresBlendW() * hiresEdgeW(fx, fy));
}
float4 waterSurfaceRow(int2 p) {
    float4 result = float4(waterBakedHeight(p), waterBakedHeight(p + int2(1, 0)),
                       waterBakedHeight(p + int2(2, 0)), waterBakedHeight(p + int2(3, 0)));
    // At full displacement, interior vertices have no coarse-surface contribution.
    if (hiresBlendW() == 1.0 && hiresEdgeW(p.x, p.y) == 1.0 && hiresEdgeW(p.x + 3, p.y) == 1.0)
        return result;
    // Four consecutive fine vertices span at most two coarse cells. Share
    // their common column and fetch the third only when the row crosses a cell.
    int first = min(p.x / 4, uT.mapSide - 2);
    int last = min((p.x + 3) / 4, uT.mapSide - 2);
    int cy = min(p.y / 4, uT.mapSide - 2);
    float2 left = float2(sampleH(first, cy), sampleH(first, cy + 1));
    float2 middle = float2(sampleH(first + 1, cy), sampleH(first + 1, cy + 1));
    float2 right = middle;
    if (last != first)
        right = float2(sampleH(last + 1, cy), sampleH(last + 1, cy + 1));
    [unroll] for (int x = 0; x < 4; ++x) {
        int fx = p.x + x, fy = p.y;
        int cx = min(fx / 4, uT.mapSide - 2);
        float u = float(fx - cx * 4) * 0.25, v = float(fy - cy * 4) * 0.25;
        float2 a = cx == first ? left : middle;
        float2 b = cx == first ? middle : right;
        float h00 = a.x, h10 = b.x;
        float h01 = a.y, h11 = b.y;
        float hc = (v >= u) ? h00 + (h11 - h01) * u + (h01 - h00) * v
                            : h00 + (h10 - h00) * u + (h11 - h10) * v;
        result[x] = lerp(hc, result[x], hiresBlendW() * hiresEdgeW(fx, fy));
    }
    return result;
}
void waterSurfaceCache(int2 p, out float4x4 raw, out float4x4 surface) {
    [unroll] for (int y = 0; y < 4; ++y) {
        int2 q = p + int2(0, y);
        raw[y] = float4(cliffRawHeight(q), cliffRawHeight(q + int2(1, 0)),
                      cliffRawHeight(q + int2(2, 0)), cliffRawHeight(q + int2(3, 0)));
        surface[y] = waterSurfaceRow(q);
    }
}
float4 waterCell(float4x4 rows, int2 k) {
    // Constant component accesses avoid dynamically indexing a per-fragment array.
    float4 top = k.y == 0 ? rows[0] : (k.y == 1 ? rows[1] : (k.y == 3 ? rows[3] : rows[2]));
    float4 bottom = k.y == 0 ? rows[1] : (k.y == 1 ? rows[2] : rows[3]);
    if (k.x == 3) return float4(top.ww, bottom.ww);
    return k.x == 0 ? float4(top.xy, bottom.xy)
                   : (k.x == 1 ? float4(top.yz, bottom.yz) : float4(top.zw, bottom.zw));
}
float waterHeightCell(float4 r, float4 h, float2 t) {
    float rawTL = r.x, rawTR = r.y, rawBL = r.z, rawBR = r.w;
    if (abs(rawTR - rawBL) < abs(rawTL - rawBR)) {
        float tr = h.y, bl = h.z;
        if (t.x + t.y <= 1.0) {
            float tl = h.x;
            return tl + (tr - tl) * t.x + (bl - tl) * t.y;
        }
        float br = h.w;
        return br + (bl - br) * (1.0 - t.x) + (tr - br) * (1.0 - t.y);
    }
    float a = h.x, d = h.w;
    float b = t.y >= t.x ? h.z : h.y;
    return t.y >= t.x ? a + (d - b) * t.x + (b - a) * t.y
                      : a + (b - a) * t.x + (d - b) * t.y;
}
float waterFineHeight(float2 worldXY);
float waterCachedHeight(float2 worldXY, int2 origin, float4x4 raw, float4x4 surface) {
    // Keep each tap's coordinate arithmetic and triangle interpolation identical.
    float2 grid = clamp(float2(worldXY.x + uT.halfMap, uT.halfMap - worldXY.y) / 32.0,
                      float2(0.0), float2(uT.visualSide - 1));
    int2 p = min(int2(floor(grid)), int2(uT.visualSide - 2));
    float2 t = grid - float2(p);
    int2 k = p - origin;
    if (any(k < int2(0)) || any(k > int2(3))
        || (k.x == 3 && t.x != 0.0) || (k.y == 3 && t.y != 0.0))
        return waterFineHeight(worldXY);
    return waterHeightCell(waterCell(raw, k), waterCell(surface, k), t);
}
float4x4 waterRawCache(int2 p) {
    float4x4 rows;
    [unroll] for (int y = 0; y < 4; ++y)
        rows[y] = float4(cliffRawHeight(p + int2(0, y)), cliffRawHeight(p + int2(1, y)),
                       cliffRawHeight(p + int2(2, y)), cliffRawHeight(p + int2(3, y)));
    return rows;
}
float waterRawCenter(float2 worldXY) {
    float2 grid = clamp(float2(worldXY.x + uT.halfMap, uT.halfMap - worldXY.y) / 32.0,
                      float2(0.0), float2(uT.visualSide - 1));
    int2 p = min(int2(floor(grid)), int2(uT.visualSide - 2));
    float4 r = float4(cliffRawHeight(p), cliffRawHeight(p + int2(1, 0)),
                  cliffRawHeight(p + int2(0, 1)), cliffRawHeight(p + int2(1, 1)));
    return waterHeightCell(r, r, grid - float2(p));
}
float waterFineHeight(float2 worldXY) {
    float2 grid = clamp(float2(worldXY.x + uT.halfMap, uT.halfMap - worldXY.y) / 32.0,
                      float2(0.0), float2(uT.visualSide - 1));
    int2 p = min(int2(floor(grid)), int2(uT.visualSide - 2));
    float2 t = grid - float2(p);
    // Patch indices choose the flatter diagonal from RAW bake heights.
    float rawTL = cliffRawHeight(p), rawTR = cliffRawHeight(p + int2(1, 0));
    float rawBL = cliffRawHeight(p + int2(0, 1)), rawBR = cliffRawHeight(p + int2(1, 1));
    if (abs(rawTR - rawBL) < abs(rawTL - rawBR)) {
        float tr = waterSurfaceHeight(p.x + 1, p.y), bl = waterSurfaceHeight(p.x, p.y + 1);
        if (t.x + t.y <= 1.0) {
            float tl = waterSurfaceHeight(p.x, p.y);
            return tl + (tr - tl) * t.x + (bl - tl) * t.y;
        }
        float br = waterSurfaceHeight(p.x + 1, p.y + 1);
        return br + (bl - br) * (1.0 - t.x) + (tr - br) * (1.0 - t.y);
    }
    float a = waterSurfaceHeight(p.x, p.y), d = waterSurfaceHeight(p.x + 1, p.y + 1);
    float b = t.y >= t.x ? waterSurfaceHeight(p.x, p.y + 1) : waterSurfaceHeight(p.x + 1, p.y);
    return t.y >= t.x ? a + (d - b) * t.x + (b - a) * t.y
                      : a + (b - a) * t.x + (d - b) * t.y;
}

// Uniforms (base branch + rung-6.5 reflection). One std140 UBO.
struct WaterFsParams {
    float4 fog_color;       // xyz 0 (fog off by water time), w = WaveTiles (water_atoll_bake.h): 0 no wave tiles, 1 every map, 2 atoll sea
    float4 f0;             // (time, cameraPosX, cameraPosY, cameraPosZ)
    float4 f1;              // (alphaDepth, ABSORPTION_DENSITY, WATER_MAX_ALPHA, RIPPLE_GAIN)
    float4 f2;              // (GLINT_GAIN, u_waterReflStrength, u_skyYaw, u_waterHdriLod)
    float4 f3;              // (screenW, screenH, nightDim, animatedShore)
    float4 DEEP_COLOR;      // .xyz color, .w Half-res reflection enabled
    float4 SHALLOW_COLOR;   // .xyz color, .w baked reflection weather scale B
    // VK-PARITY-WATER-SHORE-1 (WATER-SHORE-EDGE-1): shore-feather inputs.
    float4 f4;              // (u_shoreMode, u_hasShoreHeight, u_hasShoreMask, u_shoreFeatherWu)
    float4 f5;              // u_shoreHeightBounds (topLeftX, topLeftY, spanX, spanY)
    float4 f6;              // u_shoreMaskBounds   (topLeftX, topLeftY, sizeX, sizeY)
    float4 f7;              // (waterElevation, mask span (wu), mask bound (0/1), terrain grid halfMap)
    // VK-PARITY-F3 (water brightness): GL-default features missing in VK.
    float4 f8;              // (u_waterEdgeFeather, u_waterEdgeFeatherStrength, u_halfMap, u_waterSkyTintStrength)
    float4 f9;              // (u_waterSkyTintColor.xyz, waterWaveBreakup: the island run overwrites projAspect, unread by this shader)
    float4 bake;            // world span, halfMap, baked reflection weather scale RG
    float4 debug;           // x attribution (z = baked-reflection march steps, 0 = 8, from Reflection quality); x: 0 normal; 1 march; 2 HDRI; 3 waves; 4 movers; 5 shore; 6 post-discard
    float4 swash;           // tune-mode shoreline: (phase speed, front base (wu), front amplitude (wu), pulse width (wu))
    float4 foam;            // tune-mode shore foam: (strength, 0 = off (owner 11-28), waterline gain, wash gain, unused)
    // LOOK-FOG-REFL-1: the post pass's haze inputs (fillWorldFogParams), so the reflected leg hazes by the same curve/colour.
    float4 hazeColor;       // fog colour rgb, fogMax
    float4 hazeRange;       // hazeStart, hazeFull (source wu), fog profile (4 = Off), horizon clamp on
    float4 hazeHorizon;     // horizonFadeStartSin, horizonFadeEndSin, reflection haze on (0/1), atoll sea (0 = off, else the swell strength)
    float4 hazeAtmoParams;  // u_atmoParams
    float4 hazeAtmoSun;     // u_atmoSun
    float4 hazeAtmoColor;   // u_atmoColor
};
[[vk::binding(1, 0)]] ConstantBuffer<WaterFsParams> F;

// RUNG-6.5 WATER-REFLECTION PORT: HDRI equirect (copy-once import of GL's
// gos_hdri texture — BC6H mip0 sidecar in the field config, RGBA16F+mips
// fallback). Sampled only when u_waterHdriLod >= 0 (island patches it to -1
// when the import is unavailable -> SH-L2 fallback, matching GL semantics).
[[vk::binding(2, 0)]] Sampler2D<float4> u_hdri;

// VK-PARITY-WATER-SHORE-1: copy-once imports of the GL shore textures (same CPU
// data the GL water FS samples): R32F hi-res visual height, RGBA8 shoreline mask.
[[vk::binding(3, 0)]] Sampler2D<float4> u_shoreHeightTex;
[[vk::binding(4, 0)]] Sampler2D<float4> u_shoreMask;
// The static shadow bake's mask (R8 + mips over the terrain grid, row 0 north, evaluated at max(terrain, water)): the same texel the ground at
// the shoreline reads, so the shadow runs across the coast without a cut. Read only when F.f7.z says it is bound.
[[vk::binding(7, 0)]] Sampler2D<float4> u_staticMask;
[[vk::binding(8, 0)]] Sampler2D<float4> u_waterReflection;
[[vk::binding(9, 0)]] Sampler2D<float4> u_waterReflectHeight;
[[vk::binding(17, 0)]] Sampler2DArray<float4> u_wavePackets;
[[vk::binding(18, 0)]] Sampler2D<float4> u_shoreFoam;
[[vk::binding(20, 0)]] Sampler2DArray<float4> u_waveField;   // the wind waves of this frame (water_wave_field.comp); F.fog_color.w > 0 when they are there
#include "include/water_wave_tile.slang"
#include "include/water_fft.slang"

float2 bakedReflectionUV(float2 p) {
    return float2(p.x + F.bake.y, F.bake.y - p.y) / F.bake.x;
}

static float gReflHit = 0.0;   // LOOK-FOG-REFL-1: the secant hit distance (wu) of the last bakedReflection, for the reflected-leg haze
// The ray's clearance above the bilinear baked surface; where nothing stands it never counts as a hit.
float bakedReflectionGap(float2 uv, float above) {
    float height = u_waterReflectHeight.SampleLevel(uv, 0).r;
    return height > 0 ? above - height : max(above, 0.001);
}
float4 bakedReflection(float3 origin, float3 ray) {
    if (ray.z <= 0.001) return float4(0);
    // A conservative max over the whole map bounds the finite ray segment.
    uint width, height, levels;
    u_waterReflectHeight.GetDimensions(0, width, height, levels);
    int lastMip = int(levels) - 1;
    float maximum = u_waterReflectHeight.Load(int3(0, 0, lastMip)).r;
    float above = origin.z - F.f7.x;
    if (maximum <= 0 || above >= maximum) return float4(0);
    float reach = (maximum - above) / ray.z;
    // 1230: walk the max mips (water_reflect_bake_mips.comp) instead of 4/6/8 fixed steps, which in a flat view lay up to a quarter
    // of the map apart and skipped narrow woods and banks. A cell of level L is one texel of L shifted by half a texel of level 0 and
    // is bounded by texels k and k+1 of L: at level 0 that is the bilinear quad, above it the footprint of texel k starts less than
    // one texel of L early (odd sizes), so k and k+1 still cover every quad the cell touches.
    float2 uv0 = bakedReflectionUV(origin.xy);
    float2 duv = float2(ray.x, -ray.y) / F.bake.x;
    float half0 = 0.5 / float(width);
    int steps = F.debug.z > 0.5 ? int(F.debug.z) : 8;   // reflection quality: Low 4, Medium 6, High 8
    int level = min(3, lastMip);
    float t = 0, gapT = 0;
    float gap = max(above, 0.001);   // the receiver itself counts as clear
    for (int i = 0; i < steps * 8; ++i) {   // at most 32, 48 or 64 cells of 4 texels each
        if (t >= reach) return float4(0);
        float2 uv = uv0 + duv * t;
        if (any(uv < float2(0)) || any(uv >= float2(1))) return float4(0);
        int size = max(1, int(width) >> level);
        float2 k = floor((uv - half0) * float(size));
        float2 bound = (k + step(0.0, duv)) / float(size) + half0;
        float2 exits = float2(duv.x != 0 ? (bound.x - uv0.x) / duv.x : 1e30, duv.y != 0 ? (bound.y - uv0.y) / duv.y : 1e30);
        float next = max(min(exits.x, exits.y), t) + 0.05;
        int2 a = clamp(int2(k), int2(0), int2(size - 1)), b = clamp(int2(k) + 1, int2(0), int2(size - 1));
        float cellMax = max(max(u_waterReflectHeight.Load(int3(a.x, a.y, level)).r, u_waterReflectHeight.Load(int3(b.x, a.y, level)).r),
                            max(u_waterReflectHeight.Load(int3(a.x, b.y, level)).r, u_waterReflectHeight.Load(int3(b.x, b.y, level)).r));
        if (above + ray.z * t >= cellMax) { t = next; level = min(level + 1, lastMip); continue; }   // clear of the cell: skip it, go coarser
        if (level > 0) { --level; continue; }
        if (gapT != t) { gap = bakedReflectionGap(uv, above + ray.z * t); gapT = t; }
        float hit = t;
        float nextGap = gap <= 0 ? gap : bakedReflectionGap(uv0 + duv * next, above + ray.z * next);
        if (nextGap <= 0) {
            // One secant refinement inside the quad removes the step silhouette.
            if (gap > 0) hit = lerp(t, next, clamp(gap / max(gap - nextGap, 0.001), 0, 1));
            gReflHit = hit;
            return u_waterReflection.SampleLevel(bakedReflectionUV((origin + ray * hit).xy), 0);
        }
        t = next; gap = nextGap; gapT = next; level = min(1, lastMip);
    }
    // Out of reads: no hard edge; fade the colour under the ray towards the sky by how far it got.
    gReflHit = t;
    return u_waterReflection.SampleLevel(bakedReflectionUV((origin + ray * t).xy), 0) * (1.0 - saturate(t / reach));
}
#include "include/water_shore_edge.slang"
#include "terrain/water_reactive.slang"
#define SS_OPEN_SEA_PLANE uH_heights   // 1091: the open-sea field follows the heights
#define SS_FOAM_TEX u_shoreFoam
#define SS_SHORE_PLANE heightsFine   // the baked coast (RenderCore/surf_shore.h) lies behind the fine heights
#define SS_SHORE_SIDE uT.visualSide
#define SS_SHORE_HALF uT.halfMap
#define SS_SHORE_ON (uT.visualMode != 0 && uT.visualSide > 1)
#include "include/shore_surf.slang"   // value 5: the waves the beach shares
#define RF_PLANE uH_heights   // 1093: the river flow follows the open-sea field in the height buffer
#include "include/river_flow.slang"
#include "include/water_shallow.slang"
#include "include/water_calm.slang"
#include "include/water_atoll.slang"    // the atoll sea of a map (value 5 with F.hazeHorizon.w > 0)

// ---- glsl-studies ports (MIT, shaders/PROVENANCE): constants and maths verbatim, lengths rescaled to world units ----
// liquids 12 deep-water swell: one study unit is kSwellScale world units; the study clock runs at kSwellClock.
static const float kSwellScale = 14.0, kSwellClock = 0.4, kSwellGain = 0.30;
// w = per-train weights (main swell, its 2nd harmonic, long cross swell, the two short trains): 1 = resolved, 0 = faded out by the pixel footprint.
float gsElevation(float2 p, float t, float4 w) {
    float a = 0.72 * p.y + 0.28 * p.x - 0.91 * t + 0.32 * sin(0.19 * p.y - 0.23 * p.x);
    float b = 0.46 * p.y - 0.34 * p.x - 0.72 * t;
    float group = 0.84 + 0.17 * cos(0.12 * p.y + 0.11 * p.x - 0.20 * t);
    return group * (0.58 * w.x * sin(a) - 0.091 * w.y * cos(2.0 * a)) + 0.24 * w.z * sin(b)
         + 0.11 * w.w * sin(1.23 * p.y + 0.39 * p.x - 1.16 * t + 1.1 * sin(b)) + 0.047 * w.w * sin(1.67 * p.x - 0.54 * p.y - 1.39 * t);
}
// The main swell's own phase at a pixel (the same warp and clock offset as gsElevation's `a`) and its travel direction (the phase gradient).
float3 gsSwellPhase(float2 wp, float time, float clock) {
    float t = time * clock + 7.38;
    float2 p = wp / kSwellScale;
    float q = 0.19 * p.y - 0.23 * p.x;
    float a = 0.72 * p.y + 0.28 * p.x - 0.91 * t + 0.32 * sin(q);
    float2 dir = normalize(float2(0.28 - 0.0736 * cos(q), 0.72 + 0.0608 * cos(q)));
    return float3(a, dir);
}
float gsSmallWaves(float2 p, float t, float fineKeep) {
    float2 q = p + float2(0.13 * sin(0.91 * p.y + 0.52 * t), 0.11 * sin(1.23 * p.x));
    float primary = gs_terrain(q * float2(3.3, 6.8) - float2(0.4422, 0.66) * t);
    float fine = gs_noise2(q * float2(12.4, 17.2) + float2(0.85 * t, -1.9 * t));
    return 0.045 * primary + 0.009 * fine * fineKeep;
}
// Slope of the swell plus the capillary layer; the central-difference step is the pixel footprint (capped) and the small waves
// are damped with the study's exp(-0.023 dist) (dist in study units) and by the pixel size (no shimmer at grazing).
// Each swell train fades out as the pixel footprint approaches its wavelength: at a grazing view one pixel row spans several
// wavelengths, so an unfiltered train aliased into dark horizontal lines (stronger on Metal / KosmicKrisp than on Windows).
// swellFilter / clock: WATER-MOTION-S1 (MC2_WATER_SHORE_VARIETY 3/4) takes the filtered, capped slope on every platform and may run the swell clock faster.
float2 gsSwellSlope(float2 wp, float time, float footprint, float viewDist, bool swellFilter, float clock) {
    float t = time * clock + 7.38;
    float2 p = wp / kSwellScale;
    float px = max(footprint / kSwellScale, 0.004);
    float4 k = float4(0.77, 1.55, 0.57, 1.7);   // wavenumber of each train in study units
    float4 w = (kSwellFade != 0 || swellFilter) ? 1.0 - smoothstep(0.35, 1.0, k * px) : float4(1.0);
    float2 e = float2((kSwellFade != 0 || swellFilter) ? min(px, 0.6) : px, 0.0);
    float2 slope = float2(gsElevation(p + e, t, w) - gsElevation(p - e, t, w), gsElevation(p + e.yx, t, w) - gsElevation(p - e.yx, t, w)) / (2.0 * e.x);
    float keep1 = 1.0 - smoothstep(0.12, 0.30, px * 6.8), keep2 = 1.0 - smoothstep(0.12, 0.30, px * 17.2);
    // keep1 is 0 once the pixel is wider than ~0.6 wu, which is every pixel but the closest: the capillary layer
    // (4 gsSmallWaves = 20 hashed noises) was evaluated and multiplied by zero. Skipping it is bit-identical.
    if (keep1 > 0.0) {
        float2 rough = float2(gsSmallWaves(p + e, t, keep2) - gsSmallWaves(p - e, t, keep2),
                          gsSmallWaves(p + e.yx, t, keep2) - gsSmallWaves(p - e.yx, t, keep2)) / (2.0 * e.x);
        slope += rough * keep1 * exp(-0.023 * viewDist / kSwellScale);
    }
    return kSwellGain * slope;
}
// liquids 04 rivulet (flow ripples, bank meniscus) and 15 river riffle (flow bands, bow ridge and wake behind obstacles).
// Study frame: x across the stream, y upstream (the flow runs toward -y).
static const float kRiverScale = 40.0;
float2 gsRiverSlope(float2 wp, float2 flowDir, float2 nin, float t, float shoreDist, float footprint) {
    float2 perp = float2(-flowDir.y, flowDir.x);
    float2 p = float2(dot(wp, perp), -dot(wp, flowDir)) / kRiverScale;
    float px = max(footprint / kRiverScale, 0.003), e = max(0.0028, px);
    float keep = 1.0 - smoothstep(0.25, 0.6, px * 64.0 * 0.16);   // the fastest train (1.83 x 35) sets the fade
    // 15: flow-scrolled sine bands; 04: the rivulet ripple phase.
    float2 g = float2(0.0);
    for (int k = 0; k < 4; ++k) {
        float2 q = p + (k == 0 ? float2(e, 0.0) : k == 1 ? float2(-e, 0.0) : k == 2 ? float2(0.0, e) : float2(0.0, -e));
        float flow = q.y + t * 0.55;
        float h = 0.008 * sin(flow * 19.0 + 3.2 * gs_noise2(q * float2(3.0, 2.0))) + 0.0045 * sin(flow * 32.0 + q.x * 10.0 + 1.3 * sin(7.0 * q.x));
        // The study's 11 x^2 front curvature assumed x centred on its stream; on world x (|x| ~ 150 here) it made a
        // sub-texel chirp that speckled every patch the flow test picks up (owner paradise 11-29 dark blob).
        float phase = 35.0 * q.y + 3.0 * sin(2.0 * q.x) + 4.0 * sin(6.0 * q.x + 2.0 * q.y) + 5.2 * t;
        h += (sin(phase) + 0.38 * sin(1.83 * phase + 2.4 * q.x)) * 0.006;
        float sg = k < 2 ? (k == 0 ? 1.0 : -1.0) : (k == 2 ? 1.0 : -1.0);
        if (k < 2) g.x += sg * h; else g.y += sg * h;
    }
    g = g / (2.0 * e) * keep;
    // study (x, y) gradient -> world: y points upstream (-flowDir)
    float2 slope = perp * g.x - flowDir * g.y;
    // 04 meniscus at the bank and 15 bow ridge along it, as slope along the inward normal.
    float sd = shoreDist / kRiverScale, w = max(0.018, 1.5 * px);
    float z = (sd - 0.24) / 0.095;
    float ridge = 0.029 * exp(-z * z) * (-2.0 * z / 0.095);
    float meniscus = -sign(sd - 0.016) / w * 0.023 * exp(-abs(sd - 0.016) / w);
    return slope + nin * (ridge + meniscus);
}
// 15 bow ridge upstream of a wading obstacle (a fresh mover stamp) and the wake chirp behind it.
float gsObstacleHeight(float2 d, float t) {
    float flank = sqrt(d.x * d.x + 0.008);
    float bow = d.y + 0.66 * flank - 0.24;
    float h = 0.029 * exp(-(bow / 0.095) * (bow / 0.095) - (flank / 0.46) * (flank / 0.46));
    float wake = 0.5 * flank + d.y;
    return h + 0.014 * sin(43.0 * wake + 0.6 * sin(2.1 * t)) * exp(-(wake / 0.38) * (wake / 0.38) - (flank / 0.49) * (flank / 0.49));
}
float2 gsObstacleSlope(float2 delta, float2 flowDir, float radius, float t) {
    float S = 2.0 * radius;
    float2 perp = float2(-flowDir.y, flowDir.x);
    float2 d = float2(dot(delta, perp), -dot(delta, flowDir)) / S;
    const float e = 0.0028;
    float2 g = float2(gsObstacleHeight(d + float2(e, 0.0), t) - gsObstacleHeight(d - float2(e, 0.0), t),
                  gsObstacleHeight(d + float2(0.0, e), t) - gsObstacleHeight(d - float2(0.0, e), t)) / (2.0 * e);
    return perp * g.x - flowDir * g.y;
}

struct ReactiveStamp { float4 positionRadiusAge; float4 velocityType; };
struct ReactiveRock { float4 circle; float4 seed; };   // circle: xy, radius and how much of the effect there is (0..1); seed: x
struct WaterReactive {
    ReactiveStamp stamps[128];
    uint counts[1024];
    uint indices[32768];   // 1024 tiles x kPerTile (RenderCore/water_reactive.h)
    ReactiveRock rocks[1024];
    uint rockRanges[4096]; // 64 x 64 tiles of 128 wu, the rocks that reach into each: first entry in rockIndices | their number << 16
    uint rockIndices[16384];
};
readonly [[vk::binding(13, 0)]] GLSLShaderStorageBuffer<WaterReactive> reactiveBuffer;

float3 reactiveWater(float2 worldXY, float pixelWidth, float2 flowDir, float riverAmt, float time) {
    int2 cell = int2(floor(worldXY / 256.0));
    uint tile = (uint(cell.y) & 31u) * 32u + (uint(cell.x) & 31u);
    float3 result = float3(0.0);
    for (uint i = 0u; i < min(reactiveBuffer.counts[tile], 32u); ++i) {
        ReactiveStamp s = reactiveBuffer.stamps[reactiveBuffer.indices[tile * 32u + i]];
        float2 delta = worldXY - s.positionRadiusAge.xy;
        if (dot(delta, delta) < 224.0 * 224.0)
            result += wr_profile(delta, s.velocityType.xy, s.positionRadiusAge.z,
                                 s.positionRadiusAge.w, s.velocityType.z, pixelWidth, s.velocityType.w);
        // Wading movers split a river's flow (glsl-studies 15): only the newest stamps of a mover's trail.
        if (riverAmt > 0.0 && s.velocityType.z > 0.5 && s.velocityType.z < 1.5 && s.positionRadiusAge.w < 0.5)
            result.xy += gsObstacleSlope(delta, flowDir, s.positionRadiusAge.z, time) * (riverAmt * (1.0 - smoothstep(0.2, 0.5, s.positionRadiusAge.w)));
    }
    return wr_combine(result);
}
// WATER-SHORE-REDO value 5: rocks and wrecks standing in the water (RenderCore/water_reactive.h placeRocks). The swell
// heaps up on the side it comes from, white water rings the stone and a thin tail of lace drifts off its lee. xy = slope, z = foam cover, w = veil over the drowned part of the stone.
float4 waterRocks(float2 worldXY, float footprint, float2 toShore, float coast, float time) {
    int2 cell = int2(floor(worldXY / 128.0));
    uint tile = (uint(cell.y) & 63u) * 64u + (uint(cell.x) & 63u);
    float4 result = float4(0.0);
    uint range = reactiveBuffer.rockRanges[tile], first = range & 0xffffu, end = first + (range >> 16u);
    for (uint at = first; at < end; at += 32u) {
        // Which of the next 32 rocks reach this pixel: a tight loop of its own, because most of them do not (1082: 0.04 ms at 4096x2160).
        uint hits = 0u;
        for (uint n = 0u; n < min(end - at, 32u); ++n) {
            float4 c = reactiveBuffer.rocks[reactiveBuffer.rockIndices[at + n]].circle;
            float2 d = worldXY - c.xy;
            float reach = c.z + ssRockReach(c.z);
            if (dot(d, d) < reach * reach) hits |= 1u << n;
        }
        for (; hits != 0u; hits &= hits - 1u) {
            ReactiveRock s = reactiveBuffer.rocks[reactiveBuffer.rockIndices[at + firstbitlow(hits)]];
            float2 delta = worldXY - s.circle.xy;
            float radius = s.circle.z, keep = s.circle.w, dist = max(length(delta), 0.01), off = dist - radius;
            SurfWave w = ssWave(s.circle.xy, toShore, coast, time);
            result.z = max(result.z, keep * ssRock(worldXY, delta, radius, s.seed.x * 31.0, w, footprint));
            result.w = max(result.w, keep * (1.0 - smoothstep(0.0, 0.35 * radius + 3.0, off)));
            float rockRipple = exp(-max(off, 0.0) / (0.8 * radius + 5.0)) * (1.0 - smoothstep(1.0, 4.0, footprint)) * ssRockFade(off, radius);
            result.xy += delta / dist * (keep * 0.10 * saturate(radius / 9.0) * rockRipple * cos(0.62 * off - 5.2 * time));
        }
    }
    return result;
}
#include "terrain/edge_haze.slang"   // VK-PARITY-F3: WATER-EDGE-FEATHER-1 (EDGE_HAZE_SKY, edgeHazeAmount)

// Global aliases (assigned in main) so the ported GL blocks below stay
// TEXTUALLY VERBATIM (GL declares these as uniforms at global scope).
static float u_skyYaw;
static float u_waterHdriLod;
static float u_waterReflStrength;
static float2 u_waterScreenSize;
static float4 cameraPos;

#define SKY_AMBIENT uEnv.cementSky.w
static const float WAVE_FREQ     = 0.030;
static const float WAVE_SPEED    = 6.0;
static const float WAVE_FADE_NEAR = 9000.0;
static const float WAVE_FADE_FAR  = 40000.0;

// Reflection consts — VERBATIM from gos_terrain_water_mdi.frag.
static const float REFL_F0         = 0.02;   // Schlick base reflectance (water ~0.02)
static const float REFL_MAX        = 0.55;   // WATER-REFL-DEFAULT-ON: raised from 0.30 for visible shiny
static const float REFL_WAVE_SLOPE = 0.05;   // fBm-gradient -> wave-normal slope (0.02-0.10)
// WATER-GRAZE-REFL-1 (VERBATIM from gos_terrain_water_mdi.frag): bias the reflected colour
// toward the authored sky/horizon tint at grazing angles.
static const float GRAZE_SKY_PULL  = 0.70;
static const float GRAZE_SKY_EXP   = 4.0;

//PORT-BEGIN:waterSkyShCoeffs
// GLSL sky SH coefficients with their basis scales folded by glslang.
// The constant term includes c4 * SH[0] - c5 * SH[6].
static const float3 kWaterSkySh[9] = {
    float3(1.77016187, 1.81129479, 1.65812171),
    float3(0.600688517, 0.591691732, 0.530013204),
    float3(0.0120656723, 0.00137716031, -0.00894487649),
    float3(2.01222587, 1.90003455, 1.54100513),
    float3(1.14525199, 1.10496032, 0.924592793),
    float3(0.014485959, 0.0140884956, 0.0100975335),
    float3(-0.755499899, -0.719657302, -0.580896676),
    float3(0.0434592739, 0.0390036255, 0.0281550605),
    float3(0.841806889, 0.793791592, 0.643425882)
};
//PORT-END:waterSkyShCoeffs

//PORT-BEGIN:waterEvalHdri
float3 waterEvalHdri(float3 rdir) {
    float s = sin(u_skyYaw), c = cos(u_skyYaw);
    float3 d = float3(rdir.x * c - rdir.y * s,
                       rdir.x * s + rdir.y * c,
                       rdir.z);
    float2 uv = float2(atan2(d.y, d.x) / (2.0 * 3.14159265) + 0.5,
                        1.0 - (asin(clamp(d.z, -1.0, 1.0)) / 3.14159265 + 0.5));
    float3 raw = u_hdri.SampleLevel(uv, u_waterHdriLod).rgb;
    // Reinhard per-channel: physical HDR values [0, inf) -> [0, 1).
    // Keeps blue > red for clear sky (hue preserved), prevents sun/bright-cloud
    // from collapsing to featureless white in the reflection mix.
    return raw / (raw + 1.0);
}
//PORT-END:waterEvalHdri

//PORT-BEGIN:waterEvalSkySh
float3 waterEvalSkySh(float3 n){
    return (  kWaterSkySh[8] * (n.x*n.x - n.z*n.z)
            + kWaterSkySh[6] * (n.y*n.y)
            + kWaterSkySh[0]
            + kWaterSkySh[4] * (n.x*n.y)
            + kWaterSkySh[5] * (n.y*n.z)
            + kWaterSkySh[7] * (n.x*n.z)
            + kWaterSkySh[3] *  n.x
            + kWaterSkySh[1] *  n.y
            + kWaterSkySh[2] *  n.z );
}
//PORT-END:waterEvalSkySh

float h21(float2 ip){
    float3 q = frac(float3(ip.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}
float vnoise(float2 uv){
    float2 i = floor(uv), f = frac(uv);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(h21(i),               h21(i + float2(1.0, 0.0)), f.x),
               lerp(h21(i + float2(0.0,1.0)), h21(i + float2(1.0, 1.0)), f.x), f.y);
}
// WATER-WAVES-GLINT: wind-driven wave trains that read from the RTS camera, lit by a GGX sun/moon and lamp specular.
// Analytic sine slopes with stationary, smoothly hashed short-wave packets (no history). Each train: (wind dir x, y, wavelength wu, slope amplitude
// A*k); a train's slope variance is slope^2 / 2. Trains below the pixel footprint fade out of the normal and their
// variance moves into the GGX roughness (LEAN-style), so distant water keeps a wide highlight instead of sparkling.
static const int   WAVE_TRAINS = 12;
// Two low-amplitude swells (420/640 wu, also carried by the vertex displacement) then ten short-crested components
// (15-55 wu). Directions spread about +-45 degrees around the wind (22 deg), phase i * 2.39996 rad: all deterministic.
static const float4  kWaveTrain[WAVE_TRAINS] = {
    float4(0.985, 0.174, 420.0, 0.030),
    float4(0.857, 0.515, 640.0, 0.030),
    float4(0.921, -0.391, 23.1, 0.050),
    float4(0.842, 0.539, 15.5, 0.050),
    float4(1.000, -0.031, 52.4, 0.050),
    float4(0.590, 0.808, 35.3, 0.050),
    float4(0.943, 0.334, 23.8, 0.050),
    float4(0.966, -0.257, 16.0, 0.050),
    float4(0.758, 0.653, 54.0, 0.050),
    float4(0.994, 0.111, 36.4, 0.050),
    float4(0.470, 0.883, 24.6, 0.050),
    float4(0.886, 0.463, 16.5, 0.050)};
static const float WAVE_G           = 30.0;    // deep-water dispersion in wu/s^2: 760 wu swell ~60 wu/s, 150 wu chop ~27 wu/s
static const float WAVE_RESOLVE_LO  = 2.0;     // pixels per wavelength: at or below -> roughness only
static const float WAVE_RESOLVE_HI  = 6.0;     // pixels per wavelength: at or above -> fully in the normal
static const float WAVE_PACKET_MIN  = 0.65;
static const float WAVE_PACKET_MAX  = 1.35;
static const float WAVE_PACKET_SPAN = 6.0;     // wavelengths per smooth packet, no corner or time-dependent reseeding
static const float WATER_ALPHA0     = 0.06;    // GGX alpha of the calm surface
static const float RIPPLE_OWNER_SCALE = 0.5;    // owner 11-27: small-ripple amplitude halved
static const float RIPPLE_SLOPE_VAR = 0.004;   // slope variance of the fine ripples once they fade with distance
static const float SUN_SPEC_GAIN    = 1.0;     // one energy-normalised sun/moon lobe at the default glint gain (0.30)
static const float LAMP_SPEC_GAIN   = 1.5;     // lamp/weapon pool-light specular scale at the default glint gain
// WATER-GLOSS-NEAR: water near the camera is seen steeply, where water's 0.02 Schlick reflectance leaves it a matte
// body colour. By day, within NEAR_GLOSS_END of the camera, the reflectance gets a floor (only steep views fall below
// it, so grazing far water keeps its Schlick value) and the calm-surface roughness tightens. Night is untouched.
static const float NEAR_GLOSS_START = 6000.0;  // wu from the camera: full near gloss inside
static const float NEAR_GLOSS_END   = 12000.0; // wu: no near gloss beyond (far water unchanged)
static const float NEAR_REFL_FLOOR  = 0.12;    // reflectance floor for close, steeply viewed water
static const float NEAR_ALPHA0      = 0.04;    // GGX alpha of the calm surface close to the camera
// Near gloss belongs to reflected sky and the calm-surface roughness, not an additional sun.
// A second broad GGX lobe added energy across the channel even outside the primary glitter path.
static const float NEAR_SKY_LIFT     = 0.4;    // reflected-sky brightening at full near gloss

// waterWaveBreakup (F.f9.w; 0 = legacy path verbatim): static world-XY value noise, smooth, no time term.
float waveBreakNoise(float2 q){
    float2 c = floor(q), f = frac(q);
    f = f * f * (3.0 - 2.0 * f);
    float4 h = frac(sin(float4(dot(c, float2(127.1, 311.7)), dot(c + float2(1, 0), float2(127.1, 311.7)),
                            dot(c + float2(0, 1), float2(127.1, 311.7)), dot(c + float2(1, 1), float2(127.1, 311.7)))) * 43758.5453);
    return lerp(lerp(h.x, h.y, f.x), lerp(h.z, h.w, f.x), f.y);
}

// ---- FAR WATER (water-far-1): pixels wider than a few cells drop work that is sub-pixel at that size. Each feature fades by the
// pixel's world width (pxW, wu), so there is no band and no pop; the full path is untouched near the camera and wherever a
// feature is not yet fully faded. farBits (MC2_WATER_DEBUG_MODE 32..63 = 32 + bits, default all) is an A/B switch: 1 mover/RT sun
// shadow, 2 wave packets (unresolved trains), 4 shore tent blur.
static const float kFarMoverLo = 16.0, kFarMoverHi = 48.0;   // a mech shadow (~30 wu) is under 2 pixels wide at pxW 16, under 1 at 48
static const float kFarTentLo  = 24.0, kFarTentHi  = 64.0;   // the 3x3 tent (96 wu) is below a pixel pair; screen derivatives of the depth match it
float2 waterWaveSlope(float2 p, float t, float footprint, float gain, float packetSize, int farBits, out float unresolvedVar){
    float2 s = float2(0.0);
    unresolvedVar = 0.0;
    const float brk = F.f9.w;
    float brkGain = 1.0, brkRot = 0.0;
    if (brk > 0.0) {
        // Calmer and choppier patches (about 1700 wu) and a few degrees of wind rotation (about 2600 wu), stationary.
        brkGain = 1.0 + brk * (2.0 * waveBreakNoise(p / 1700.0 + float2(3.7, 9.1)) - 1.0);
        brkRot  = brk * 0.2 * (2.0 * waveBreakNoise(p / 2600.0 + float2(41.3, 5.9)) - 1.0);
    }
    for (int i = 0; i < WAVE_TRAINS; ++i) {
        float4  w = kWaveTrain[i];
        float brkA = 1.0;
        if (brk > 0.0 && i >= 2) {
            float cr = cos(brkRot), sr = sin(brkRot);
            w.xy = float2(w.x * cr - w.y * sr, w.x * sr + w.y * cr);
            brkA = brkGain;
        }
        float k = 6.2831853 / w.z;
        float r = smoothstep(WAVE_RESOLVE_LO, WAVE_RESOLVE_HI, w.z / max(footprint, 1e-3));
        // Independent packet envelopes break the global lattice without noise-gradient normals.
        // Long swells retain their vertex-stage phase and amplitude; unresolved packet energy
        // goes into roughness using the very same local amplitude as the resolved normal.
        float packet = 1.0;
        if (i >= 2) {
            float scale = WAVE_PACKET_SPAN * w.z;
            float2 offset = float(i) * float2(19.19, 7.73);
            float2 lattice = p / scale + offset;
            float2 origin = floor(float2(-uT.halfMap) / scale + offset);
            float2 f = frac(lattice);
            float2 uv = (floor(lattice) - origin + f * f * (3.0 - 2.0 * f) + 0.5) / packetSize;
            // A train under one pixel per wavelength only feeds roughness; its patch noise (6 wavelengths wide) averages out
            // over the footprint, so past 1 pixel per wavelength the mean packet (1.0) replaces the texture fetch.
            float pw = (farBits & 2) != 0 ? clamp(w.z / max(footprint, 1e-3) - 1.0, 0.0, 1.0) : 1.0;
            if (pw > 0.0) {
                float noise = u_wavePackets.SampleLevel(float3(uv, (i - 2) / 4), 0)[(i - 2) % 4];
                packet = lerp(1.0, lerp(WAVE_PACKET_MIN, WAVE_PACKET_MAX, noise), pw);
            }
        }
        float a = w.w * gain * packet * brkA;
        unresolvedVar += 0.5 * a * a * (1.0 - r * r);
        if (r > 0.0) {
            float ph = k * dot(w.xy, p) - sqrt(WAVE_G * k) * t + float(i) * 2.39996;
            s += w.xy * (a * r * cos(ph));
        }
    }
    return s;
}

// GGX with height-correlated Smith visibility and Schlick Fresnel (water F0): energy-normalised lobe, times N.L.
float waterGgxSpec(float3 N, float3 V, float3 L, float alpha2){
    float NdotL = dot(N, L);
    if (NdotL <= 0.0) return 0.0;
    float NdotV = max(dot(N, V), 1e-3);
    float3  H     = normalize(L + V);
    float NdotH = max(dot(N, H), 0.0);
    float VdotH = max(dot(V, H), 0.0);
    float d     = NdotH * NdotH * (alpha2 - 1.0) + 1.0;
    float D     = alpha2 / (3.14159265 * d * d);
    float vis   = 0.5 / (NdotL * sqrt(NdotV * NdotV * (1.0 - alpha2) + alpha2)
                       + NdotV * sqrt(NdotL * NdotL * (1.0 - alpha2) + alpha2));
    float Fr    = REFL_F0 + (1.0 - REFL_F0) * pow(saturate(1.0 - VdotH), 5.0);   // VdotH can round above 1
    return D * vis * Fr * NdotL;
}

// Lamp and weapon pool lights reflected by the wave normal: the same grid cell walk and attenuation as the terrain
// pool term, with the GGX lobe toward each light instead of the flat diffuse pool.
// WATER-POOL-FUSE-1: ONE walk of the cell's lights returns both terms. Before, the GGX walk and tlp_terrainPoolLight
// (flat diffuse pool, surfaceNormal==macroNormal, no contact shadow, no local-shadow atlas) each re-fetched every light and
// re-ran the same attenuation and spot cone: with 48 mechs firing that doubled the water pass. Both bodies are kept
// term-for-term (tlp_terrainPoolLight in terrain_light_pool.hglsl): `spec` is the lamp specular sum, the return is the
// pool term with the soft-compress / dither tail.
float3 waterPoolLights(float3 wp, float3 N, float3 V, float alpha2, out float3 spec){
    spec = float3(0.0);
    int  lo = 0, hi = uT.numPoolLights;
    bool indexed = false;
    if (uT.lightGridDim > 0) {
        int2 c = int2(floor((wp.xy - float2(uT.lightGridMinX, uT.lightGridMinY))
                              * float2(uT.lightGridInvCellX, uT.lightGridInvCellY)));
        if (any(c < int2(0)) || any(c >= int2(uT.lightGridDim))) return float3(0.0);
        uint2 cell = lightGridCells[c.y * uT.lightGridDim + c.x];
        lo = int(cell.x);
        hi = int(cell.x + cell.y);
        indexed = true;
    }
    float3 pool = float3(0.0), poolMover = float3(0.0);
    for (int k = lo; k < hi; ++k) {
        int i = indexed ? int(lightGridIndices[k]) : k;
        if (i >= uT.numPoolLights || poolLights[i].lightType == 0u) continue;
        float3  vtl   = wp - poolLights[i].position;
        bool  mover = poolLights[i]._plPad1 > 0.5;
        float nearD = poolLights[i].closeDistance;
        float len, falloff;
        if (!lpa_evaluate(wp, poolLights[i].position, poolLights[i].lightType, poolLights[i]._plPad1,
                          mover, uT.lightPoolMoverScale, uT.lightPoolSoft, nearD,
                          poolLights[i].farDistance, poolLights[i].oneOverDistance, len, falloff)) continue;
        float3 plCol = poolLights[i].color * poolLights[i].intensity;
        if (mover) plCol *= uT.lightPoolMoverDim;
        spec += plCol * (falloff * waterGgxSpec(N, V, -vtl / max(len, 1e-3), alpha2));
        if (mover && uT.lightPoolMoverMax != 0) { poolMover = max(poolMover, plCol * falloff); continue; }
        pool += plCol * falloff;
    }
    pool += poolMover;
    if (uT.lightPoolCompress != 0) return lpa_dither(float3(1.0) - exp(-1.6 * pool), wp);
    return lpa_dither(min(pool, float3(1.0)), wp);
}

// Value 5: water depth from the 128 wu height grid through a quadratic B-spline. The seabed drops off a shelf within one or two fine cells, which
// drew a hard teal/navy step; light in real water is scattered sideways over many metres, so the colour follows this soft depth offshore.
float waterSoftDepth(float2 wp) {
    float2 g = clamp(float2(wp.x + uT.halfMap, uT.halfMap - wp.y) / 128.0, float2(0.0), float2(uT.mapSide - 1));
    float2 c = floor(g + 0.5), f = g - c;
    float3 wx = float3(0.5 * (0.5 - f.x) * (0.5 - f.x), 0.75 - f.x * f.x, 0.5 * (0.5 + f.x) * (0.5 + f.x));
    float3 wy = float3(0.5 * (0.5 - f.y) * (0.5 - f.y), 0.75 - f.y * f.y, 0.5 * (0.5 + f.y) * (0.5 + f.y));
    int2 i = int2(c);
    float h = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
        h += wy[y + 1] * dot(wx, float3(sampleH(i.x - 1, i.y + y), sampleH(i.x, i.y + y), sampleH(i.x + 1, i.y + y)));
    return max(F.f7.x - h, 0.0);
}
// The two baked fields of the atoll sea (water_shore_surface.comp.slang), through the same quadratic B-spline: xy = gradient of `enclosed` per wu,
// z = enclosed, w = open.
float4 waterAtollField(float2 wp) {
    float2 g = clamp(float2(wp.x + uT.halfMap, uT.halfMap - wp.y) / 128.0, float2(0.0), float2(uT.mapSide - 1));
    float2 c = floor(g + 0.5), f = g - c;
    float3 wx = float3(0.5 * (0.5 - f.x) * (0.5 - f.x), 0.75 - f.x * f.x, 0.5 * (0.5 + f.x) * (0.5 + f.x)), dx = float3(f.x - 0.5, -2.0 * f.x, f.x + 0.5);
    float3 wy = float3(0.5 * (0.5 - f.y) * (0.5 - f.y), 0.75 - f.y * f.y, 0.5 * (0.5 + f.y) * (0.5 + f.y)), dy = float3(f.y - 0.5, -2.0 * f.y, f.y + 0.5);
    int2 i = int2(c);
    float4 r = float4(0.0);
    [unroll] for (int y = -1; y <= 1; ++y) {
        int row = uT.visualSide * uT.visualSide + clamp(i.y + y, 0, uT.mapSide - 1) * uT.mapSide;
        float3 v = float3(shoreSurface[row + clamp(i.x - 1, 0, uT.mapSide - 1)], shoreSurface[row + clamp(i.x, 0, uT.mapSide - 1)], shoreSurface[row + clamp(i.x + 1, 0, uT.mapSide - 1)]);
        float3 e = floor(v) / 4095.0, o = frac(v);
        r += float4(wy[y + 1] * dot(dx, e), -dy[y + 1] * dot(wx, e), wy[y + 1] * dot(wx, e), wy[y + 1] * dot(wx, o));
    }
    return float4(r.xy / 128.0, r.zw);
}
// Colour depth of value 5: the true depth at the edge (the sand shows through), the soft depth past knee height.
float waterColourDepth(float2 wp, float depth) {
    if (depth <= 3.0 || depth >= 70.0) return depth;   // past 70 wu nothing of the bed is left
    return ws_colour_depth(waterSoftDepth(wp), depth);
}
static const float3 kClearWaterK = float3(0.082, 0.052, 0.051);   // value 5: the bed is gone within a few metres; one dark, greyed teal past it
static const float3 kSeaDeep = float3(0.040, 0.112, 0.122), kSeaShelf = float3(0.078, 0.150, 0.144);
// The wind waves of value 5: three tiles, each on its own turned axes. Filtering takes out what is too fine for the pixel; lost says how much.
struct WindWaves {
    float2 slope;
    float seen;   // variance of the slope per axis that the pixels still show
    float lost;   // and what is too fine for them: it widens the glint instead
};
WindWaves waterWindWaves(float2 wp, float2 dx, float2 dy) {
    WindWaves w; w.slope = float2(0.0); w.seen = 0.0; w.lost = 0.0;
    dx *= 2.2; dy *= 2.2;   // a level keeps a third of a wave of two texels: read at pixel size, those drew a fishbone pattern on the far sea
    [unroll] for (int i = 0; i < WT_LAYERS; ++i) {
        const float2 across = float2(cos(WT_TILE[i].w), sin(WT_TILE[i].w)) / WT_TILE[i].x, up = float2(-across.y, across.x);
        const float4 v = u_waveField.SampleGrad(float3(dot(wp, across), dot(wp, up), float(i)), float2(dot(dx, across), dot(dx, up)), float2(dot(dy, across), dot(dy, up)));
        w.slope += (across * v.x + up * v.y) * WT_TILE[i].x; w.lost += v.z; w.seen += v.w - v.z;
    }
    return w;
}
// Without the wave pass: two drifting layers of one tiling slope map, 0.006 of variance. World position and time only.
float2 waterRippleSlope(float2 wp, float time, float2 dx, float2 dy) {
    float2 a = wp / 173.0 + float2(0.021, 0.034) * time;
    float2 b = float2(0.8 * wp.x + 0.6 * wp.y, 0.8 * wp.y - 0.6 * wp.x) / 71.0 + float2(-0.047, 0.052) * time;
    float2 bx = float2(0.8 * dx.x + 0.6 * dx.y, 0.8 * dx.y - 0.6 * dx.x) / 71.0, by = float2(0.8 * dy.x + 0.6 * dy.y, 0.8 * dy.y - 0.6 * dy.x) / 71.0;
    float2 sa = u_shoreFoam.SampleGrad(frac(a), dx / 173.0, dy / 173.0).gb - 0.5, sb = u_shoreFoam.SampleGrad(frac(b), bx, by).gb - 0.5;
    return 1.5 * sa + 1.15 * float2(0.8 * sb.x - 0.6 * sb.y, 0.6 * sb.x + 0.8 * sb.y);
}

// 1 when dry land lies within the shelf reach of p. The offshore breaker line belongs to a coast; the same depth contour round an
// underwater bump in open sea (the shore field is depth-derived, so it cannot tell the two apart) must carry no foam.
float waterLandNearby(float2 p) {
    float land = 0.0;
    [unroll] for (int i = 0; i < 8; ++i) {
        const float a = float(i) * 0.7853982;
        const float2 d = float2(cos(a), sin(a));
        land = max(land, step(F.f7.x - 0.5, waterRawCenter(p + d * 120.0)));
        land = max(land, step(F.f7.x - 0.5, waterRawCenter(p + d * 260.0)));
    }
    return land;
}

[shader("fragment")]
#ifdef WATER_EARLY_TESTS
[earlydepthstencil]
#endif
void main([[vk::location(0)]] float4 Color,
          [[vk::location(3)]] float WaterThickness,
          [[vk::location(4)]] float3 WorldPos,
          float4 fragCoord : SV_Position,
          out float4 FragColor : SV_Target0, out float4 GBuffer1 : SV_Target1)
{
    if (retainUnusedBindings()) {
        uint count, stride;
        uC_cementWordsF.GetDimensions(count, stride);
        int sizes = texSize2D(u_colormap).x | texSize3D(u_cementArt).x | int(count);
        if (sizes == 0) WorldPos = 0.0;
    }
    int debugMode = int(F.debug.x);
    if (debugMode == 7) { FragColor = float4(kWaterAbsorption != 0 ? 1.0 : 0.0); GBuffer1 = float4(0.0); return; }   // hidden: the absorption multiply passes 1
    // o_isWater==1 base-water branch (reflection/HDRI OFF -> skipped).
    float time    = F.f0.x;
    float3  camPos  = F.f0.yzw;
    float alphaDepth        = F.f1.x;
    float ABSORPTION_DENSITY = F.f1.y;
    float WATER_MAX_ALPHA   = F.f1.z;
    float RIPPLE_GAIN       = F.f1.w;
    float GLINT_GAIN        = F.f2.x;
    float3  DEEP_COLOR    = F.DEEP_COLOR.xyz;
    float3  SHALLOW_COLOR = F.SHALLOW_COLOR.xyz;
    // RUNG-6.5: global aliases feeding the verbatim-ported reflection blocks.
    u_waterReflStrength = F.f2.y;
    u_skyYaw            = F.f2.z;
    u_waterHdriLod      = F.f2.w;
    u_waterScreenSize   = F.f3.xy;
    cameraPos           = float4(camPos, 1.0);

    float3  viewVec = camPos - WorldPos;
    const int  farBits = (debugMode >= 32 && debugMode < 64) ? debugMode - 32 : 31;
    const float2 shoreDx = ddx(WorldPos.xy), shoreDy = ddy(WorldPos.xy);
    // World width of one pixel across the view (wu): the smaller screen axis. At a grazing angle the other axis stretches along the
    // view direction (a low camera over near water reads 100+ wu there) and must not count as a far, sub-pixel surface.
    const float pxW = min(length(shoreDx), length(shoreDy));
    const float farTent = (farBits & 4) != 0 ? smoothstep(kFarTentLo, kFarTentHi, pxW) : 0.0;
    //PORT-BEGIN:waterBaseColor
    float waveLOD = 1.0 - smoothstep(WAVE_FADE_NEAR, WAVE_FADE_FAR, length(viewVec));

    // SHORE-FIELD-1: deep/shallow tint from the smooth shore field (mode 3), not the coarse
    // per-vertex thickness -- no more deep-water diamonds around single low vertices.
    // Evaluated for every fragment (uniform control flow) so its screen derivative is defined.
    const bool hasVisual = uT.visualMode != 0 && uT.visualSide > 1;
    // Visual-surface shore coverage is always positive; depth owns its silhouette.
    if (kReflectionCoverage != 0 && hasVisual) { FragColor = float4(1.0); GBuffer1 = float4(0.0); return; }
    float fieldThick = 0.0;
    float2 hn = float2((WorldPos.x - F.f5.x) / max(F.f5.z, 1e-5),
                   (F.f5.y - WorldPos.y) / max(F.f5.w, 1e-5));
    const bool hasField = int(F.f4.x + 0.5) == 3 && int(F.f4.y + 0.5) != 0
                      && !(hn.x < 0.0 || hn.x > 1.0 || hn.y < 0.0 || hn.y > 1.0);
    if (hasField && !hasVisual)
        fieldThick = F.f7.x - wse_bicubicHeight(u_shoreHeightTex, hn);
    // The cooked SDF predates raster-depth coverage. Its zero crossing can sit on
    // dry land, leaving a shallow strip and a detached foam contour in wet pixels.
    // Read shore inputs from the same filtered fine surface as the terrain.
    float4x4 shoreRaw, shoreSurface;
    int2 shoreOrigin = int2(0);
    float fineCenter = 0.0;
    bool tent = true;
    // Any map with the fine visual surface reads shore depth from it, cooked SDF or not: without the SDF (mod maps) the
    // fallback was the per-vertex thickness, whose gradient is constant per 128-wu triangle, so the coast band, swash
    // frame and ripple field switched per triangle (owner paradise 11-29: big triangle facets, light-blue wedges).
    if (hasVisual) {
        float2 grid = clamp(float2(WorldPos.x - 32.0 + uT.halfMap, uT.halfMap - (WorldPos.y + 32.0)) / 32.0,
                          float2(0.0), float2(uT.visualSide - 1));
        shoreOrigin = min(int2(floor(grid)), int2(uT.visualSide - 2));
        int record = uT.visualSide * uT.visualSide + 2 * (shoreOrigin.x + shoreOrigin.y * uT.visualSide);
        float threshold = heightsFine[record], flat4 = heightsFine[record + 1];
        bool full = debugMode != 5 && (hiresBlendW() != 1.0 || flat4 == 0.0);
        tent = kLowWater == 0 && debugMode != 5 && (hiresBlendW() != 1.0 || F.f7.x < threshold); // partial far blend mixes coarse heights: thresholds bound only the fine surface
        if (farTent >= 1.0) tent = false;   // far: centre height only, the gradient comes from the screen derivatives below
        if (full && !tent) {
            fineCenter = waterFineHeight(WorldPos.xy);
        } else if (full) {
            waterSurfaceCache(shoreOrigin, shoreRaw, shoreSurface);
            fineCenter = waterCachedHeight(WorldPos.xy, shoreOrigin, shoreRaw, shoreSurface);
        } else if (tent) {
            shoreRaw = waterRawCache(shoreOrigin);
            shoreSurface = shoreRaw;
            fineCenter = waterCachedHeight(WorldPos.xy, shoreOrigin, shoreRaw, shoreSurface);
        } else {
            fineCenter = waterRawCenter(WorldPos.xy);
        }
        fieldThick = F.f7.x - fineCenter;
    }
#ifdef MC2_CLIFF_LIST
    // A separate render-only height chart follows the wall and loose
    // blocks down to the tide. Keep raster coverage and wave motion intact.
    bool headland = hasVisual && uT._csmPad1 > 0 &&
        all(WorldPos.xy >= float2(-720,370)) && all(WorldPos.xy <= float2(600,1280));
    headland = headland && !headlandReplaced();
    if (headland) {
        float2 q = (WorldPos.xy - float2(-760,340)) * .4;
        int i = uT._csmPad1 + int(q.x) + 576*int(q.y);
        float2 t = frac(q);
        float h = lerp(lerp(heightsFine[i], heightsFine[i+1], t.x),
                       lerp(heightsFine[i+576], heightsFine[i+577], t.x), t.y);
        fieldThick = F.f7.x - h;
        tent = false;
    }
    // Further scanned cliffs: inside a footprint the water's depth comes from the cliff's own render heights, not the old bed.
    for (uint m = hasVisual ? cliffMaskAt(WorldPos.xy) : 0; m != 0; m &= m - 1) {
        const uint k = firstbitlow(m) + 1;
        if (cliffPlane(k, 0, WorldPos.xy) >= 0.0) {
            fieldThick = F.f7.x - cliffPlane(k, 2, WorldPos.xy);
            headland = true;
            tent = false;
        }
    }
#endif
    // Raster depth still owns coverage, including patch stitching and morph.
    float softnessThick = fieldThick;
    const float fieldThickFw = fwidth(fieldThick);
    float tintThick = (hasField || hasVisual) ? max(fieldThick, 0.0) : max(WaterThickness, 0.0);   // negative where the feathered mesh overhangs land: it pushed the scatter term below zero (black band)
    if (kWaterAbsorption != 0) {
        if (tintThick <= 0.0) discard;
        // Multiply every submerged receiver, not just the seabed. Keep the
        // seabed's RGB Beer-Lambert law; reflection and foam are added later.
        float3 eye = normalize(viewVec);
        float3 transmission = exp(-float3(0.07, 0.022, 0.024) * tintThick
                                * (1.0 + 1.0 / max(abs(eye.z), 0.25)));
        if (F.foam.w > 4.5) {
            const float3 clearK = F.hazeHorizon.w > 0.0 && hasVisual && int(F.f3.w + 0.5) == 2 ? AT_K : kClearWaterK;   // as `atoll` below: the coastal look only
            transmission = exp(-clearK * waterColourDepth(WorldPos.xy, tintThick) * (1.0 + 1.0 / max(abs(eye.z), 0.25)));
        }
        // The colour draw dissolves into the map-edge haze; the absorption must too, or it darkens the hazed seabed
        // in reef-shaped patches at the far edge (owner paradise 11-29).
        if (F.f8.x != 0.0 && F.f8.z > 0.0)
            transmission = lerp(transmission, float3(1.0), clamp(edgeHazeAmount(WorldPos.xy, F.f8.z) * F.f8.y, 0.0, 1.0));
        FragColor = float4(transmission, 1.0 - min(transmission.r, min(transmission.g, transmission.b)));
        GBuffer1 = float4(0.0);
        return;
    }
    // Recover horizontal shore distance from the depth field already sampled above.
    // World-space gradients keep the wash width stable across camera zoom and shore slopes.
    // Derivatives precede coverage discard so helper lanes remain defined at the coast.
    float shoreDepth = (hasField || hasVisual) ? fieldThick : WaterThickness;
#ifdef MC2_RT_SUN_SHADOWS
    rtSunPixelWorld = rtSunFinestPixelWorld(shoreDx, shoreDy);   // sun cache screen-footprint switch (rt_terrain_sun_cache.glsl)
#endif
    float2 depthD = float2(ddx(shoreDepth), ddy(shoreDepth));
    float shoreDet = shoreDx.x * shoreDy.y - shoreDx.y * shoreDy.x;
    float2 shoreGrad = float2(shoreDy.y * depthD.x - shoreDx.y * depthD.y,
                          shoreDx.x * depthD.y - shoreDy.x * depthD.x)
                   / (abs(shoreDet) > 1e-6 ? shoreDet : 1e-6);
    // The fine surface is a 32-unit bilinear grid: its screen gradient jumps per triangle and the contour of its
    // depth is a polygon. Take shoreDepth and its gradient from a 3x3 tent blur of the same height (C1, rounded
    // contours, continuous gradient); coverage and tint keep the raw fine height.
    if (hasVisual && tent) {
        const float gh = 32.0;
        float2 wp = WorldPos.xy;
        float h00 = waterCachedHeight(wp + float2(-gh, -gh), shoreOrigin, shoreRaw, shoreSurface);
        float h10 = waterCachedHeight(wp + float2(0.0, -gh), shoreOrigin, shoreRaw, shoreSurface);
        float h20 = waterCachedHeight(wp + float2(gh, -gh), shoreOrigin, shoreRaw, shoreSurface);
        float h01 = waterCachedHeight(wp + float2(-gh, 0.0), shoreOrigin, shoreRaw, shoreSurface);
        float h11 = fineCenter;
        float h21 = waterCachedHeight(wp + float2(gh, 0.0), shoreOrigin, shoreRaw, shoreSurface);
        float h02 = waterCachedHeight(wp + float2(-gh, gh), shoreOrigin, shoreRaw, shoreSurface);
        float h12 = waterCachedHeight(wp + float2(0.0, gh), shoreOrigin, shoreRaw, shoreSurface);
        float h22 = waterCachedHeight(wp + float2(gh, gh), shoreOrigin, shoreRaw, shoreSurface);
        shoreDepth = lerp(F.f7.x - (h00 + 2.0 * h10 + h20 + 2.0 * h01 + 4.0 * h11 + 2.0 * h21 + h02 + 2.0 * h12 + h22) / 16.0, shoreDepth, farTent);
        shoreGrad = lerp(-float2((h20 + 2.0 * h21 + h22) - (h00 + 2.0 * h01 + h02),
                              (h02 + 2.0 * h12 + h22) - (h00 + 2.0 * h10 + h20)) / (8.0 * gh), shoreGrad, farTent);
    }
#ifdef MC2_CLIFF_LIST
    if (!headland)
#endif
    if (hasVisual && !tent && farTent < 1.0) shoreGrad = float2(0.0);
    float shoreSlope = max(length(shoreGrad), 0.08);
    float shoreDistance = max(shoreDepth, 0.0) / shoreSlope;
    float foamAA = max(max(length(shoreDx), length(shoreDy)), 1.0);

    // WATER-WAVES-GLINT: surface normal = wind wave trains (world-XZ sine slopes, no noise), and the GGX
    // roughness that carries every slope the pixel cannot resolve. The wave/ripple strength follows the ripple gain
    // (default 0.22) and the glint strength follows the glint gain (default 0.30). Low/Potato keeps flat geometry:
    // every train goes to roughness. Before the coverage discard so the normal's derivatives stay defined.
    float      footprint = (uT._lightPad1 != 0) ? 1e9 : max(length(shoreDx), length(shoreDy));
    float      waveVar = kLowWater != 0 ? 0.02 : 0.0;
    float2  waveSlope = float2(0.0);
    float packetSize = float(texSize3D(u_wavePackets).x);
    const bool sea5 = kWaterSea != 0 || int(F.foam.w + 0.5) == 5;
    if (kLowWater == 0 && debugMode != 3 && !sea5) waveSlope = waterWaveSlope(WorldPos.xy, time, footprint, RIPPLE_GAIN / 0.22, packetSize, farBits, waveVar);
    int shorelineLook = kWaterSea != 0 ? 1 : max(int(F.f3.w + 0.5) - 1, 0);
    // WATER-SHORE-VARIETY (owner 12-18 WATER-B): F.foam.w picks the look, 0 = A (main as before), 1 = B (shore run-up + patch variety + HF
    // shading off the glint), 2 = C (cheaper: run-up lip, wider near reflection floor; wave breakup is on for B and C via F.f9.w).
    const int wv = kWaterSea != 0 ? 5 : int(F.foam.w + 0.5);
    const bool wvB = wv == 1 || wv == 3 || wv == 4;   // the B look's colour variety and off-glint shading (3/4 carry it)
    float slick = 0.0;
    float hfKeep = 1.0 - smoothstep(1.5, 5.0, footprint);   // HF facet shading fades as the facets drop under a few pixels (no far sparkle)
    float coastWeight = (1.0 - (shorelineLook == 1 ? smoothstep(170.0, 260.0, shoreDistance)   // coastal look: reaches the shelf break
                                                   : smoothstep(36.0, 100.0, shoreDistance)))
                      * smoothstep(0.04, 0.08, length(shoreGrad));
    // WATER-MOTION-S1 (wv 3/4): ONE surf signal, the main swell's phase at this pixel; no shore clock, no phase from shoreDistance.
    const float  swellClock = wv == 5 ? SS_CLOCK : wv == 4 ? 1.42 : kSwellClock;
    // Value 5 (include/shore_surf.slang): the swell bends toward the coast, breaks at an irregular depth and runs up the sand.
    const float  slopeLen = length(shoreGrad);
    const float2 toShore = -shoreGrad / max(slopeLen, 1e-4);
    const float  realCoast = wv == 5 ? smoothstep(0.03, 0.08, slopeLen) : 0.0;
    const float  sandy = 1.0 - smoothstep(0.30, 0.60, slopeLen);   // rock takes the sea without breakers
    // 1091: breakers, foam and the bore only on the open sea; lakes and rivers keep their ripples, mirror image and wakes.
    const float  openSea = wv == 5 ? ssOpenSea(WorldPos.xy, uT.mapSide, uT.halfMap) : 1.0;
    // With the baked coast ssWave knows where the land is, also over a flat bed; sw.expo then says where there is no surf.
    // 1093: the solved flow of a river (F.fog_color.x = MC2_RIVER_FLOW look: 0 off, 1 full, 2 quiet (the default), 3 stronger). mask 0 off the rivers.
    const float  riverLook = F.fog_color.x;
    RiverLook river = rfLook(float2(0.0));
    river.mask = 0.0;
    if (wv == 5 && riverLook > 0.5 && openSea < 1.0 && kLowWater == 0) {
        river = rfLook(rfFlow(WorldPos.xy, uT.mapSide, uT.halfMap));
        river.mask *= 1.0 - openSea;
    }
    const float  riverStrength = riverLook > 2.5 ? 1.6 : riverLook > 1.5 ? 0.6 : 1.0;
    const float  riverBank = river.mask * (1.0 - smoothstep(0.0, 40.0, shoreDistance));   // the damp edge and the bank ripples
    const bool   inSurf = wv == 5 && openSea > 0.0 && (realCoast > 0.0 || SS_SHORE_ON) && sandy > 0.0 && shoreDepth < 16.0 && shoreDistance < SS_REACH_WU;
    SurfWave sw; sw.n = 0.0; sw.u = 0.0; sw.dir = float2(0.0, 1.0); sw.expo = 0.0; sw.climb = 0.0;
    if (inSurf) sw = ssWave(WorldPos.xy, toShore, realCoast, time);
    const float3 surf = wv == 3 || wv == 4 ? gsSwellPhase(WorldPos.xy, time, swellClock) : float3(0.0, 0.0, 1.0);
    const float  surfExpo = wv >= 3 ? saturate(-dot(surf.yz, shoreGrad / max(length(shoreGrad), 1e-4))) * smoothstep(0.04, 0.08, length(shoreGrad)) : 1.0;   // lee shores stay calm
    float swashPhase = wv >= 3 ? surf.x : time * F.swash.x + dot(WorldPos.xy, float2(0.003, 0.002));
    float swashFront = F.swash.y + (kLowWater == 0 ? F.swash.z * sin(swashPhase) : 0.0);
    // Coastal look (after gokayfem coastal-water, MIT): eight dispersive ripple trains spread on the golden angle (no
    // wind streaks), each faded as its wavelength nears the pixel footprint; the faded slope goes to the GGX roughness.
    float rippleCrest = 0.0;
    if (kLowWater == 0 && shorelineLook == 1 && debugMode != 3 && !sea5) {
        // Open water (owner refs 1-3): wind gusts roughen patches of tens to hundreds of metres (cat's paws) between
        // glassy slicks, at two scales; a gentle domain warp bends the wavefronts so direction and wavelength vary.
        // One field from open water right up to the shallows (owner 11-29): nothing here varies with shore distance.
        float2  gp = WorldPos.xy + float2(0.0, 6.0) * time;
        float gustBig = smoothstep(0.3, 0.7, vnoise(gp / 900.0 + 3.1)), gustSmall = smoothstep(0.25, 0.75, vnoise(gp / 260.0 + 11.7));
        float gust = lerp(0.06, 1.6, gustBig * (0.35 + 0.65 * gustSmall));
        slick = 1.0 - gustBig;
        float2  warpP = WorldPos.xy + 70.0 * (float2(vnoise(WorldPos.xy / 650.0), vnoise(WorldPos.xy / 650.0 + 23.0)) - 0.5);
        waveSlope *= 0.3 * gust; waveVar *= 0.09 * gust * gust;
        for (int i = 0; i < 10; ++i) {   // trains 8-9 (L 6.6-4.5) break the near glint into sparkle
            float L = 90.0 * pow(0.69, float(i)), k = 6.2831853 / L, s = RIPPLE_OWNER_SCALE * 0.055 * pow(0.84, float(i)) * (RIPPLE_GAIN / 0.22)
                    * (i < 3 ? lerp(0.35, 1.4, gustBig) : gust);
            float keep = smoothstep(2.0, 6.0, L / max(footprint, 1e-3));
            // A train narrower than 2 pixels adds only its roughness variance; its phase, slope and crest are x0 (exact skip).
            if (keep > 0.0) {
                float angle = 0.7 + 2.39996 * float(i);
                float2  d = float2(cos(angle), sin(angle));
                float ph = k * dot(d, warpP + float(i) * float2(31.0, 17.0)) - sqrt(WAVE_G * k) * time;
                waveSlope += d * (s * keep * cos(ph));
                if (i < 8) rippleCrest += s * k * keep * sin(ph);   // -Laplacian: crest convexity
            }
            waveVar += 0.5 * s * s * (1.0 - keep * keep);
        }
        rippleCrest /= RIPPLE_OWNER_SCALE * 0.0675 * max(RIPPLE_GAIN / 0.22, 1e-3);   // sum of s*k over the trains: 1 where every crest meets
    }
    float foldingFoam = 0.0;
    if (kLowWater == 0 && shorelineLook == 2 && debugMode != 3 && F.debug.y < 0.5) {
        float3 dx=(fftShore(WorldPos.xy+float2(1,0),shoreDepth)-fftShore(WorldPos.xy-float2(1,0),shoreDepth))*0.5;
        float3 dy=(fftShore(WorldPos.xy+float2(0,1),shoreDepth)-fftShore(WorldPos.xy-float2(0,1),shoreDepth))*0.5;
        float jacobian=(1.0+dx.x)*(1.0+dy.y)-dx.y*dy.x;
        foldingFoam=1.0-smoothstep(0.25,0.85,jacobian);
        float resolved=1.0-smoothstep(3.0,12.0,footprint);
        float2 fftSlope = float2(dx.z,dy.z);
        float retained = lerp(1.0, 0.6, coastWeight);
        waveVar = waveVar * retained * retained
                + 0.5 * dot(fftSlope, fftSlope) * coastWeight * coastWeight * (1.0 - resolved * resolved);
        waveSlope = waveSlope * retained + fftSlope * resolved * coastWeight;
    }
    // The atoll sea: where this pixel lies (lagoon or open sea), the swell that passes it and the wind ripples on top.
    const bool atoll = wv == 5 && F.hazeHorizon.w > 0.0 && hasVisual && shorelineLook == 1;
    AtollPlace place; place.lagoon = 0.0; place.open = 0.0;
    AtollSwell swell; swell.slope = float2(0.0); swell.crest = 0.0;
    float enclosed = 0.0, rise = 0.0;
    if (atoll) {
        float4 field = waterAtollField(WorldPos.xy); place = atPlace(WorldPos.xy, field.xyz, field.w); enclosed = field.z;
        rise = smoothstep(3.0, 14.0, shoreDepth) * (1.0 - smoothstep(60.0, 140.0, shoreDepth));   // the waves stand higher where the bottom comes up
    }
    // glsl-studies 12 swell. The river-flow term is gone (owner 12-18: MC2 has no flow data, it drew zig-zag line fields in channels).
    WindWaves wind; wind.slope = float2(0.0); wind.seen = 0.0; wind.lost = 0.0;
    float2  riverFlow = float2(0.0, -1.0);
    float riverAmt = 0.0;
    if (kLowWater == 0 && debugMode != 3 && F.debug.y < 0.5) {
        // The swell runs right up to the swash zone (owner 11-29: no calm band along the coast); the swash takes over there.
        float openAmt = 1.0 - (1.0 - smoothstep(8.0, 40.0, shoreDistance)) * smoothstep(0.04, 0.08, length(shoreGrad));
        // Value 5 shades no swell at all: its long crests were the wide dark and light bands (owner reference 12-22 11:25). Wind waves only.
        if (wv == 5) {
            if (F.fog_color.w > 0.5) wind = waterWindWaves(WorldPos.xy, shoreDx, shoreDy);
            else { wind.slope = waterRippleSlope(WorldPos.xy, time, shoreDx, shoreDy); wind.seen = 0.006; }
            waveSlope = wind.slope;
            if (river.mask > 0.0) {   // the river's own ripples, carried along by the flow, replace the wind waves; a little of them stays
                float2 bankDir = float2(-toShore.y, toShore.x);
                bankDir = dot(bankDir, river.dir) < 0.0 ? -bankDir : bankDir;   // the way along the bank is the flow's, never the shore's guess
                waveSlope = lerp(waveSlope, rfRippleSlope(WorldPos.xy, river, bankDir, riverBank, riverStrength, time, footprint) + 0.15 * wind.slope, river.mask);
                riverFlow = river.dir; riverAmt = river.mask;
            }
            if (!atoll && openSea < 1.0) {   // 1091: lakes lie still. The sea's wind waves drew short light and dark streaks all over them; a river keeps a little more
                const float calm = waterCalm(openSea, river.mask, atoll);
                waveSlope *= calm;
                wind.slope *= calm; wind.seen *= calm * calm; wind.lost *= calm * calm;
            }
        }
        if (atoll) {
            const float gain = lerp(0.55, 1.0, smoothstep(6.0, 60.0, shoreDepth)) * atGust(WorldPos.xy);   // calmer over the sand
            wind.slope *= gain; wind.seen *= gain * gain; wind.lost *= gain * gain;
            // The bays behind the reef get smaller waves, also where an island lies in front: what comes through the passes fans out (owner 12-22 14:18).
            place.open = max(place.open, place.lagoon * lerp(0.60, 0.72, place.open));
            float reach = min(place.open, lerp(1.0, 0.8, place.lagoon)) * smoothstep(0.0, 14.0, shoreDepth);
            if (reach > 0.0) {
                swell = atSwell(WorldPos.xy, time, F.hazeHorizon.w, rise, footprint);
                swell.slope *= reach; swell.crest *= reach;
            }
            waveSlope = wind.slope * (1.0 + 0.25 * swell.crest) + swell.slope;   // the wind ripples stand a little steeper on a crest
        }
        if (wv != 5)
        if (openAmt > 0.0) waveSlope += gsSwellSlope(WorldPos.xy, time, footprint, length(viewVec), wv >= 3, swellClock) * openAmt;
    }
    // WATER-MOTION-S1: ONE normal. The wake slope joins the wave slope before the normal is built (and before the coverage discard, so its
    // derivatives are defined); sky/baked/planar reflection, Fresnel, glints, AA variance and body shading all read the sum.
    float3 reactive = float3(0.0);
    const float reactivePixelWidth = max(length(shoreDx), length(shoreDy));
    if (wv >= 3 && !(kLowWater != 0 || debugMode == 3 || F.debug.y > 0.5 || waveLOD <= 0.0)) {
        reactive = reactiveWater(WorldPos.xy, reactivePixelWidth, riverFlow, riverAmt, time * 0.6) * waveLOD;
        waveSlope += reactive.xy;
    }
    // Value 5: the breaking wave. The foam is ssFoam's, the same function that draws it on the sand (ssGroundFoam), so it has no edge at the waterline.
    float surfFoam = 0.0, surfFresh = 0.0, rockVeil = 0.0;
    if (wv == 5 && kLowWater == 0 && shorelineLook == 1 && debugMode != 3) {
        if (inSurf) {
            float strength = 0.75 * sandy * sw.expo * ssSurfZone(shoreDepth, shoreDistance) * openSea;
            float uPx = footprint * SS_K0 / SS_TWO_PI;   // wave periods one pixel spans
            SurfCrest crest = ssCrest(ssBreak(WorldPos.xy, sw.n - 1.0, shoreDepth, shoreDistance, strength), ssBreak(WorldPos.xy, sw.n, shoreDepth, shoreDistance, strength),
                                      ssBreak(WorldPos.xy, sw.n + 1.0, shoreDepth, shoreDistance, strength), sw.u, max(0.025, 1.5 * uPx));
            crest = ssSeaFront(crest, WorldPos.xy, sw, shoreDepth, shoreDistance, strength);
            surfFoam = ssFoam(WorldPos.xy, sw, crest, shoreDx, shoreDy, footprint);
            waveSlope += sw.dir * (crest.slope * (1.0 - smoothstep(0.05, 0.25, uPx)));
        }
        float4 rocks = waterRocks(WorldPos.xy, footprint, toShore, realCoast, time);
        waveSlope += rocks.xy;
        rocks.z *= max(openSea, smoothstep(0.3, 0.8, river.speedMs) * river.mask);   // no white water round the stones of a lake; a river parts at its stones
        if (river.mask > 0.0) surfFoam = max(surfFoam, rfBankFoam(WorldPos.xy, river, riverBank, shoreDistance, riverLook > 1.5 ? (riverLook > 2.5 ? 1.0 : 0.0) : 0.6, time));
        rockVeil = rocks.w;
        if (rocks.z > 0.01) {
            if (!inSurf) sw = ssWave(WorldPos.xy, toShore, realCoast, time);   // the foam of a rock past the surf rocks to the same waves
            float lace = ssLace(WorldPos.xy, sw.dir, 0.0, 5.0 * sin(SS_TWO_PI * sw.u), shoreDx, shoreDy);
            surfFoam = max(surfFoam, ssTorn(rocks.z, 0.6 * rocks.z, lace, footprint));
        }
    }
    // B: a shoreward-travelling crest train (L 40 wu) in the shallows, so waves visibly arrive (the swell fades out toward the shore).
    float shoreCrest = 0.0;
    if (wv == 1 && kLowWater == 0 && shorelineLook == 1 && debugMode != 3 && coastWeight > 0.0 && length(shoreGrad) > 0.04) {   // not for 3/4: no phase from shoreDistance
        float2 nin = shoreGrad / length(shoreGrad);
        float cph = 0.157 * shoreDistance + 2.0 * time + 1.7 * vnoise(WorldPos.xy / 500.0);
        float cka = smoothstep(2.0, 6.0, 40.0 / max(footprint, 1e-3));
        shoreCrest = cka * coastWeight;
        waveSlope -= nin * (0.07 * shoreCrest * cos(cph));
        shoreCrest *= sin(cph);
    }
    float3  waveN     = normalize(float3(-waveSlope, 1.0));  // world-XZ wave trains only: no screen-space or noise gradient
    float3  vdir      = normalize(cameraPos.xyz - WorldPos);  // MC2 Z-up
    // Specular AA: the normal's own screen-space variance (Kaplanyan-Hill) on top of the unresolved train variance.
    float3  dNx = ddx(waveN), dNy = ddy(waveN);
    float kernelVar = 0.25 * (dot(dNx, dNx) + dot(dNy, dNy));
    float nearGloss = (1.0 - smoothstep(NEAR_GLOSS_START, NEAR_GLOSS_END, length(viewVec)))
                    * (1.0 - clamp((0.6 * uEnv.nightState.z) / 0.6, 0.0, 1.0));
    float alpha0 = lerp(WATER_ALPHA0, NEAR_ALPHA0, nearGloss);
    if (wvB) alpha0 *= lerp(1.0, 0.7, slick);   // B: glassy slicks tighten the GGX
    float specAlpha2 = clamp(alpha0 * alpha0
                             + 2.0 * (waveVar + RIPPLE_SLOPE_VAR * (1.0 - waveLOD) * (RIPPLE_GAIN / 0.22))
                             + min(2.0 * kernelVar, 0.18), 0.0, 0.36);
    // Wind ripples below a pixel: a wide soft glitter field, not a mirror. 0.016 stands for all of them (every wave of the tiles together: 0.011),
    // so what the tiles lose does not come on top. The atoll sea shades its glint from `wind` itself.
    if (wv == 5) specAlpha2 = clamp(specAlpha2 + 0.016 + 0.05 * surfFoam, 0.0, 0.36);
    // Coastal night (f3.z: the mission night dim, 0 by day): moonlight, a soft moon path, a dim desaturated column, faint foam.
    float coastNight = shorelineLook == 1 ? clamp((0.6 * uEnv.nightState.z) / 0.6, 0.0, 1.0) : 0.0;
    if (shorelineLook == 1) specAlpha2 = max(specAlpha2, lerp(0.008, 0.04, coastNight));   // coastal: no mirror-sharp blobs on the long trains
    float trans   = clamp(exp(-tintThick * ABSORPTION_DENSITY), 0.0, 1.0);
    float3  waterCol = lerp(DEEP_COLOR, SHALLOW_COLOR, trans);
    if (shorelineLook > 0) {
        float3 lagoon = lerp(float3(0.055, 0.24, 0.23), SHALLOW_COLOR, smoothstep(0.0, 24.0, max(shoreDepth, 0.0)));
        waterCol = lerp(waterCol, lagoon, coastWeight * 0.65);
    }
    // Coastal look: the absorption draw attenuates all receivers per channel; this draw adds only the light the
    // column scatters back, jade over the shelf turning navy offshore (owner refs E:/mc2-ref/refs/water).
    if (shorelineLook == 1 && wv == 5) {
        float cd = waterColourDepth(WorldPos.xy, tintThick);
        waterCol = lerp(kSeaShelf, kSeaDeep, smoothstep(2.0, 45.0, cd))   // depth only darkens it, smoothly
                 * (1.0 - exp(-kClearWaterK * cd * (1.0 + 1.0 / max(vdir.z, 0.25))))
                 * (1.0 - 0.4 * coastNight);
        if (atoll) {
            float2 shallow = atShallow(WorldPos.xy, place, enclosed, ws_shelf_depth(waterSoftDepth(WorldPos.xy), tintThick));
            waterCol = lerp(kSeaDeep, lerp(AT_SHALLOW, AT_PALE, shallow.y), shallow.x)
                     * (1.0 - exp(-AT_K * cd * (1.0 + 1.0 / max(vdir.z, 0.25))));
            waterCol *= 1.0 - 0.4 * coastNight;
        }
    } else
    if (shorelineLook == 1)
        waterCol = lerp(float3(0.03, 0.26, 0.24), float3(0.008, 0.075, 0.17), smoothstep(16.0, 90.0, tintThick))
                 * (1.0 - exp(-float3(0.07, 0.022, 0.024) * tintThick * (1.0 + 1.0 / max(vdir.z, 0.25))))
                 * (1.0 - 0.4 * coastNight);
    if (shorelineLook == 1) waterCol = lerp(waterCol, dot(waterCol, float3(0.2126, 0.7152, 0.0722)) * float3(0.6, 0.9, 1.4), 0.6 * coastNight);
    waterCol *= 1.0 - 0.32 * riverBank * riverBank * (riverLook > 1.5 && riverLook < 2.5 ? 0.7 : 1.0);   // 1093: the damp dark edge of a river bank
    if (wvB && shorelineLook == 1 && kLowWater == 0) {   // B: large-scale body colour / in-scatter drift (2-4 km patches), a slight navy-teal hue shift
        float vm = 0.75 * (2.0 * vnoise(WorldPos.xy / 3000.0 + float2(5.3, 8.9)) - 1.0) + 0.25 * (2.0 * vnoise(WorldPos.xy / 1100.0 + float2(17.1, 2.3)) - 1.0);
        waterCol *= float3(1.0 - 0.08 * vm, 1.0 + 0.14 * vm, 1.0 + 0.22 * vm);
    }

    float shoreBlend = max(alphaDepth, 1.0);
    float shore = smoothstep(-shoreBlend * 0.5, shoreBlend, WaterThickness);
    // WATER-SHORE-EDGE-1 / WATER-SHORE-MASK-1: shared with the GL FS.
    if (hasField || hasVisual) {
        // Retain the authored softness. Only coarse terrain needs the field's edge;
        // a static height-field edge disagrees with stitched/morphed visual patches.
        float edgeAA = hasVisual ? 1.0 : smoothstep(0.0, max(3.0 * fieldThickFw, 1e-3), fieldThick);
        shore = edgeAA * lerp(0.55, 1.0, smoothstep(0.0, max(F.f4.w, 0.5), softnessThick));
    } else {
        shore = wse_shoreFeather(shore, int(F.f4.x + 0.5), int(F.f4.y + 0.5), int(F.f4.z + 0.5),
                                 u_shoreHeightTex, u_shoreMask, F.f5, F.f6, F.f4.w,
                                 WorldPos.xy, F.f7.x);
    }
    if (kWaterDbgPass != 1 && shore <= 0.0) discard;
    if (debugMode == 6) { FragColor = float4(0.0); GBuffer1 = float4(0.0); return; }
    if (kWaterDbgPass == 1 || kWaterDbgPass == 2) {
        FragColor = float4(1.0, 0.0, 1.0, 1.0); GBuffer1 = float4(0.0); return;
    }
    if (kReflectionCoverage != 0) { FragColor = float4(1.0); GBuffer1 = float4(0.0); return; }
    // Option A: material-local response. Shore coverage/bands and reflection tracing stay independent.
    if (wv < 3) reactive = (kLowWater != 0 || debugMode == 3 || F.debug.y > 0.5 || waveLOD <= 0.0) ? float3(0.0) : reactiveWater(WorldPos.xy, reactivePixelWidth, riverFlow, riverAmt, time * 0.6) * waveLOD;

    // Night: the scattered light, sky ambient floor, glint, sky tint and reflected sky take the mission's night
    // dim (f3.z, 0 by day), so open water reads as dark as the ground around it instead of daylight teal.
    float nightSky = 1.0 - clamp((0.6 * uEnv.nightState.z), 0.0, 1.0);
    float3  vertexLightRGB = Color.bgra.rgb * nightSky;
    float3  col = incidentLight(waterCol * SKY_AMBIENT * 0.5 * nightSky,
                       waterCol * max(vertexLightRGB, float3(SKY_AMBIENT * nightSky)), float3(1), 1.0);
    // No crest or glint brightening: highlights come only from the sun/lamp specular on the perturbed normal.
    if (wvB && shorelineLook == 1 && kLowWater == 0 && debugMode != 3) {
        // B: the scatter takes a normal response so the fine trains read off the glint: facets toward the sky light brighter, away darker,
        // plus a continuous crest lift and the shoreward crest's shading. Same footprint fade as the trains.
        float2 skyDir2 = normalize(uEnv.sunDirLive.xy * 0.5 + float2(1e-4, 0.0));
        float lean = clamp(-2.5 * dot(waveSlope, skyDir2), -0.18, 0.18);
        float occl = 0.85 + 0.15 * pow(waveN.z, 4.0);
        float lift = 0.06 * saturate(rippleCrest) + 0.07 * shoreCrest;
        col *= (1.0 + hfKeep * lean) * lerp(1.0, occl, hfKeep) * (1.0 + hfKeep * lift * 3.0);
        col += waterCol * max(vertexLightRGB, float3(SKY_AMBIENT * nightSky)) * (hfKeep * lift);
    }
    if (wv == 5) {   // the ripples show as small soft light and dark flanks, no crest lines
        float2 skySide = normalize(uEnv.sunDirLive.xy + float2(1e-4, 0.0));
        col *= 1.0 + (atoll ? clamp(-0.8 * dot(wind.slope, skySide), -0.2, 0.2) : clamp(-2.6 * dot(waveSlope - swell.slope, skySide), -0.22, 0.22));
    }
    //PORT-END:waterBaseColor
    // A shallow wash rolls toward the coast and recedes in the SAME water draw.
    // Coverage and depth stay owned by the existing shore field: no new surface to z-fight.
    float shoreRipple = 0.0;
    if (kLowWater == 0 && F.f3.w > 0.5 && shorelineLook == 0 && wv < 3) {   // 3/4: no phase from shoreDistance
        float coastPhase = dot(WorldPos.xy, float2(0.003, 0.002));
        shoreRipple = sin(shoreDistance * 0.18 + time * 1.8 + coastPhase) * 0.045;
    }
    // A flat shelf has no real coast: the slope floor would place the wash contour at a fixed
    // depth far offshore, tracing seabed relief. Fade the wash out where the true slope is below the floor.
    float shelfFade = smoothstep(0.04, 0.08, length(shoreGrad));
    float nearShore = (1.0 - smoothstep(36.0, 100.0, shoreDistance)) * shelfFade;
    float foamMix = 0.0;
    float3  swashFoamCol = float3(0.82, 0.88, 0.83);
    if (kLowWater == 0 && shorelineLook > 0 && wv != 5) {   // value 5 has no outline along the waterline: its only foam is what a wave made (surfFoam)
        float2 beachward = -shoreGrad / max(length(shoreGrad), 1e-4);
        float2 q = WorldPos.xy / 155.0 - beachward * time * 0.035;
        // Derivatives stay uniform; open water needs neither texture fetches nor foam evaluation.
        float2 foamDx = ddx(q), foamDy = ddy(q);
        if (coastWeight > 0.0) {
            // A thin swash fades out from the field's waterline. Animate its reach while keeping water coverage continuous.
            float distanceToEdge = max((hasField || hasVisual) ? fieldThick : WaterThickness, 0.0) / shoreSlope;
            float phase = wv >= 3 ? surf.x : 0.84 * time + dot(WorldPos.xy, float2(0.003, 0.002));
            float reach = 6.0 + 2.0 * sin(phase) * (wv >= 3 ? lerp(0.4, 1.0, surfExpo) : 1.0);
            float filteredReach = reach + foamAA;
            // The smoothstep averages one half across its width. Preserve integrated opacity as that width grows.
            float foamMean = 0.24 * reach / filteredReach;
            float lip = 1.0 - smoothstep(0.0, filteredReach, distanceToEdge);
            foamMix = lerp(0.0, 2.0 * foamMean, lip) * coastWeight;
            if (wv >= 3 && shorelineLook == 1 && coastNight < 0.5) {
                // WATER-MOTION-S1: run-up, foam lip and back-wash from the swell's own phase: fast up (a quarter cycle), slow down. Distance only
                // shapes the narrow envelope; the texture breaks the lip up and it stays thin.
                float s01 = frac(surf.x / 6.2831853);
                float front01 = smoothstep(0.0, 0.25, s01) * (1.0 - smoothstep(0.25, 1.0, s01));
                // Zero at both ends of the cycle, so width and opacity are continuous across the phase wrap (the front sits at 4 wu there).
                float runUp = smoothstep(0.0, 0.08, s01) * (1.0 - smoothstep(0.2, 0.3, s01));
                float w = lerp(1.2, 3.0, runUp) + foamAA;
                float band = 1.0 - smoothstep(0.0, w, abs(shoreDistance - (4.0 + 28.0 * front01)));
                float lipTex = u_shoreFoam.SampleGrad(frac(q * 2.3), foamDx * 2.3, foamDy * 2.3).r;
                foamMix = max(foamMix, band * lerp(0.25, 1.0, smoothstep(0.35, 0.7, lipTex)) * lerp(0.10, 0.30, runUp) * coastWeight * surfExpo);
            } else if (wv != 0 && shorelineLook == 1 && coastNight < 0.5) {
                // B/C: run-up and back-wash. A foam lip travels 18 +- 14 wu in and out of the shallows (period 4.3 s, phase varies along
                // the coast); it is bright and wide on the run-up and thin on the retreat.
                float sp = time * 1.45 + dot(WorldPos.xy, float2(0.003, 0.002)) + 2.5 * vnoise(WorldPos.xy / 450.0);
                float front = 18.0 + 14.0 * sin(sp);
                float runUp = saturate(cos(sp));
                float w = lerp(2.5, 7.0, runUp) + foamAA;
                float band = 1.0 - smoothstep(0.0, w, abs(shoreDistance - front));
                foamMix = max(foamMix, band * lerp(0.12, 0.42, runUp) * coastWeight);
            }
        }
        if (shorelineLook == 1 && rippleCrest > 0.65 && coastNight < 0.5) {   // tiny scattered whitecaps where the ripple crests pile up
            float cap = u_shoreFoam.SampleGrad(frac(q * 3.1), foamDx * 3.1, foamDy * 3.1).r;
            foamMix = max(foamMix, 0.5 * smoothstep(0.8, 1.0, rippleCrest) * (1.0 - smoothstep(1.0, 3.0, footprint)) * smoothstep(0.55, 0.8, cap)
                                 * smoothstep(0.55, 0.75, vnoise(WorldPos.xy / 900.0)) * (1.0 - coastWeight));
        }
    }
    if (wv == 5) foamMix = max(foamMix, surfFoam);
    float3 foamLight = max(vertexLightRGB, float3(SKY_AMBIENT * nightSky));
    col *= 1.0 + shoreRipple * nearShore;
    if (shorelineLook == 0) col = lerp(col, swashFoamCol * foamLight, foamMix);
    col = lerp(col, float3(0.83, 0.91, 0.84) * foamLight, reactive.z);   // Kelvin wake foam colour (glsl-studies 07)
    // Static shadow on the light the surface scatters and glints (the reflected sky is untouched), with the receivers' 0.4 floor.
    // sunVis carries the same shadows (no floor) to the sun specular.
    float sunVis = 1.0;
    if (F.f7.z > 0.5) {
        float2 maskUv = float2(WorldPos.x + F.f7.w, F.f7.w - WorldPos.y) / max(F.f7.y, 1.0);
        if (all(maskUv >= float2(0.0)) && all(maskUv <= float2(1.0)))
        {
            float staticLit = u_staticMask.Sample(maskUv).r;
            col *= lerp(sunShadowFloor(0.4), 1.0, staticLit);
            sunVis *= staticLit;
        }
    }
    // WATER-VISUAL-FIRST-SLICE sky tint (strength 0 default -> mix returns col; GL line 328).
    // Beyond the ripple fade distance a mover shadow is sub-pixel on water: skip the blocker search + PCF there.
    // Far water: a mover shadow under a pixel or two wide changes nothing visible, so past kFarMoverLo the blocker search, PCF and the
    // RT sun/mover rays fade out by pixel width and are skipped once fully faded.
    const float moverW = (farBits & 1) != 0 ? 1.0 - smoothstep(kFarMoverLo, kFarMoverHi, pxW) : 1.0;
    if (kLowWater == 0 && debugMode != 4 && waveLOD > 0.0 && moverW > 0.0) {
        float moverLit = moverVisibility(WorldPos,float3(0.0,0.0,1.0));
#ifdef MC2_RT_SUN_SHADOWS
        moverLit = min(moverLit, waterRtSunVisibility(WorldPos));   // mechs are RT-only
#endif
        moverLit = lerp(1.0, moverLit, moverW);
        col *= lerp(moverShadowFloor(0.4),1.0,moverLit);
        sunVis *= moverLit;
    }
    col = lerp(col, F.f9.xyz * nightSky, clamp(F.f8.w, 0.0, 1.0));
    float reflAmount = 0.0;
    // The atoll sea: sky = the bright patch of sky this pixel mirrors.
    float sky = 0.0;
    if (atoll) sky = atSky(WorldPos.xy, time, 260.0 * waveSlope);

    // ---- RUNG-6.5 WATER-REFLECTION PORT (WATER-SKY-REFLECTION-1 + WATER-HDRI-REFL-1) ----
    // Sky setup and Fresnel retain the GL material math; spatial geometry is
    // coverage-blended over the sky before the Fresnel mix below.
    // Gate parity: u_waterReflStrength is fed from gos_GetWaterReflStrength()
    // (MC2_WATER_REFLECTION=0 -> 0.0 -> block skipped, same as GL).
    if (u_waterReflStrength > 0.0) {
        float3  skyReflCol = col;
        float3  reflectCol = col;
        float reflMix    = 0.0;
        //PORT-BEGIN:waterReflSetup
        // WATER-WAVES-GLINT: the sky and geometry reflections follow the wave normal (trains + fine ripples);
        // the actor ripple/wake slope (reactive.xy) rides on top of it.
        float3  waveNormal = wv >= 3 ? waveN : normalize(waveN + float3(reactive.xy, 0.0));   // 3/4: the wake is already in waveN, with the right sign
        float3  rdir       = reflect(-vdir, waveNormal);           // MC2 Z-up
        float3  skyDir     = float3(rdir.x, rdir.z, -rdir.y);
        if (debugMode != 2 && u_waterHdriLod >= 0.0) {
            skyReflCol = waterEvalHdri(rdir);   // rdir in MC2 Z-up, skyYaw applied inside
        } else {
            skyReflCol = clamp(waterEvalSkySh(skyDir) * (1.0 / 3.14159265), 0.0, 2.0);
        }
        // WATER-GRAZE-REFL-1: bias toward the authored sky/horizon tint at grazing angles.
        float grazeW = pow(saturate(1.0 - vdir.z), GRAZE_SKY_EXP);
        skyReflCol = lerp(skyReflCol, F.f9.xyz, GRAZE_SKY_PULL * grazeW) * nightSky;
        skyReflCol *= 1.0 + NEAR_SKY_LIFT * nearGloss;   // WATER-GLOSS-NEAR: nearGloss is 0 at night
        if (wvB) skyReflCol *= 1.0 + 0.12 * slick;   // B: slicks mirror a brighter sky
        // Night: the pale horizon haze mirrored in grazing ripple facets read as white dashes; the moonlit sky reflects dim.
        if (wv == 5) skyReflCol = lerp(skyReflCol, F.f9.xyz * nightSky, 0.8 * grazeW) * (1.0 - 0.6 * coastNight);   // the far sea takes the colour of the sky above the horizon, no blue band
        else if (shorelineLook == 1) skyReflCol *= float3(0.80, 0.95, 1.03) * (1.0 - 0.6 * coastNight);   // coastal: deep water reads blue, not grey (owner refs)
        if (atoll) skyReflCol *= float3(0.86, 0.99, 1.04);   // the grey sky of the map, a little cooler
        reflectCol = skyReflCol;   // default reflection = sky (fallback/base)
        //PORT-END:waterReflSetup
        float4 geometry=float4(0);
        float reflLeg = 0.0;   // water->hit distance (wu) for the reflected-leg haze
        if (debugMode != 1 && F.DEEP_COLOR.w < -0.5) {
            geometry = bakedReflection(WorldPos, rdir);
            geometry.rgb *= float3(F.bake.zw, F.SHALLOW_COLOR.w);
            reflLeg = gReflHit;
        } else if (F.DEEP_COLOR.w > 0.5) {
            float2 reflectionUV=fragCoord.xy/u_waterScreenSize;
            float2 lookupShift = (wv >= 3 ? float2(0.0) : reactive.xy*0.015);
            bool clamped = false;
            if (all(reflectionUV > float2(0)) && all(reflectionUV < float2(1))) {
                float2 imageSize = float2(texSize2D(u_waterReflection));
                // Measure the mirror texel in screen UV before adding the rim.
                float2 halfTexel = 0.5 / ceil(u_waterScreenSize / float(WP_LIVE_DIVISOR));
                if (wv >= 3) {
                    // The reflected scene shifts against the slope: a world shift of the hit point, projected to screen pixels (so it scales with
                    // resolution), faded where the swell is sub-pixel, capped, and held inside the drawn rim by planarLookupUV.
                    float2 hitShift = -waveSlope * 6.0;
                    float2 pxOff = float2(shoreDy.y * hitShift.x - shoreDy.x * hitShift.y, -shoreDx.y * hitShift.x + shoreDx.x * hitShift.y)
                                 / (abs(shoreDet) > 1e-6 ? shoreDet : 1e-6);
                    pxOff *= 1.0 - smoothstep(20.0, 80.0, pxW);
                    float po = length(pxOff);
                    pxOff *= min(1.0, 0.03 * u_waterScreenSize.y / max(po, 1e-3));
                    lookupShift += pxOff / u_waterScreenSize;
                }
                if (wv == 5) {
                    // The ripple under this pixel moves the whole bell, so it cannot hide gaps between taps on a still surface.
                    static const float kBell[4] = { 0.17, 0.15, 0.11, 0.07 };
                    float2 rip = float2(waveSlope.x, 2.2 * waveSlope.y) * (atoll ? 0.08 : 0.16);
                    // At two mirror texels per step even a one-row ledge gives eight peaks. Adjacent rows make the bilinear taps
                    // overlap on lakes, rivers and Low. Keep the sea's spread tied to the whole wave field, independent of pixel LOD.
                    float calmSmear = min(0.0125, 2.0 * halfTexel.y);
                    float rippleMove = 2.2 * (atoll ? 0.08 : 0.16) * sqrt(max(wind.seen + wind.lost, 0.0));   // RMS vertical shift of the picture
                    float seaSmear = kLowWater != 0 ? 0.0 : openSea * smoothstep(0.2, 0.4, rippleMove / 0.0125);
                    float smear = lerp(calmSmear, 0.0125, seaSmear);
                    // Hit shift plus ripple stay inside the reach less the outer tap, so the smear keeps its shape at any wave.
                    float2 shiftReach = float2(WP_REACH_X, WP_REACH_Y - 3.5 * 0.0125);
                    float2 shift = clamp(lookupShift + rip, -shiftReach, shiftReach);
                    clamped = any(shift != lookupShift + rip);
                    geometry = float4(0.0);
                    // Open sea: a mirror level whose texel is as wide as the tap distance, so the eight taps join into one ramp.
                    const float tapLod = seaSmear * wp_tap_lod(smear, int(u_waterScreenSize.y));
                    [unroll] for (int tap = 0; tap < 8; ++tap) {
                        float at = float(tap) - 3.5, w = kBell[int(abs(at))];
                        geometry += w * u_waterReflection.SampleLevel(planarLookupUV(reflectionUV, shift + float2(0.0, smear * at), u_waterScreenSize, imageSize), tapLod);
                    }
                } else {
                    clamped = any(abs(lookupShift) > float2(WP_REACH_X, WP_REACH_Y));
                    geometry=u_waterReflection.SampleLevel(planarLookupUV(reflectionUV, lookupShift, u_waterScreenSize, imageSize), 0.0);
                }
                // 1083 proof views, drawn as a dither so a row's share of lit pixels is its mean through any tonemap: 8 the mirror's alpha,
                // 9 the alpha of one tap without ripple or shift, 10 the pixels the reach clamp moves.
                if (debugMode >= 8 && debugMode <= 10) {
                    float v = debugMode == 8 ? geometry.a : debugMode == 10 ? (clamped ? 1.0 : 0.0)
                            : u_waterReflection.SampleLevel(planarLookupUV(reflectionUV, float2(0.0), u_waterScreenSize, imageSize), 0.0).a;
                    float dither = frac(52.9829189 * frac(dot(fragCoord.xy, float2(0.06711056, 0.00583715))));
                    FragColor = float4(float3(v > dither ? 1.0 : 0.0), 1.0); GBuffer1 = float4(0.0); return;
                }
                reflLeg = length(WorldPos - F.f0.yzw);   // planar High: no hit distance in the half-res image; proxy = the water point's own eye distance (ESTIMATE)
            }
        }
        // LOOK-FOG-REFL-1: haze the reflected geometry over the water->hit leg only; the post pass hazes eye->water, so the sum is the full path.
        if (F.hazeHorizon.z > 0.5 && geometry.a > 0.0 && reflLeg > 0.0) {
            float3  eyeToWater = WorldPos - F.f0.yzw;
            float d1 = length(eyeToWater);
            float4  hz = mc2ReflectionLegHaze(F.hazeColor.rgb, F.hazeColor.w, F.hazeRange.x, F.hazeRange.y, int(F.hazeRange.z + 0.5),
                                            F.hazeRange.w > 0.5 ? 1 : 0, F.hazeHorizon.x, F.hazeHorizon.y,
                                            F.hazeAtmoParams, F.hazeAtmoSun, F.hazeAtmoColor,
                                            d1, -eyeToWater.z / max(d1, 1e-3), reflLeg, rdir.z, WorldPos, WorldPos + rdir * reflLeg);
            geometry.rgb = lerp(geometry.rgb, hz.rgb, hz.a);
        }
        //PORT-BEGIN:waterReflMix
        float fres = REFL_F0 + (1.0 - REFL_F0) * pow(saturate(1.0 - dot(waveN, vdir)), 5.0);
        if (shorelineLook == 1) {   // coastal look: exact unpolarised air-to-water Fresnel (IOR 1.333)
            float ci = clamp(dot(waveN, vdir), 0.0, 1.0), ct = sqrt(1.0 - (1.0 - ci * ci) / 1.776889);
            float rs = (ci - 1.333 * ct) / (ci + 1.333 * ct), rp = (1.333 * ci - ct) / (1.333 * ci + ct);
            fres = 0.5 * (rs * rs + rp * rp);
        }
        if (wv == 5) fres = REFL_F0 + 0.45 * pow(1.0 - saturate(dot(waveN, vdir)), 3.4);   // mean Fresnel of a wind-rippled sea (Bruneton 2010, slope variance 0.02): never a mirror
        float patchMix = 0.0;
        if (atoll) {
            // Every facet of the ripples and the swell mirrors another piece of sky: one that leans away from the eye is bright, one that leans toward it lets
            // one look down into the water. exp() of a slope with this variance has the mean 1, so the brightness stays when ripples get too fine to see.
            float facet = 5.0 * dot(waveSlope - 0.6 * swell.slope, normalize(vdir.xy + float2(1e-4, 0.0))), torn = exp(clamp(facet, -1.6, 1.1) - 12.50 * wind.seen);
            fres = (REFL_F0 + 0.45 * pow(1.0 - saturate(vdir.z), 3.4)) * torn;
            patchMix = sky * 0.055 * (0.6 + 0.9 * pow(1.0 - saturate(vdir.z), 2.0)) * torn * (1.0 - 0.7 * coastNight);
        }
        if (wv != 5) fres = max(fres, NEAR_REFL_FLOOR * nearGloss);   // WATER-GLOSS-NEAR
        if (wv == 2) fres = max(fres, 0.2 * nearGloss);   // C: wider near reflection floor   // WATER-GLOSS-NEAR
        // WATER-GRAZE-REFL-1: grazing fragments keep full reflection at distance.
        reflMix = clamp((fres + patchMix) * u_waterReflStrength * (wv == 5 ? 1.0 : max(waveLOD, fres)), 0.0, REFL_MAX);
        // Ripple LOD fades only the legacy sky treatment. Geometry retains
        // Schlick reflectance at distance; coverage fades smoothly to that sky.
        float geometryMix=clamp(fres*u_waterReflStrength,0.0,REFL_MAX);
        float totalMix=lerp(reflMix,geometryMix,geometry.a);
        col=col*(1.0-totalMix)+reflectCol*(reflMix*(1.0-geometry.a))+geometry.rgb*geometryMix;
        reflAmount=totalMix;
        //PORT-END:waterReflMix
    }
    // WATER-WAVES-GLINT: sun (moon at night, half strength) specular on the wave normal, after the reflection mix so
    // the glints sit on top of the reflected sky. The sun altitude takes the shadow clamp (mc2_10 authors a horizon sun),
    // and the radiance is the vertex sun light, so sunset tints the glitter path and shadows remove it.
    {
        float glintScale = GLINT_GAIN / 0.30;
        float3  Ls = uEnv.sunDirLive.xyz;
        Ls = normalize(float3(Ls.xy, max(Ls.z, max(uT.shadowMinSunSin, 0.05))));
        // The vertex light saturates at white, so the sun keys' colour never reached it: sunRelight (live/authored sun colour, 1 without keys) tints the glint.
        float3  sunRad = Color.bgra.rgb * uEnv.sunRelight.rgb * uEnv.sceneLight.x * (1.0 - 0.5 * clamp((0.6 * uEnv.nightState.z) / 0.6, 0.0, 1.0));
        if (F.debug.w > 0.0) {
            // waterGlintWarm: blend toward the flat-light chroma instead of adding white onto a blue body (additive glint clips all channels).
            float sg = SUN_SPEC_GAIN * glintScale * sunVis * waterGgxSpec(waveN, vdir, Ls, specAlpha2);
            float3 f3 = float3(uT.missionFlatR, uT.missionFlatG, uT.missionFlatB);
            col = lerp(col, f3 / max(max(f3.r, max(f3.g, f3.b)), 1e-3) * 0.95, 1.0 - exp(-F.debug.w * sg));
        } else if (atoll) {
            // The broad glint of a sun behind thin cloud, in the space of slopes (Cox and Munk 1954): grain from the ripples, soft parallel ridges from the
            // swell, which shows here and hardly at all elsewhere. Ripples too fine for the pixel widen the lobe and lower its peak: the same light, no flicker.
            float3 h = normalize(vdir + Ls); float2 off = h.xy / max(h.z, 0.1) + waveSlope + 0.9 * swell.slope;
            float core = 0.0095, wide = core * lerp(1.7, 1.0, smoothstep(0.3, 1.8, footprint)) + wind.lost;   // close up it is softer
            float glint = 0.18 * (core + wind.lost + wind.seen) / wide * exp(1.0 - sqrt(1.0 + 2.5 * dot(off, off) / wide));   // pointed, not flat on top: grain, no creases
            col += min(sunRad * float3(0.90, 1.0, 1.02) * (glintScale * sunVis * lerp(0.55, 1.0, sky) * glint), float3(lerp(0.5, 0.2, coastNight)));
        } else if (wv == 5) {
            // One wide soft lobe: a sheen under the sun, no separate white points.
            col += min(sunRad * (0.55 * SUN_SPEC_GAIN * glintScale * sunVis * waterGgxSpec(waveN, vdir, Ls, specAlpha2 + 0.03)), float3(lerp(0.5, 0.2, coastNight)));
        } else
        col += min(sunRad * (SUN_SPEC_GAIN * glintScale * sunVis * waterGgxSpec(waveN, vdir, Ls, specAlpha2)), float3(shorelineLook == 1 ? lerp(1.6, 0.4, coastNight) : 4.0));
        // The lamp specular and the flat pool term come from one light walk (waterPoolLights), added right after the sun glint.
        if (uT.numPoolLights > 0) {
            float3 lampSpec;
            float3 poolTerm = waterPoolLights(WorldPos, waveN, vdir, specAlpha2, lampSpec);
            col += min(lampSpec * (LAMP_SPEC_GAIN * glintScale), float3(shorelineLook == 1 ? 0.25 : 4.0));   // coastal: no lamp flecks on the fine ripples
            col += poolTerm * waterCol;   // the water body scatters lamp light with its own colour; at full strength a night lake read as a white sheet
        }
    }

    // (The local pools cross the shoreline too: they were added after the sky reflection above, so the reflected sky
    // cannot erase lamps, and fog/shore alpha below still attenuate them.)
    // Scene debug views: the water shows as a plain surface over its coverage (lit grey / white, its colour, or its normal).
    if (dvMode() != 0) {
        float3 dvRgb;
        if (!dvUnlit(waterCol, waveN, dvRgb))
            dvRgb = dvAlbedo(waterCol) * (uEnv.ambLive.rgb + uEnv.sunLive.rgb * max(dot(waveN, normalize(uEnv.sunDirLive.xyz)), 0.0));
        FragColor = float4(dvRgb * shore, shore);
        GBuffer1 = float4(0.5, 0.5, 1.0, 0.875); return;
    }
    if (kWaterDbgPass == 3) {
        FragColor = float4(float3(dot(col, float3(0.2126, 0.7152, 0.0722))), 1.0);
        GBuffer1 = float4(0.5, 0.5, 1.0, 0.875); return;
    }
    if (shorelineLook == 1) {
        // Coastal look: col is premultiplied radiance (in-scatter + reflection + glints) over the absorbed scene; only
        // the reflected share hides it. Foam covers both; fog scales the added light by its own coverage.
        float foamA = clamp(foamMix, 0.0, 1.0) * shore * (1.0 - 0.65 * coastNight);
        if (wv == 5 && inSurf) foamA = ssSeaShare(clamp(foamMix, 0.0, 1.0) * (1.0 - 0.65 * coastNight), tintThick);   // full right up to the sand's own foam
        if (wv == 5) shore *= smoothstep(0.0, 1.6, tintThick);   // the thin edge has no skin of its own: it ends in the wet sand
        float wa = shore * reflAmount * (1.0 - foamA) + foamA;
        if (wv == 5) wa = max(wa, 0.55 * rockVeil * shore);   // a drowned stone is dark, not a glowing copy of the dry one
        // Foam covers the prelit seabed: match its mission lighting at night.
        // Leave the daytime arithmetic unchanged.
        if (coastNight > 0.0) foamLight *= uEnv.sceneLight.x * uEnv.sceneLight.yzw;
        float3 premul = (col * shore * (1.0 - foamA) + lerp(swashFoamCol, float3(0.62, 0.66, 0.70), coastNight) * foamLight * foamA);
        if (F.f8.x != 0.0 && F.f8.z > 0.0) {
            float hz = clamp(edgeHazeAmount(WorldPos.xy, F.f8.z) * F.f8.y, 0.0, 1.0);
            premul *= 1.0 - hz; wa *= 1.0 - hz;
        }
        FragColor = float4(premul, wa);
        GBuffer1 = float4(0.5, 0.5, 1.0, 0.875);
        return;
    }
    // The shared opaque fog pass attenuates water and its local radiance.

    // WATER-SHALLOW-1: opacity follows the water column (shaders/include/water_shallow.hglsl); deep water is unchanged.
    float waterA = shore * WATER_MAX_ALPHA * ws_column_veil(tintThick);
    if (shorelineLook > 0) {
        // Clear shallows reveal the terrain through the existing premultiplied composite.
        float clearVeil = lerp(0.10, 0.80, smoothstep(0.0, 24.0, max(shoreDepth, 0.0)));
        float pulse = 1.0 - smoothstep(swashFront, swashFront + F.swash.w, shoreDistance);
        clearVeil *= lerp(1.0, 0.78, pulse);
        waterA = lerp(waterA, shore * WATER_MAX_ALPHA * clearVeil, coastWeight);
        // Surface foam covers reflection and remains visible where the water column is clear.
        float foamA = foamMix * shore;
        col = (col * waterA * (1.0 - foamA) + swashFoamCol * foamLight * foamA)
            / max(waterA * (1.0 - foamA) + foamA, 1e-5);
        waterA = waterA * (1.0 - foamA) + foamA;
    }
    // WATER-EDGE-FEATHER-1 (default ON in GL): tint + dissolve the map-edge rim.
    if (F.f8.x != 0.0 && F.f8.z > 0.0) {
        float h = clamp(edgeHazeAmount(WorldPos.xy, F.f8.z) * F.f8.y, 0.0, 1.0);
        col    = lerp(col, EDGE_HAZE_SKY, h);
        waterA *= (1.0 - h);
    }
    // COMPOSITE-STAGE PARITY: emit PREMULTIPLIED alpha (col*a, a) into the transparent
    // water-only target (pipeline blend ONE / ONE_MINUS_SRC_ALPHA). GL then premult-over-
    // composites onto MainColor (GL_ONE / GL_ONE_MINUS_SRC_ALPHA) == GL's native one-stage
    // col*a + bg*(1-a) blend, bit-exact. (Straight-alpha two-stage double-applied alpha.)
    FragColor = float4(col * waterA, waterA);
    // Water class: still > 0.75 (shadow-handled, terrain-class for screen shadow / shoreline / decals) but distinct,
    // so the motion pass can mark water in the reactive mask. Only A is written (pipeline mask), rgb stays.
    GBuffer1 = float4(0.5, 0.5, 1.0, 0.875);
}

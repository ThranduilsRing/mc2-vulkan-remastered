// One texture grid per 20-cell terrain LOD chunk. Shared boundary samples
// let each chunk filter independently as its neighbours become available.
const uint kTerrainSunIntervals = 1024u;
const uint kTerrainSunSide = kTerrainSunIntervals + 1u;
const float kTerrainSunChunkWorld = 20.0 * 128.0;
const float kTerrainSunTexelWorld = kTerrainSunChunkWorld / float(kTerrainSunIntervals);   // 2.5 wu
const uint kTerrainSunHeader = 7u; // half-map, chunk side, sun.xyzw, max texel pixels (the footprint rule's tunable)
#ifdef MC2_RT_SUN_BAKE
#define TERRAIN_SUN_ACCESS
#else
#define TERRAIN_SUN_ACCESS readonly
#endif
#ifdef TERRAIN_OVERLAY_RECEIVER
// Preserve the runtime descriptor length even on the Slang ray-query bridge.
[[vk::binding(13, 2)]] StructuredBuffer<uint> terrainSun;
#else
layout(std430, set=MC2_SUN_TLAS_SET, binding=13) TERRAIN_SUN_ACCESS buffer TerrainSunCache {
    uint terrainSun[];
};
#endif

// Layout after the header: one ready flag per chunk, then one 32-bit CELL WORD per cell of every chunk, then one chunk of raw samples
// (the bake's scratch: only the chunk being baked uses it, the cell pass reduces it to words).
const uint kTerrainSunCells = kTerrainSunIntervals * kTerrainSunIntervals;
uint terrainSunCellBase(uint chunks, uint chunk) {
    return kTerrainSunHeader + chunks + chunk * kTerrainSunCells;
}
uint terrainSunScratchBase(uint chunks) {
    return terrainSunCellBase(chunks, chunks);
}

// Cell word (one load answers the cache): bit 0 the cell may be answered from the cache (its dilated 4x4 samples all lit or all shadowed and
// its heights are representable), bit 1 lit, bits 2..16 the floor and bits 17..31 the ceiling of the cell's corner heights in 1/8 wu above
// kTerrainSunCellHeightBase. Word 0 (a chunk-border cell, a mixed 4x4, a height out of range) traces.
const float kTerrainSunCellHeightBase = -1024.0;
const float kTerrainSunCellHeightStep = 0.125;
uint terrainSunCellWord(bool lit, float heightMin, float heightMax) {
    float lo = floor((heightMin - kTerrainSunCellHeightBase) / kTerrainSunCellHeightStep);
    float hi = ceil((heightMax - kTerrainSunCellHeightBase) / kTerrainSunCellHeightStep);
    if (!(lo >= 0.0 && hi <= 32767.0)) return 0u;
    return 1u | (lit ? 2u : 0u) | (uint(lo) << 2) | (uint(hi) << 17);
}

// The receiver's two pixel vectors on the ground (ddx and ddy of its world position), set beside rtSunPixelWorld; the cache switch keeps the
// one number. Zero (water, a receiver that does not set them) keeps the single-size cutout filter.
vec3 rtSunPixelDx = vec3(0.0);
vec3 rtSunPixelDy = vec3(0.0);
// A sun ray of this pixel met a footprint-filtered cutout candidate (sunCutoutOcclusion).
bool rtSunMetCutout = false;
// Fence-shadow arms (1119) until one wins: 1 the footprint ellipse projected onto the hit triangle with coverage past one texel (A+C with B),
// 2 the ring's ray origins spread over the pixel's ground patch (D), 4 the sun term averaged in the 2x2 quad where a ray met a cutout (E).
#ifndef MC2_RT_SUN_CUTOUT_ARMS
#define MC2_RT_SUN_CUTOUT_ARMS 1
#endif

#ifndef MC2_RT_SUN_BAKE
// Screen footprint switch (owner spec 12-04, relaxed to a tunable 12-09): the cache is read only where one 2.5 wu texel spans at most
// terrainSun[6] screen pixels (the bake's header word, default and MC2_VK_SUN_CACHE_PX in vk_rt_scene.cpp) in the direction that magnifies
// the ground most. Nearer (zoomed in, low-angle close-ups) the receiver traces per pixel.
// World units per screen pixel in the receiver's most magnified direction (rtSunFinestPixelWorld), set by the receiver in uniform control
// flow before it asks for the sun factor. 0 (a receiver that does not set it, or a degenerate footprint) traces per pixel.
float rtSunPixelWorld = 0.0;
// Arm E: the lanes of the 2x2 quad whose rays met a cutout average their sun term; a lane without one keeps its own value and gives none.
// Call in uniform flow, after the branch that asks for the sun factor.
float rtSunCutoutQuadAverage(float v) {
    if ((MC2_RT_SUN_CUTOUT_ARMS & 4) == 0) return v;
    float m = rtSunMetCutout ? 1.0 : 0.0;
    float mx = QuadReadAcrossX(m), my = QuadReadAcrossY(m), md = QuadReadAcrossDiagonal(m);
    float vx = QuadReadAcrossX(v), vy = QuadReadAcrossY(v), vd = QuadReadAcrossDiagonal(v);
    return m > 0.0 ? (v + mx * vx + my * vy + md * vd) / (1.0 + mx + my + md) : v;
}

// The smallest singular value of the 2x2 Jacobian [dx dy] of continuous world.xy per screen pixel: a texel spans 2.5 / sigma_min pixels
// along its most magnified screen direction. Rotation-invariant over the 360 degree azimuth; at a 10 degree elevation the per-axis
// min(|dx|, |dy|) overstates it (one axis is stretched toward the horizon, the other is not the finest direction once the view turns).
// A singular or non-finite Jacobian (edge-on ground, helper-lane garbage) returns 0: traced.
float rtSunFinestPixelWorld(vec2 dx, vec2 dy) {
    float t = dot(dx, dx) + dot(dy, dy);
    float d = abs(dx.x * dy.y - dx.y * dy.x);
    float sMax = sqrt(0.5 * (t + sqrt(max(t * t - 4.0 * d * d, 0.0))));
    float sMin = sMax > 0.0 ? d / sMax : 0.0;
    return (isnan(sMin) || isinf(sMin)) ? 0.0 : sMin;
}
// Which path answered the last terrainSunVisibility call (MC2_SHADOW_DEBUG_MODE 23 path view): 1 cache, 2 traced (footprint), 3 traced
// (edge test or height check), 4 traced (cache not ready).
int rtSunPath = 0;

float terrainSunVisibility(vec3 world, vec4 sun) {
    rtSunPath = 4;
#ifdef TERRAIN_OVERLAY_RECEIVER
    if (bufLength(terrainSun) <= int(kTerrainSunHeader)) return -1.0;
#else
    if (terrainSun.length() <= int(kTerrainSunHeader)) return -1.0;
#endif
    rtSunPath = 2;
    if (rtSunPixelWorld <= 0.0 || kTerrainSunTexelWorld > uintBitsToFloat(terrainSun[6]) * rtSunPixelWorld) return -1.0;
    rtSunPath = 4;
    if (floatBitsToUint(sun) != uvec4(terrainSun[2], terrainSun[3], terrainSun[4], terrainSun[5])) return -1.0;
    uint side = terrainSun[1];
    float halfMap = uintBitsToFloat(terrainSun[0]);
    vec2 p = (vec2(world.x, -world.y) + halfMap) / kTerrainSunChunkWorld;
    if (any(lessThan(p, vec2(0.0))) || any(greaterThanEqual(p, vec2(float(side))))) return -1.0;
    uvec2 chunkXY = uvec2(p);
    uint chunk = chunkXY.x + side * chunkXY.y;
    if (terrainSun[kTerrainSunHeader + chunk] == 0u) return -1.0;
    uvec2 ij = min(uvec2(fract(p) * float(kTerrainSunIntervals)), uvec2(kTerrainSunIntervals - 1u));
    rtSunPath = 3;
    // One load: the bake reduced the cell's dilated 4x4 samples (the corners and every sample of the eight neighbours must agree, all lit or
    // all shadowed; a thin caster whose shadow touches any of them forces the trace) and its corner heights to a cell word. Chunk-border
    // cells have no neighbours: word 0, traced.
    uint cell = terrainSun[terrainSunCellBase(side * side, chunk) + ij.x + ij.y * kTerrainSunIntervals];
    if ((cell & 1u) == 0u) return -1.0;
    // At grazing sun angles a small height error moves the shadow across many texels.
    float heightTolerance = min(4.0, 0.5 * kTerrainSunTexelWorld * sun.z / max(length(sun.xy), 0.001));
    float heightMin = float((cell >> 2) & 0x7FFFu) * kTerrainSunCellHeightStep + kTerrainSunCellHeightBase;
    float heightMax = float(cell >> 17) * kTerrainSunCellHeightStep + kTerrainSunCellHeightBase;
    if (world.z < heightMin - heightTolerance || world.z > heightMax + heightTolerance) return -1.0;
    rtSunPath = 1;
    return (cell & 2u) != 0u ? 1.0 : 0.0;
}
#endif

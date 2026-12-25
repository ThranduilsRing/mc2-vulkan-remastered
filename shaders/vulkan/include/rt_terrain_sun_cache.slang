// One texture grid per 20-cell terrain LOD chunk. Shared boundary samples
// let each chunk filter independently as its neighbours become available.
static const uint kTerrainSunIntervals = 1024u;
static const uint kTerrainSunSide = kTerrainSunIntervals + 1u;
static const float kTerrainSunChunkWorld = 20.0 * 128.0;
static const float kTerrainSunTexelWorld = kTerrainSunChunkWorld / float(kTerrainSunIntervals);   // 2.5 wu
static const uint kTerrainSunHeader = 7u; // half-map, chunk side, sun.xyzw, max texel pixels (the footprint rule's tunable)
#ifdef MC2_RT_SUN_BAKE
[[vk::binding(13, MC2_SUN_TLAS_SET)]] RWStructuredBuffer<uint> terrainSun;
#else
[[vk::binding(13, MC2_SUN_TLAS_SET)]] StructuredBuffer<uint> terrainSun;
#endif

// Layout after the header: one ready flag per chunk, then one 32-bit CELL WORD per cell of every chunk, then one chunk of raw samples
// (the bake's scratch: only the chunk being baked uses it, the cell pass reduces it to words).
static const uint kTerrainSunCells = kTerrainSunIntervals * kTerrainSunIntervals;
uint terrainSunCellBase(uint chunks, uint chunk) {
    return kTerrainSunHeader + chunks + chunk * kTerrainSunCells;
}
uint terrainSunScratchBase(uint chunks) {
    return terrainSunCellBase(chunks, chunks);
}
// FOLIAGE-LAB S (stored tree shadow): after the scratch chunk, one flag word per chunk (1 = the chunk's tree share is stored), then per chunk
// kTerrainSunCells bytes (the share of sun that reaches the cell through the real tree leaves, 0..255), packed four per word along x.
uint terrainSunShareFlagBase(uint chunks) {
    return terrainSunScratchBase(chunks) + (kTerrainSunIntervals + 1u) * (kTerrainSunIntervals + 1u);
}
uint terrainSunShareBase(uint chunks, uint chunk) {
    return terrainSunShareFlagBase(chunks) + chunks + chunk * (kTerrainSunIntervals * kTerrainSunIntervals / 4u);
}
uint terrainSunAccBase(uint chunks) {   // FOLIAGE-LAB S: one chunk of ray sums (u32 per cell), right after the coarse share
    return terrainSunShareBase(chunks, chunks - 1u) + kTerrainSunIntervals * kTerrainSunIntervals / 4u;
}
// The sparse fine store (1.25 wu cells in the 16x16-cell blocks around partly shaded coarse cells): [counter][table: u32 per 8x8-coarse-cell block
// per chunk = slot + 1, 0 = none][pool: 64 words per slot, one byte per cell of the 16x16 block][ray sums: 256 words per slot].
static const uint kTerrainSunBlocks = 128u * 128u;
uint terrainSunSparseBase(uint chunks) { return terrainSunAccBase(chunks) + kTerrainSunIntervals * kTerrainSunIntervals; }
uint terrainSunSparseSlots(uint chunks) { return chunks * 983u; }
uint terrainSunSparseTable(uint chunks) { return terrainSunSparseBase(chunks) + 1u; }
uint terrainSunSparsePool(uint chunks) { return terrainSunSparseTable(chunks) + chunks * kTerrainSunBlocks; }
uint terrainSunSparseSums(uint chunks) { return terrainSunSparsePool(chunks) + terrainSunSparseSlots(chunks) * 64u; }
// FOLIAGE-LAB S: the bake's work lists after the sums: [0] coarse group count, [1..4096] coarse group ids (gy*32+gx), [4097] sparse block count, [4098..] sparse block ids (bx+by*128)
uint terrainSunListBase(uint chunks) { return terrainSunSparseSums(chunks) + terrainSunSparseSlots(chunks) * 256u; }
uint terrainSunFineBase(uint chunks) {   // FOLIAGE-LAB S: the dense fine share patch (lab reference): flag, origin x/y (wu), cell wu, N, then N*N/4 packed words, then N*N sums
    return terrainSunListBase(chunks) + 20482u;
}

// Cell word (one load answers the cache): bit 0 the cell may be answered from the cache (its dilated 4x4 samples all lit or all shadowed and
// its heights are representable), bit 1 lit, bits 2..16 the floor and bits 17..31 the ceiling of the cell's corner heights in 1/8 wu above
// kTerrainSunCellHeightBase. Word 0 (a chunk-border cell, a mixed 4x4, a height out of range) traces.
static const float kTerrainSunCellHeightBase = -1024.0;
static const float kTerrainSunCellHeightStep = 0.125;
uint terrainSunCellWord(bool lit, float heightMin, float heightMax) {
    float lo = floor((heightMin - kTerrainSunCellHeightBase) / kTerrainSunCellHeightStep);
    float hi = ceil((heightMax - kTerrainSunCellHeightBase) / kTerrainSunCellHeightStep);
    if (!(lo >= 0.0 && hi <= 32767.0)) return 0u;
    return 1u | (lit ? 2u : 0u) | (uint(lo) << 2) | (uint(hi) << 17);
}

// The receiver's two pixel vectors on the ground (ddx and ddy of its world position), set beside rtSunPixelWorld; the cache switch keeps the
// one number. Zero (water, a receiver that does not set them, the bake: rtSunVisibilityRing sits outside its guard) keeps the single-size cutout filter.
static float3 rtSunPixelDx = float3(0.0);
static float3 rtSunPixelDy = float3(0.0);

#ifndef MC2_RT_SUN_BAKE
// Screen footprint switch (owner spec 12-04, relaxed to a tunable 12-09): the cache is read only where one 2.5 wu texel spans at most
// terrainSun[6] screen pixels (the bake's header word, default and MC2_VK_SUN_CACHE_PX in vk_rt_scene.cpp) in the direction that magnifies
// the ground most. Nearer (zoomed in, low-angle close-ups) the receiver traces per pixel.
// World units per screen pixel in the receiver's most magnified direction (rtSunFinestPixelWorld), set by the receiver in uniform control
// flow before it asks for the sun factor. 0 (a receiver that does not set it, or a degenerate footprint) traces per pixel.
static float rtSunPixelWorld = 0.0;

// The smallest singular value of the 2x2 Jacobian [dx dy] of continuous world.xy per screen pixel: a texel spans 2.5 / sigma_min pixels
// along its most magnified screen direction. Rotation-invariant over the 360 degree azimuth; at a 10 degree elevation the per-axis
// min(|dx|, |dy|) overstates it (one axis is stretched toward the horizon, the other is not the finest direction once the view turns).
// A singular or non-finite Jacobian (edge-on ground, helper-lane garbage) returns 0: traced.
float rtSunFinestPixelWorld(float2 dx, float2 dy) {
    float t = dot(dx, dx) + dot(dy, dy);
    float d = abs(dx.x * dy.y - dx.y * dy.x);
    float sMax = sqrt(0.5 * (t + sqrt(max(t * t - 4.0 * d * d, 0.0))));
    float sMin = sMax > 0.0 ? d / sMax : 0.0;
    return (isnan(sMin) || isinf(sMin)) ? 0.0 : sMin;
}
// Which path answered the last terrainSunVisibility call (MC2_SHADOW_DEBUG_MODE 23 path view): 1 cache, 2 traced (footprint), 3 traced
// (edge test or height check), 4 traced (cache not ready).
static int rtSunPath = 0;
#ifdef MC2_RT_RAY_CENSUS
// TT-0 tree census (counting builds only): why the last terrainSunVisibility call returned -1. 1 the cache was unusable (footprint, not ready, sun
// mismatch, off the map, chunk not baked), 2 the cell is usable but the point is above its ceiling + tolerance, 3 other (edge cell, below the floor).
static int rtCensusMiss = 0;
#endif

float terrainSunVisibility(float3 world, float4 sun) {
    rtSunPath = 4;
#ifdef MC2_RT_RAY_CENSUS
    rtCensusMiss = 1;
#endif
    if (bufLength(terrainSun) <= int(kTerrainSunHeader)) return -1.0;
    rtSunPath = 2;
    if (rtSunPixelWorld <= 0.0 || kTerrainSunTexelWorld > asfloat(terrainSun[6]) * rtSunPixelWorld) return -1.0;
    rtSunPath = 4;
    if (any(asuint(sun) != uint4(terrainSun[2], terrainSun[3], terrainSun[4], terrainSun[5]))) return -1.0;
    uint side = terrainSun[1];
    float halfMap = asfloat(terrainSun[0]);
    float2 p = (float2(world.x, -world.y) + halfMap) / kTerrainSunChunkWorld;
    if (any(p < float2(0.0)) || any(p >= float2(float(side)))) return -1.0;
    uint2 chunkXY = uint2(p);
    uint chunk = chunkXY.x + side * chunkXY.y;
    if (terrainSun[kTerrainSunHeader + chunk] == 0u) return -1.0;
    uint2 ij = min(uint2(frac(p) * float(kTerrainSunIntervals)), uint2(kTerrainSunIntervals - 1u));
    rtSunPath = 3;
    // One load: the bake reduced the cell's dilated 4x4 samples (the corners and every sample of the eight neighbours must agree, all lit or
    // all shadowed; a thin caster whose shadow touches any of them forces the trace) and its corner heights to a cell word. Chunk-border
    // cells have no neighbours: word 0, traced.
    uint cell = terrainSun[terrainSunCellBase(side * side, chunk) + ij.x + ij.y * kTerrainSunIntervals];
#ifdef MC2_RT_RAY_CENSUS
    rtCensusMiss = 3;
#endif
    if ((cell & 1u) == 0u) return -1.0;
    // At grazing sun angles a small height error moves the shadow across many texels.
    float heightTolerance = min(4.0, 0.5 * kTerrainSunTexelWorld * sun.z / max(length(sun.xy), 0.001));
    float heightMin = float((cell >> 2) & 0x7FFFu) * kTerrainSunCellHeightStep + kTerrainSunCellHeightBase;
    float heightMax = float(cell >> 17) * kTerrainSunCellHeightStep + kTerrainSunCellHeightBase;
#ifdef MC2_RT_RAY_CENSUS
    if (world.z > heightMax + heightTolerance) rtCensusMiss = 2;
#endif
    if (world.z < heightMin - heightTolerance || world.z > heightMax + heightTolerance) return -1.0;
    rtSunPath = 1;
    return (cell & 2u) != 0u ? 1.0 : 0.0;
}
#endif

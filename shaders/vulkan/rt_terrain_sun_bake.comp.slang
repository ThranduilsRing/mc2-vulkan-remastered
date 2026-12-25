#define MC2_SUN_TLAS_SET 0
#define MC2_RT_SUN_BAKE
#define MC2_RT_TREE_STORE   // FOLIAGE-LAB S: pass 2 traces the tree leaves
#include "include/retain_bindings.slang"
#include "include/rt_sun_shadow.slang"

[[vk::binding(14, 0)]] StructuredBuffer<float> heights;
[[vk::binding(15, 0)]] StructuredBuffer<float> heightsFine;
struct BakeChunk {
    float4 sun;
    float halfMap;
    float visualBlend;
    int mapSide;
    int visualSide;
    uint side;
    uint chunk;
    uint firstRow;
    uint pass;   // 0: trace the strip's samples into the scratch chunk; 1: reduce the finished scratch chunk to cell words
};
[[vk::push_constant]] BakeChunk pc;

#define uT pc
#include "terrain/terrain_cliff_surface.slang"
#undef uT

float heightAt(float2 grid, int side, bool fine) {
    float2 p = clamp(grid, float2(0.0), float2(side - 1));
    int2 a = int2(p);
    int2 b = min(a + 1, int2(side - 1));
    int4 ix = int4(a.x, b.x, a.x, b.x) + side * int4(a.y, a.y, b.y, b.y);
    float4 h = fine ? float4(cliffVisualHeight(a), cliffVisualHeight(int2(b.x, a.y)),
                         cliffVisualHeight(int2(a.x, b.y)), cliffVisualHeight(b))
                  : float4(heights[ix.x], heights[ix.y], heights[ix.z], heights[ix.w]);
    float2 f = frac(p);
    // Terrain patch quads are split on the northwest/southeast diagonal.
    return h.x + (h.y - h.x) * max(f.x - f.y, 0.0) + (h.z - h.x) * max(f.y - f.x, 0.0)
               + (h.w - h.x) * min(f.x, f.y);
}

float receiverHeight(float2 p) {
    float h = heightAt(p, pc.mapSide, false);
    if (pc.visualSide <= 1) return h;
    float2 edge = min(p, float2(pc.mapSide - 1) - p);
    float edgeWeight = clamp(0.5 * min(edge.x, edge.y), 0.0, 1.0);
    return lerp(h, heightAt(p * 4.0, pc.visualSide, true), pc.visualBlend * edgeWeight);
}

// A cell's word from the 4x4 samples around it (the cell's corners and the eight neighbours' samples must agree) and its corner heights.
void bakeCell(uint2 ij) {
    uint cells = terrainSunCellBase(pc.side * pc.side, pc.chunk);
    uint scratch = terrainSunScratchBase(pc.side * pc.side);
    uint word = 0u;
    if (all(ij > uint2(0u)) && all(ij < uint2(kTerrainSunIntervals - 1u))) {
        bool lit = true, dark = true;
        float heightMin = 1.0e30, heightMax = -1.0e30;
        for (uint y = ij.y - 1u; y <= ij.y + 2u; ++y)
            for (uint x = ij.x - 1u; x <= ij.x + 2u; ++x) {
                uint packed = terrainSun[scratch + x + y * kTerrainSunSide];
                float2 v = spirv_asm { result : $$float2 = OpExtInst glsl450 UnpackHalf2x16 $packed };
                lit = lit && v.x > 0.999;
                dark = dark && v.x < 0.001;
                if (x >= ij.x && x <= ij.x + 1u && y >= ij.y && y <= ij.y + 1u) {
                    heightMin = min(heightMin, v.y);
                    heightMax = max(heightMax, v.y);
                }
            }
        if (lit || dark) word = terrainSunCellWord(lit, heightMin, heightMax);
    }
    terrainSun[cells + ij.x + ij.y * kTerrainSunIntervals] = word;
}


// FOLIAGE-LAB S: share of the sun at one cell = mean tree-only visibility over K rays. With a sun disc (sunParams bits 8..23) every ray has its own
// direction over the disc AND its own origin over the cell (R2 sequence); without it 16 hard rays from a 4x4 spread (the earlier bake).
float treeCoverage(float2 grid, float cellWu, float3 normal, float3 sun, float span, int k0, int Ktot, int Kcall) {
    float tanR = rtSunRadiusTan();
    bool fine = Kcall > 0;   // the fine patch: Kcall rays of the Ktot, always jittered (a zero radius = all in the sun direction)
    int K = fine ? Kcall : (tanR > 0.0 ? 32 : 16);
    if (!fine && tanR <= 0.0) Ktot = 16;
    float v = 0.0;
    for (int k = 0; k < K; ++k) {
        int kk = k0 + k;
        float2 off;
        float3 d = sun;
        if (tanR > 0.0 || fine) {
            off = (float2(frac(0.5 + float(kk) * 0.7548776662), frac(0.5 + float(kk) * 0.5698402909)) - 0.5) * cellWu;
            d = rtSunDiscDir(sun, tanR, kk, Ktot);
        } else {
            off = (float2(float(k & 3), float(k >> 2)) - 1.5) * (cellWu * 0.25);
        }
        float2 g2 = grid + off / 128.0;
        float3 o = float3((g2 * 128.0 - pc.halfMap) * float2(1.0, -1.0), receiverHeight(g2)) + normal * 0.5;
        float rayEnd = max(512.0, 2.0 * span / max(length(d.xy), 0.01));
        if (d.z > 0.01) rayEnd = min(rayEnd, max(0.5, (sunParams.sunMaxTreeTopZ + 1.0 - o.z) / d.z));
        v += rtSunTreeVisibility(o, d, rayEnd);
    }
    return v / float(K);
}

// FOLIAGE-LAB S, pass 4: the block probe. One thread = one 8x8 cell block (20 wu at 2.5 wu cells): 16 rays (every other cell, own disc direction each).
// Flag 1 = every ray lit, 2 = every ray blocked, 0 = mixed. A block whose eight neighbours carry the same flag is not traced again (pass 2).
void probeBlocks(uint2 b) {
    if (b.x >= 128u || b.y >= 128u) return;
    uint chunks = pc.side * pc.side;
    uint2 chunkXY = uint2(pc.chunk % pc.side, pc.chunk / pc.side);
    float span = 128.0 * float(max(pc.mapSide - 1, 1));
    float3 sun = normalize(pc.sun.xyz);
    int Ktot = rtSunRadiusTan() > 0.0 ? 32 : 16;
    float lo = 1.0, hi = 0.0;
    for (uint p = 0u; p < 16u; ++p) {
        float2 cell = float2(float(b.x * 8u + 1u + 2u * (p & 3u)), float(b.y * 8u + 1u + 2u * (p >> 2u))) + 0.5;
        float2 grid = (float2(chunkXY) + cell / float(kTerrainSunIntervals)) * (kTerrainSunChunkWorld / 128.0);
        float h = receiverHeight(grid);
        float2 dh = float2(receiverHeight(grid + float2(0.125, 0.0)) - receiverHeight(grid - float2(0.125, 0.0)),
                           receiverHeight(grid + float2(0.0, 0.125)) - receiverHeight(grid - float2(0.0, 0.125)));
        float3 normal = normalize(float3(-dh.x, dh.y, 32.0));
        float v = treeCoverage(grid, kTerrainSunTexelWorld, normal, sun, span, int(p) * Ktot / 16, Ktot, 1);
        lo = min(lo, v); hi = max(hi, v);
    }
    terrainSun[terrainSunAccBase(chunks) + kTerrainSunIntervals * kTerrainSunIntervals + b.x + b.y * 128u] = lo > 0.999 ? 1u : (hi < 0.001 ? 2u : 0u);
}

// FOLIAGE-LAB S, pass 2: the stored tree shadow. One thread = four neighbouring cells of one row of the chunk (one packed word). ONE ray per cell per submit
// (k0 = its index over the sun disc, the same direction for every cell), summed per cell in 1/256; the bytes are written on the LAST ray only, so a chunk that
// is traced again (a tree fell) keeps its old shadow until the new one swaps in. Blocks the probe found uniform (and whose neighbours agree) skip the rays.
void traceShare(uint2 xy) {
    if (xy.x >= kTerrainSunIntervals / 4u || xy.y >= kTerrainSunIntervals) return;
    uint chunks = pc.side * pc.side;
    uint2 chunkXY = uint2(pc.chunk % pc.side, pc.chunk / pc.side);
    float span = 128.0 * float(max(pc.mapSide - 1, 1));
    float3 sun = normalize(pc.sun.xyz);
    uint k0 = pc.pass >> 16u;
    uint Ktot = rtSunRadiusTan() > 0.0 ? 32u : 16u;
    bool lastRay = k0 + 1u >= Ktot;
    uint accBase = terrainSunAccBase(chunks), flagBase = accBase + kTerrainSunIntervals * kTerrainSunIntervals;
    uint2 blk = uint2(xy.x / 2u, xy.y / 8u);
    uint f = terrainSun[flagBase + blk.x + blk.y * 128u];
    bool skip = (sunParams.sunTreesPresent & (1u << 24u)) == 0u && f != 0u && blk.x > 0u && blk.y > 0u && blk.x < 127u && blk.y < 127u;
    for (int j = -1; j <= 1 && skip; ++j)
        for (int i = -1; i <= 1; ++i)
            if (terrainSun[flagBase + uint(int(blk.x) + i) + uint(int(blk.y) + j) * 128u] != f) skip = false;
    uint outIdx = terrainSunShareBase(chunks, pc.chunk) + xy.x + xy.y * (kTerrainSunIntervals / 4u);
    if (skip) {
        if (lastRay) terrainSun[outIdx] = f == 1u ? 0xFFFFFFFFu : 0u;
        return;
    }
    uint word = 0u;
    for (uint c = 0u; c < 4u; ++c) {
        float2 cell = float2(float(xy.x * 4u + c) + 0.5, float(xy.y) + 0.5);
        float2 grid = (float2(chunkXY) + cell / float(kTerrainSunIntervals)) * (kTerrainSunChunkWorld / 128.0);
        float h = receiverHeight(grid);
        float2 dh = float2(receiverHeight(grid + float2(0.125, 0.0)) - receiverHeight(grid - float2(0.125, 0.0)),
                           receiverHeight(grid + float2(0.0, 0.125)) - receiverHeight(grid - float2(0.0, 0.125)));
        float3 normal = normalize(float3(-dh.x, dh.y, 32.0));
        float v = treeCoverage(grid, kTerrainSunTexelWorld, normal, sun, span, int(k0), int(Ktot), 1);
        uint ai = accBase + (xy.x * 4u + c) + xy.y * kTerrainSunIntervals;
        uint sum = (k0 == 0u ? 0u : terrainSun[ai]) + uint(v * 256.0 + 0.5);
        terrainSun[ai] = sum;
        word |= uint(clamp(float(sum) / (256.0 * float(Ktot)), 0.0, 1.0) * 255.0 + 0.5) << (8u * c);
    }
    if (lastRay) terrainSun[outIdx] = word;
}

// FOLIAGE-LAB S, pass 3: the dense fine patch. Same trace as pass 2 on a finer grid whose origin / cell size / N sit in the patch header.
void traceFine(uint2 xy) {
    uint fb = terrainSunFineBase(pc.side * pc.side);
    uint fn = terrainSun[fb + 4u];
    if (xy.x >= fn / 4u || xy.y >= fn) return;
    uint k0 = pc.chunk & 511u, Kcall = (pc.chunk >> 9u) & 63u, Ktot = max(pc.chunk >> 15u, 1u);
    uint accBase = fb + 5u + fn * fn / 4u;   // one u32 per cell: sum of ray visibility in 1/256 (the packed bytes are written on the last submit)
    float cw = asfloat(terrainSun[fb + 3u]);
    float2 origin = float2(asfloat(terrainSun[fb + 1u]), asfloat(terrainSun[fb + 2u]));
    float span = 128.0 * float(max(pc.mapSide - 1, 1));
    float3 sun = normalize(pc.sun.xyz);
    uint word = 0u;
    for (uint c = 0u; c < 4u; ++c) {
        float2 grid = (origin + (float2(float(xy.x * 4u + c), float(xy.y)) + 0.5) * cw) / 128.0;
        float h = receiverHeight(grid);
        float2 dh = float2(receiverHeight(grid + float2(0.125, 0.0)) - receiverHeight(grid - float2(0.125, 0.0)),
                           receiverHeight(grid + float2(0.0, 0.125)) - receiverHeight(grid - float2(0.0, 0.125)));
        float3 normal = normalize(float3(-dh.x, dh.y, 32.0));
        float v = treeCoverage(grid, cw, normal, sun, span, int(k0), int(Ktot), int(Kcall));
        uint ai = accBase + (xy.x * 4u + c) + xy.y * fn;
        uint sum = (k0 == 0u ? 0u : terrainSun[ai]) + uint(v * float(Kcall) * 256.0 + 0.5);
        terrainSun[ai] = sum;
        word |= uint(clamp(float(sum) / (256.0 * float(Ktot)), 0.0, 1.0) * 255.0 + 0.5) << (8u * c);
    }
    terrainSun[fb + 5u + xy.x + xy.y * (fn / 4u)] = word;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 dispatchID : SV_DispatchThreadID) {
    // The shared set includes the mover TLAS. Keep its declaration without tracing it.
    if (retainUnusedBindings()) {
        RayDesc ray = { 0.0, 0.5, pc.sun.xyz, 1.0 };
        RayQuery<RAY_FLAG_NONE> unused;
        unused.TraceRayInline(sunMoverTlas, RAY_FLAG_NONE, 0u, ray);
    }
    uint2 xy = dispatchID.xy + uint2(0, pc.firstRow);
    uint passId = pc.pass & 255u;
    xy.x += ((pc.pass >> 8u) & 255u) * 8u;   // tree bake tiles: x offset in 8 thread groups (32 cells)
    if (passId == 4u) { probeBlocks(xy); return; }
    if (passId == 2u) { traceShare(xy); return; }
    if (passId == 3u) { traceFine(xy); return; }
    if (pc.pass == 1u) {
        if (all(xy < uint2(kTerrainSunIntervals))) bakeCell(xy);
        return;
    }
    if (any(xy >= uint2(kTerrainSunSide))) return;
    uint2 chunkXY = uint2(pc.chunk % pc.side, pc.chunk / pc.side);
    float2 grid = (float2(chunkXY) + float2(xy) / float(kTerrainSunIntervals)) * (kTerrainSunChunkWorld / 128.0);
    float h = receiverHeight(grid);
    float2 dh = float2(receiverHeight(grid + float2(0.125, 0.0)) - receiverHeight(grid - float2(0.125, 0.0)),
                   receiverHeight(grid + float2(0.0, 0.125)) - receiverHeight(grid - float2(0.0, 0.125)));
    float3 normal = normalize(float3(-dh.x, dh.y, 32.0));
    float3 world = float3((grid * 128.0 - pc.halfMap) * float2(1.0, -1.0), h);
    SunRing ring = rtSunRing(world, normal, pc.sun.xyz, 0.0, pc.sun.w);
    float visibility = rtSunVisibilityRing(ring, 0.0, 1.0);
    // Conservative sub-texel coverage: a caster or a gap narrower than a texel can slip between the texel samples, and the receiver, which
    // answers uniform cells at every zoom, would then lose its shadow. Sixteen hard rays over the texel's own footprint (0.625 wu apart); any
    // disagreement with the texel's uniform answer stores 0.5, which the uniform 4x4 test in bakeCell rejects, so the receiver traces there.
    if (visibility > 0.999 || visibility < 0.001) {
        bool wantBlocked = visibility < 0.001;
        for (int s = 0; s < 16; ++s) {
            float2 g2 = grid + (float2(float(s & 3), float(s >> 2)) - 1.5) * (0.625 / 128.0);
            float3 o = float3((g2 * 128.0 - pc.halfMap) * float2(1.0, -1.0), receiverHeight(g2)) + normal * 0.5;
            if (rtSunRayBlocked(o, ring.L) != wantBlocked) { visibility = 0.5; break; }
        }
    }
    uint index = terrainSunScratchBase(pc.side * pc.side) + xy.x + xy.y * kTerrainSunSide;
    float2 sample = float2(visibility, h);
    terrainSun[index] = spirv_asm { result : $$uint = OpExtInst glsl450 PackHalf2x16 $sample };
}

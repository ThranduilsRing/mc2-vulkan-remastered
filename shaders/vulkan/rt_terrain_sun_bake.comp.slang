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

// FOLIAGE-LAB S, pass 5: find the blocks that need fine cells. One thread = one 8x8 coarse-cell block; it is "mixed" when any coarse cell of the block or of
// its eight neighbour blocks is partly shaded. A mixed block takes a slot (kept when it already has one: a chunk traced again reuses its slots).
void findMixed(uint2 b) {
    if (b.x >= 128u || b.y >= 128u) return;
    uint chunks = pc.side * pc.side;
    uint tbl = terrainSunSparseTable(chunks) + pc.chunk * kTerrainSunBlocks + b.x + b.y * 128u;
    if (terrainSun[tbl] != 0u) return;
    uint base = terrainSunShareBase(chunks, pc.chunk);
    int2 c0 = int2(b * 8u) - 8;
    bool mixed = false;
    for (int y = 0; y < 24 && !mixed; ++y) {
        int cy = clamp(c0.y + y, 0, 1023);
        for (int x = 0; x < 24; ++x) {
            int cx = clamp(c0.x + x, 0, 1023);
            uint w = terrainSun[base + uint(cx) / 4u + uint(cy) * (kTerrainSunIntervals / 4u)];
            uint v = (w >> (8u * (uint(cx) & 3u))) & 255u;
            if (v != 0u && v != 255u) { mixed = true; break; }
        }
    }
    if (!mixed) return;
    uint slot;
    InterlockedAdd(terrainSun[terrainSunSparseBase(chunks)], 1u, slot);
    if (slot < terrainSunSparseSlots(chunks)) {
        terrainSun[tbl] = slot + 1u;
        uint li;   // the chunk's own list of sparse blocks (the sparse pass walks this list, not the whole chunk)
        InterlockedAdd(terrainSun[terrainSunListBase(chunks) + 4097u], 1u, li);
        if (li < 16384u) terrainSun[terrainSunListBase(chunks) + 4098u + li] = b.x + b.y * 128u;
    }
}

// FOLIAGE-LAB S, pass 6: the fine cells of the sparse blocks, 1.25 wu. One 8x8 thread group = one block; thread li owns 4 neighbouring cells of one row
// (= one pool word). One ray per cell per submit like pass 2, bytes written on the last ray.
void traceSparse(uint2 xy) {
    uint2 b = xy / 8u;
    if (b.x >= 128u || b.y >= 128u) return;
    uint chunks = pc.side * pc.side;
    uint slot1 = terrainSun[terrainSunSparseTable(chunks) + pc.chunk * kTerrainSunBlocks + b.x + b.y * 128u];
    if (slot1 == 0u) return;
    uint slot = slot1 - 1u;
    uint li = (xy.y & 7u) * 8u + (xy.x & 7u);
    uint k0 = pc.pass >> 16u;
    uint Ktot = rtSunRadiusTan() > 0.0 ? 32u : 16u;
    uint2 chunkXY = uint2(pc.chunk % pc.side, pc.chunk / pc.side);
    float span = 128.0 * float(max(pc.mapSide - 1, 1));
    float3 sun = normalize(pc.sun.xyz);
    uint fy = b.y * 16u + (li >> 2u), fx0 = b.x * 16u + (li & 3u) * 4u;
    uint sums = terrainSunSparseSums(chunks) + slot * 256u + (li >> 2u) * 16u + (li & 3u) * 4u;
    uint word = 0u;
    for (uint c = 0u; c < 4u; ++c) {
        float2 grid = (float2(chunkXY) + (float2(float(fx0 + c), float(fy)) + 0.5) / 2048.0) * (kTerrainSunChunkWorld / 128.0);
        float h = receiverHeight(grid);
        float2 dh = float2(receiverHeight(grid + float2(0.125, 0.0)) - receiverHeight(grid - float2(0.125, 0.0)),
                           receiverHeight(grid + float2(0.0, 0.125)) - receiverHeight(grid - float2(0.0, 0.125)));
        float3 normal = normalize(float3(-dh.x, dh.y, 32.0));
        float v = treeCoverage(grid, 0.5 * kTerrainSunTexelWorld, normal, sun, span, int(k0), int(Ktot), 1);
        uint sum = (k0 == 0u ? 0u : terrainSun[sums + c]) + uint(v * 256.0 + 0.5);
        terrainSun[sums + c] = sum;
        word |= uint(clamp(float(sum) / (256.0 * float(Ktot)), 0.0, 1.0) * 255.0 + 0.5) << (8u * c);
    }
    if (k0 + 1u >= Ktot) terrainSun[terrainSunSparsePool(chunks) + slot * 64u + li] = word;
}

// FOLIAGE-LAB S, pass 2: the stored tree shadow. One thread = four neighbouring cells of one row of the chunk (one packed word). ONE ray per cell per submit
// (k0 = its index over the sun disc, the same direction for every cell), summed per cell in 1/256; the bytes are written on the LAST ray only, so a chunk that
// is traced again (a tree fell) keeps its old shadow until the new one swaps in. 
void traceShare(uint2 xy) {
    if (xy.x >= kTerrainSunIntervals / 4u || xy.y >= kTerrainSunIntervals) return;
    uint chunks = pc.side * pc.side;
    uint2 chunkXY = uint2(pc.chunk % pc.side, pc.chunk / pc.side);
    float span = 128.0 * float(max(pc.mapSide - 1, 1));
    float3 sun = normalize(pc.sun.xyz);
    uint k0 = pc.pass >> 16u;
    uint Ktot = rtSunRadiusTan() > 0.0 ? 32u : 16u;
    bool lastRay = k0 + 1u >= Ktot;
    uint accBase = terrainSunAccBase(chunks);
    uint outIdx = terrainSunShareBase(chunks, pc.chunk) + xy.x + xy.y * (kTerrainSunIntervals / 4u);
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
    uint passId = pc.pass & 255u;
    if (passId == 8u || passId == 9u) {   // work lists: 1D dispatch of 8x8 groups, group i = list entry firstRow + i
        uint chunks = pc.side * pc.side;
        uint lb = terrainSunListBase(chunks);
        uint idx = pc.firstRow + dispatchID.x / 8u;
        uint2 t = uint2(dispatchID.x & 7u, dispatchID.y);
        if (passId == 8u) {
            if (idx >= terrainSun[lb]) return;
            uint G = terrainSun[lb + 1u + idx];
            traceShare(uint2((G & 31u) * 8u + t.x, (G >> 5u) * 8u + t.y));
        } else {
            if (idx >= min(terrainSun[lb + 4097u], 16384u)) return;
            uint G = terrainSun[lb + 4098u + idx];
            traceSparse(uint2(G & 127u, G >> 7u) * 8u + t);
        }
        return;
    }
    uint2 xy = dispatchID.xy + uint2(0, pc.firstRow);
    xy.x += ((pc.pass >> 8u) & 255u) * 8u;   // tree bake tiles: x offset in 8 thread groups (32 cells)
    if (passId == 5u) { findMixed(xy); return; }
    if (passId == 6u) { traceSparse(xy); return; }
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

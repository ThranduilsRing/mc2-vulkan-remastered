// Stored tree shadow (MC2_TREE_STORED_SHADOW): the share of sun through the real leaves per 2.5 wu cell, baked once per map (tools/tree_share_bake) and
// loaded by vk_rt_scene.cpp into terrainSun after the scratch chunk: [flag per chunk][1 MB of share bytes per chunk][16384 occluder-height bytes per chunk
// (8x8-cell blocks)][sparse counter][table: slot+1 per block][pool: 64 words per slot, the 16x16 fine cells of a block]. One body for the GLSL and the Slang receiver. The caller
// defines TREE_SHARE_LEN (terrainSun length), TREE_SHARE_TIME (tree sway seconds), TS_MIX, TS_FRAC, TS_BITS, TS_FLOAT, TS_DIFF, TS_OUT and the type names float2/int2/uint2/uint4/float3 first.
uint tsFlagBase(uint c) { return terrainSunCellBase(c, c) + (kTerrainSunIntervals + 1u) * (kTerrainSunIntervals + 1u); }
uint tsCoarse(uint c, uint k) { return tsFlagBase(c) + c + k * (kTerrainSunCells / 4u); }
uint tsHeight(uint c, uint k) { return tsCoarse(c, c) + k * 4096u; }
uint tsTable(uint c, uint k) { return tsHeight(c, c) + 1u + k * 16384u; }
float tsByte(uint at, uint x) { return float((terrainSun[at] >> (8u * (x & 3u))) & 255u) * (1.0 / 255.0); }
float tsCoarseAt(uint c, uint k, int2 ij) {
    ij = clamp(ij, int2(0), int2(1023));
    return tsByte(tsCoarse(c, k) + uint(ij.x >> 2) + uint(ij.y) * 256u, uint(ij.x));
}
// Occluder height (wu) over the 8x8-cell block grid, bilinear over the blocks that hold shade only, so a block edge does not tear.
float tsHeightAt(uint c, uint k, float2 q) {
    q = q * 128.0 - 0.5;
    int2 b0 = int2(floor(q));
    float2 f = q - float2(b0);
    float sum = 0.0, wsum = 0.0;
    for (int i = 0; i < 4; ++i) {
        int2 b = clamp(b0 + int2(i & 1, i >> 1), int2(0), int2(127));
        float h = float((terrainSun[tsHeight(c, k) + uint(b.x >> 2) + uint(b.y) * 32u] >> (8u * (uint(b.x) & 3u))) & 255u);
        float w = (((i & 1) != 0) ? f.x : 1.0 - f.x) * (((i >> 1) != 0) ? f.y : 1.0 - f.y) * (h > 0.0 ? 1.0 : 0.0);
        sum += w * h; wsum += w;
    }
    return wsum > 0.0 ? sum / wsum : 0.0;
}
// The sway of the casting leaves moves the shadow: the tree vertex shader's wind (tree_sway) at the occluder (ground point moved toward the sun by its
// height), horizontal, minus the rest pose the file was baked at, plus a short wave about one leaf clump at a third of the strength. 0 near the trunk foot.
float2 tsSwayShift(float2 g, float3 sun, float h) {
    float t = TREE_SHARE_TIME;
    float hf = clamp((h - 8.0) / 40.0, 0.0, 1.0);
    hf *= hf;
    if (hf <= 0.0) return float2(0.0);
    float2 o = g + sun.xy / max(sun.z, 0.05) * h;
    float p0 = dot(o, float2(0.017, 0.023)), q0 = dot(o, float2(0.09, 0.07));
    float2 d = float2(1.0, 0.6) * (sin(t * 1.3 + p0) - sin(p0)) + float2(0.6, -1.0) * 0.33 * (sin(t * 3.1 + q0) - sin(q0));
    return d * hf * 1.2;
}
// -1 = not stored here (the live tree ray answers). world.y is up the screen, the file is laid out as the terrain cache (y flipped).
float terrainTreeShare(float3 world) {
    if (TREE_SHARE_LEN <= int(kTerrainSunHeader)) return -1.0;
    float3 sun = normalize(moverFrame.sun.xyz);
    if (TS_DIFF(TS_BITS(moverFrame.sun), uint4(terrainSun[2], terrainSun[3], terrainSun[4], terrainSun[5]))) return -1.0;
    uint side = terrainSun[1], chunks = side * side;
    if (TREE_SHARE_LEN <= int(tsTable(chunks, chunks))) return -1.0;
    float halfMap = TS_FLOAT(terrainSun[0]);
    float2 p = (float2(world.x, -world.y) + halfMap) / kTerrainSunChunkWorld;
    if (TS_OUT(p, float(side))) return -1.0;
    uint2 cxy = uint2(p);
    uint chunk = cxy.x + side * cxy.y;
    if (terrainSun[tsFlagBase(chunks) + chunk] == 0u) return -1.0;
    float h = tsHeightAt(chunks, chunk, TS_FRAC(p));
    float2 sh = tsSwayShift(world.xy, sun, h);
    float2 p2 = (float2(world.x - sh.x, -(world.y - sh.y)) + halfMap) / kTerrainSunChunkWorld;
    if (!TS_OUT(p2, float(side))) {
        uint2 c2 = uint2(p2);
        if (terrainSun[tsFlagBase(chunks) + c2.x + side * c2.y] != 0u) { p = p2; chunk = c2.x + side * c2.y; }
    }
    float2 qf = TS_FRAC(p) * 2048.0 - 0.5;   // the 1.25 wu cells: per tap a fine cell where its block has one, else the coarse value there
    int2 j0 = int2(floor(qf));
    float2 ff = qf - float2(j0);
    float g[4];
    bool anyFine = false;
    for (int k = 0; k < 4; ++k) {
        int2 jc = clamp(j0 + int2(k & 1, k >> 1), int2(0), int2(2047));
        uint slot1 = terrainSun[tsTable(chunks, chunk) + uint(jc.x >> 4) + uint(jc.y >> 4) * 128u];
        if (slot1 != 0u) {
            uint w = terrainSun[tsTable(chunks, chunks) + (slot1 - 1u) * 64u + uint((jc.y & 15) * 4 + ((jc.x & 15) >> 2))];
            g[k] = float((w >> (8u * (uint(jc.x) & 3u))) & 255u) * (1.0 / 255.0);
            anyFine = true;
        } else {
            g[k] = tsCoarseAt(chunks, chunk, jc >> 1);
        }
    }
    if (anyFine) return TS_MIX(TS_MIX(g[0], g[1], ff.x), TS_MIX(g[2], g[3], ff.x), ff.y);
    float2 q = TS_FRAC(p) * 1024.0 - 0.5;
    int2 i0 = int2(floor(q));
    float2 f = q - float2(i0);
    return TS_MIX(TS_MIX(tsCoarseAt(chunks, chunk, i0), tsCoarseAt(chunks, chunk, i0 + int2(1, 0)), f.x),
               TS_MIX(tsCoarseAt(chunks, chunk, i0 + int2(0, 1)), tsCoarseAt(chunks, chunk, i0 + int2(1, 1)), f.x), f.y);
}

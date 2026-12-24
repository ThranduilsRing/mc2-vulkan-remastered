// TERRAIN-CACHE-PROTO: one cache tile as a small height-following grid. The viewport is the tile's slot in the cache image; the
// fragment program is the terrain shader itself (kTerrainCache 2), which reads only the world position.
#include "include/terrain_frame_ubo_vk.slang"

[[vk::binding(1, 0)]] StructuredBuffer<float> uH_heights;
[[vk::binding(10, 0)]] StructuredBuffer<float> heightsFine;

struct BakeTile {
    float2 origin;   // world (x, -y) of the tile's first texel edge
    float size;      // tile side, wu
    int grid;        // quads per side
};
[[vk::push_constant]] BakeTile bakeTile;

struct VSOut {
    [[vk::location(0)]] float3 worldPos : WORLDPOS;
    [[vk::location(1)]] float cliffShare : CLIFFSHARE;   // the terrain fragment reads location 1 (0: the cache tile has no dense relief)
    float4 pos : SV_Position;
};

float gridHeight(float2 wp) {
    const float2 cell = float2(wp.x + uT.halfMap, uT.halfMap - wp.y);
    const int V = uT.visualSide;
    const bool fine = V > 1;
    const float2 fc = cell / (fine ? 32.0 : 128.0);
    const int n = fine ? V : uT.mapSide;
    const float2 b = floor(fc), f = fc - b;
    float h[4];
    for (int k = 0; k < 4; ++k) {
        const int2 p = clamp(int2(b) + int2(k & 1, k >> 1), int2(0), int2(n - 1));
        h[k] = fine ? heightsFine[p.x + p.y * n] : uH_heights[p.x + p.y * n];
    }
    return lerp(lerp(h[0], h[1], f.x), lerp(h[2], h[3], f.x), f.y);
}

[shader("vertex")]
VSOut main(uint vid : SV_VertexID) {
    static const int2 corner[6] = { int2(0, 0), int2(1, 0), int2(0, 1), int2(0, 1), int2(1, 0), int2(1, 1) };
    const int quad = int(vid / 6u);
    const int2 q = int2(quad % bakeTile.grid, quad / bakeTile.grid) + corner[vid % 6u];
    const float2 t = float2(q) / float(bakeTile.grid);
    const float2 flipped = bakeTile.origin + t * bakeTile.size;
    const float2 wp = float2(flipped.x, -flipped.y);
    VSOut o;
    o.worldPos = float3(wp, gridHeight(wp));
    o.cliffShare = 0.0;
    o.pos = float4(t * 2.0 - 1.0, 0.5, 1.0);   // texel x grows with world x, texel y with world -y
    return o;
}

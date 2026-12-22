// shadow_bake_common.slang -- the resources and helpers the three static-shadow bake passes share
// (shadow_bake_pcss / _terrain_march / _resolve.comp.slang). Native Slang port of
// shadow_bake_common.glsl's GPU half -- see SLANG-CONVERT batch 05. The two pure math helpers keep
// CPU twins in shadow_bake_common.glsl (the __cplusplus half tests/unit/test_shadow_bake_math.cpp
// includes); keep them LOCKSTEP. One descriptor set for all three: each pass reads the tile
// parameters and writes its own scratch image; the C++ side is vulkan_shadow_bake.cpp
// (BakeTileParams, LOCKSTEP std140). A "region" is one tile of the mask plus its apron, in mask
// texels; row 0 is its north edge.
// Every binding below is declared here exactly as the GLSL did, and every consumer keeps every
// binding in its module (glslang retains the ones a pass never reads; the C++ layout binds the
// same ten slots for all three passes). A consumer that does not read a resource names it through
// an exact identity (see the per-shader `keep` notes) so slangc does not prune the descriptor.

struct BakeTile {
    row_major float4x4 window;       // world -> caster-window clip (x, y in [-1, 1], z in [0, 1] with 0 nearest the sun); off 0
    float4  region;       // x: world x of the region's west edge, y: world y of its north edge, z: mask texel (world), w: water elevation; off 64
    int4    regionInfo;   // x: region texels on a side, y/z: global mask texel of region texel 0 (for the per-texel hash), w: apron; off 80
    float4  sun;          // xyz: toward the sun (altitude-clamped), w: tan(sun angular radius); off 96
    float4  windowInfo;   // x: dMin, y: dMax (light depth range of the window), z: window texel (world), w: window texels on a side; off 112
    float4  heightInfo;   // x: world x of height sample 0, y: its world y, z: sample spacing (world), w: samples on a side; off 128
    float4  fade;         // x: fade start, y: fade end (blocker distance, world), z: fade strength, w: highest caster top (world z); off 144
    float4  march;        // x: highest terrain z of the map, y: first march step, z: step growth, w: longest march (world); off 160
};

struct BakePass { int4 mode; };   // x: the pass step (resolve: 0 blur H, 1 fused combine+tent; pcss: 0 blocker search, 1 penumbra filter)

[[vk::binding(0, 0)]]
ConstantBuffer<BakeTile> uB;
[[vk::binding(9, 0)]]
ConstantBuffer<BakePass> uP;
[[vk::binding(1, 0)]]
Sampler2D<float4> u_windowDepth;          // raw depth, for the blocker search
[[vk::binding(2, 0)]]
Sampler2D<float4> u_windowCompare;        // LESS_OR_EQUAL compare, bilinear: 1 = lit
[[vk::binding(3, 0)]]
StructuredBuffer<float> uH;
[[vk::image_format("rgba16f")]]
[[vk::binding(4, 0)]]
RWTexture2D<float4> u_props;              // prop visibility, mean blocker distance, blocker weight
[[vk::image_format("r32f")]]
[[vk::binding(5, 0)]]
RWTexture2D<float> u_terrain;             // terrain self-shadow visibility
[[vk::image_format("rgba16f")]]
[[vk::binding(6, 0)]]
RWTexture2D<float4> u_blur;               // horizontally blurred (distance x weight, weight)
[[vk::image_format("r32f")]]
[[vk::binding(7, 0)]]
RWTexture2D<float> u_combined;            // final visibility before the resolve
[[vk::binding(8, 0)]]
RWStructuredBuffer<uint> uM;              // words 0..tile^2/4-1: the tile, 4 R8 texels per word, row-major; from kPenumbraBase: the PCSS penumbra list

static const uint kPenumbraBase = 65536u;   // = kTileTexels^2 / 4: header (indirect args x, 1, 1, count) then (texel, mean blocker distance bits) pairs; LOCKSTEP vulkan_shadow_bake.cpp

// Shared with the CPU doctest: the march's biased ray and cone clearance.
float bakeTerrainRayHeight(float receiver, float distance, float tanAltitude) {
    return receiver + distance * tanAltitude + 0.5;
}
float bakeTerrainMarchVisibility(float rayHeight, float terrainHeight, float distance, float cone) {
    return clamp(0.5 + 0.5 * (rayHeight - terrainHeight) / (distance * cone), 0.0, 1.0);
}

float2 bakeTexelWorld(int2 t) {
    return float2(uB.region.x + (float(t.x) + 0.5) * uB.region.z, uB.region.y - (float(t.y) + 0.5) * uB.region.z);
}

float bakeHeightAt(int2 g) {
    int n = int(uB.heightInfo.w);
    g = clamp(g, int2(0, 0), int2(n - 1, n - 1));
    return uH[g.x + g.y * n];
}
// Visible terrain triangles (the shared crest-filtered bake, else the 128 wu grid).
float bakeTerrainHeight(float2 xy) {
    float2 g = float2(xy.x - uB.heightInfo.x, uB.heightInfo.y - xy.y) / uB.heightInfo.z;
    float2 f = frac(g);
    int2 i = int2(floor(g));
    float a = bakeHeightAt(i), b = bakeHeightAt(i + int2(1, 0));
    float c = bakeHeightAt(i + int2(0, 1)), d = bakeHeightAt(i + int2(1, 1));
    // Match the draw mesh's raw-bake diagonal choice and filtered vertex heights.
    int n = int(uB.heightInfo.w);
    int2 cell = clamp(i, int2(0, 0), int2(n - 2, n - 2));
    if (uH[n * n + cell.x + cell.y * n] > 0.5)
        return f.x + f.y <= 1.0 ? a + (b - a) * f.x + (c - a) * f.y
                               : d + (c - d) * (1.0 - f.x) + (b - d) * (1.0 - f.y);
    return f.y >= f.x ? a + (d - c) * f.x + (c - a) * f.y
                      : a + (b - a) * f.x + (d - b) * f.y;
}

// Deterministic per global mask texel (the same texel in two tiles' aprons gets the same value).
float bakeHash(int2 t) {
    uint2 g = uint2(t + uB.regionInfo.yz + int2(65536, 65536));
    uint h = g.x * 1664525u + g.y * 1013904223u;
    h ^= h >> 16; h *= 2246822519u; h ^= h >> 13; h *= 3266489917u; h ^= h >> 16;
    return float(h & 0xFFFFFFu) / 16777216.0;
}

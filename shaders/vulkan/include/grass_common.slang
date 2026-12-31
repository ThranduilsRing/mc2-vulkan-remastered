// Ground grass, shared by the per-tuft prepare pass and the tuft vertex stage. One instance is a tuft of bent, tapered blades
// (grassBlades). Distance classes draw fewer blades with fewer spine points: 24 x 4, 12 x 3, 6 x 2. Inside a class the leaving
// blades and points fold away while the remaining blades widen, so a tuft looks the same on both sides of a class boundary.
#ifndef MC2_GRASS_COMMON_SLANG
#define MC2_GRASS_COMMON_SLANG
static const float kGrassMidWU = 450.0, kGrassFarWU = 1050.0;   // class boundaries (spread per tuft by grassClassDistance)
static const float kGrassWideMid = 1.8, kGrassWideFar = 3.2;     // half-width factor that keeps the cover with 12 and 6 blades
static const uint kGrassClassVerts = 256u;                       // first vertex of class c is c * this (the class in SV_VulkanVertexID)
float grassClassDistance(float3 root, float seed, float3 cam) { return distance(root, cam) * lerp(0.85, 1.15, frac(seed * 53.71)); }
// Ground normal x, y (12 bits each), how grassy the ground is (7 bits) and whether dry stalks stand here (top bit) in one word.
uint packRootNormal(float3 n, float grass, bool dry) {
    uint2 q = uint2(round(clamp(n.xy, -1.0, 1.0) * 2047.0 + 2047.0));
    return q.x | (q.y << 12u) | (uint(saturate(grass) * 127.0 + 0.5) << 24u) | (dry ? 0x80000000u : 0u);
}
// Dry brush stands in round clumps with bare ground between them. kind: 0 spinifex clump, 1 low grey bush, 2 burnt twigs, 3 a lone stalk,
// 4 a fern and 6 low leaves near trees, 5 a small weed in broken paving.
// reach: 0 in the middle of the clump, 1 at its rim; away: from the middle toward this tuft.
struct BrushSpot { uint kind; float reach; float2 away; };
float brushRandom(float2 cell, float n) { return frac(sin(dot(cell, float2(127.1, 311.7)) + n * 74.7) * 43758.547); }
static const float kBrushCellWU = 36.0;
bool brushSpot(float2 xy, float seed, float field, out BrushSpot spot) {
    spot = BrushSpot(3u, 1.0, float2(1.0, 0.0));
    int2 home = int2(floor(xy / kBrushCellWU));
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        float2 cell = float2(home + int2(x, y));
        if (brushRandom(cell, 1.0) >= 0.30 + 0.62 * field) continue;     // clumps thin out toward the edge of a field
        float2 middle = (cell + 0.5 + 0.7 * (float2(brushRandom(cell, 2.0), brushRandom(cell, 3.0)) - 0.5)) * kBrushCellWU;
        float reach = length(xy - middle) / (kBrushCellWU * lerp(0.26, 0.50, brushRandom(cell, 4.0)));
        if (reach >= spot.reach) continue;
        float pick = brushRandom(cell, 5.0);
        spot = BrushSpot(pick < 0.70 ? 0u : pick < 0.90 ? 1u : 2u, reach, length(xy - middle) > 0.01 ? normalize(xy - middle) : float2(1.0, 0.0));
    }
    if (spot.kind == 2u && spot.reach > 0.55) spot.kind = 3u;
    return spot.kind != 3u || frac(seed * 41.3 + 0.17) < 0.07;
}
// A dry tuft keeps its foot colour in one word (0 to 2, 10 bits each), which leaves two words for its place in the clump.
uint4 packBrush(float3 foot, BrushSpot b, uint normal) {
    uint3 c = uint3(saturate(foot * 0.5) * 1023.0 + 0.5);
    return uint4(c.x | (c.y << 10u) | (c.z << 20u), b.kind | (uint(saturate(b.reach) * 255.0) << 3u), asuint(atan2(b.away.y, b.away.x)), normal);
}
// Smooth noise 0..1 over the ground: neighbouring tufts share height, colour and lean.
float grassPatch(float2 xy, float period, float n) {
    float2 p = xy / period, c = floor(p), f = p - c;
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(brushRandom(c, n), brushRandom(c + float2(1.0, 0.0), n), f.x),
                lerp(brushRandom(c + float2(0.0, 1.0), n), brushRandom(c + 1.0, n), f.x), f.y);
}
float3 brushFoot(uint4 d) { return float3(d.x & 1023u, (d.x >> 10u) & 1023u, (d.x >> 20u) & 1023u) * (2.0 / 1023.0); }
float3 unpackRootNormal(uint p) {
    float2 xy = (float2(p & 0xfffu, (p >> 12u) & 0xfffu) - 2047.0) / 2047.0;
    return float3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0)));
}
#endif

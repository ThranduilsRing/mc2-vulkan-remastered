// Ground grass, shared by the per-tuft prepare pass and the tuft vertex stage. One instance is a tuft of bent, tapered blades
// (grassBlades). Distance classes draw fewer blades with fewer spine points: 16 x 4, 8 x 3, 4 x 2. Inside a class the leaving
// blades and points fold away while the remaining blades widen, so a tuft looks the same on both sides of a class boundary.
#ifndef MC2_GRASS_COMMON_SLANG
#define MC2_GRASS_COMMON_SLANG
static const float kGrassMidWU = 800.0, kGrassFarWU = 1800.0;   // class boundaries (spread per tuft by grassClassDistance)
static const float kGrassWideMid = 1.8, kGrassWideFar = 3.2;     // half-width factor that keeps the cover with 8 and 4 blades
static const uint kGrassClassVerts = 256u;                       // first vertex of class c is c * this (the class in SV_VulkanVertexID)
float grassClassDistance(float3 root, float seed, float3 cam) { return distance(root, cam) * lerp(0.85, 1.15, frac(seed * 53.71)); }
// Ground normal x, y (12 bits each) and how grassy the ground is (8 bits) in one word.
uint packRootNormal(float3 n, float grass) {
    uint2 q = uint2(round(clamp(n.xy, -1.0, 1.0) * 2047.0 + 2047.0));
    return q.x | (q.y << 12u) | (uint(saturate(grass) * 255.0 + 0.5) << 24u);
}
float3 unpackRootNormal(uint p) {
    float2 xy = (float2(p & 0xfffu, (p >> 12u) & 0xfffu) - 2047.0) / 2047.0;
    return float3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0)));
}
#endif

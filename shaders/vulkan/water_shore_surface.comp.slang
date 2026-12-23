// The waterSurfaceRow cliff filter, baked only when the raw visual field changes. On a map with an atoll sea (P.atoll, include/water_atoll.slang)
// it also writes two smooth fields behind the surface, one value per terrain cell: how far the land closes a place in, and how much of the
// open-sea swell reaches it. Packed as floor(enclosed * 4095) + open (0..0.999).
#include "../include/terrain_cliff_math.hglsl"
[[vk::binding(0, 0)]] StructuredBuffer<float> raw;
[[vk::binding(1, 0)]] RWStructuredBuffer<float> surface;
struct Params { int side; int coarse; float sea; int atoll; };   // coarse: terrain cells per side + 1; sea: water elevation, 0 and below are valid; atoll: 0 = no atoll sea
[[vk::binding(2, 0)]] ConstantBuffer<Params> P;
float rawAt(int2 p) {
    p = clamp(p, int2(0), int2(P.side - 1));
    return raw[p.x + p.y * P.side];
}
#include "include/water_atoll_field.slang"
bool landAt(float2 g) {   // g in coarse cells; outside the map is open sea
    int2 p = int2(floor(g * 4.0 + 0.5));
    return all(p >= int2(0)) && all(p < int2(P.side)) && rawAt(p) >= P.sea;
}
float firstLand(float2 g, float2 dir, int reach) {   // distance to the first land in cells, or reach
    for (int k = 1; k <= reach; ++k)
        if (landAt(g + dir * float(k))) return float(k);
    return float(reach);
}
float atollField(int2 p) {
    float2 g = float2(p);
    float closed = 0.0, shade = 0.0, total = 0.0;
    const int rays = 32, far = 39;   // 39 cells = 5000 wu
    for (int i = 0; i < rays; ++i) {
        float a = 6.2831853 * (float(i) + 0.5) / float(rays);
        closed += firstLand(g, float2(cos(a), sin(a)), far) < float(far) ? 1.0 : 0.0;
    }
    const float2 back = float2(-AT_DIR.x, AT_DIR.y);   // toward where the swell comes from; row 0 is north
    for (int j = -4; j <= 4; ++j) {
        float a = 0.17 * float(j), w = cos(1.8 * a), c = cos(a), s = sin(a);
        float hit = firstLand(g, float2(back.x * c - back.y * s, back.x * s + back.y * c), far);
        shade += w * (1.0 - smoothstep(0.25, 1.0, hit / float(far)));   // behind an island the swell closes up again
        total += w;
    }
    return floor(saturate(closed / float(rays)) * 4095.0) + 0.999 * saturate(1.0 - shade / total);
}
// 2D dispatch keeps the group count per axis at side/8 (a flattened 1D
// dispatch exceeds maxComputeWorkGroupCount[0] = 65535 on large fields).
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= uint(P.side) || id.y >= uint(P.side)) return;
    int2 p = int2(id.xy);
    if (P.atoll != 0 && all(p < int2(P.coarse))) surface[P.side * P.side + p.x + p.y * P.coarse] = atollField(p);
    uint index = id.x + id.y * uint(P.side);
    float c = rawAt(p);
    float n = rawAt(p + int2(0, -2)), s = rawAt(p + int2(0, 2));
    float e = rawAt(p + int2(2, 0)), w = rawAt(p + int2(-2, 0));
    float rise = max(max(abs(n - c), abs(s - c)), max(abs(e - c), abs(w - c)));
    // Match the vector row's left-associated diagonal and cardinal additions.
    float diagonal = rawAt(p + int2(-2, -2)) + rawAt(p + int2(2, -2))
                   + rawAt(p + int2(-2, 2)) + rawAt(p + int2(2, 2));
    float cardinal = n + s + e + w;
    surface[index] = rise <= 24.0 ? c : cliffFilteredHeight(c, cardinal, diagonal, rise);
}

// 1093 (owner 12-22): rivers flow in one direction and have river banks. The flow is solved for the whole river on the CPU
// (RenderCore/river_flow.h) and follows the open-sea field in the height buffer: plane 2 = world x, plane 3 = world y, in wu per second,
// one value per map vertex (0 off the rivers). This file reads it and draws the river's ripples; the water shader decides where they replace the
// wind waves. Define RF_PLANE (the height buffer) before including; shore_surf.slang (ssOpenSeaGrid) comes first.
#ifndef RIVER_FLOW_SLANG
#define RIVER_FLOW_SLANG

static const float RF_WU_PER_M = 5.0;      // 1 wu = 0.2 m
static const float RF_CYCLE = 3.2;         // seconds a ripple lives: two phases of it, half a cycle apart, share the pixel
static const float RF_DIR_STEP = 6.2831853 / 24.0;   // the directions a ripple pattern can lie in

// xy = the flow (wu per second, bilinear: it fades toward the bank, where the land vertices are 0), 0 when the buffer has no such plane.
float2 rfFlow(float2 wp, int side, float halfMap) {
    uint count, stride;
    RF_PLANE.GetDimensions(count, stride);
    const uint plane = uint(max(side, 0) * max(side, 0));
    if (side < 2 || count < 4u * plane) return float2(0.0);
    float2 g = ssOpenSeaGrid(wp, side, halfMap);
    int2 i0 = min(int2(floor(g)), int2(side - 2));
    float2 f = g - float2(i0);
    int ax = int(2u * plane) + i0.x + i0.y * side, ay = int(3u * plane) + i0.x + i0.y * side;
    float2 top = float2(lerp(RF_PLANE[ax], RF_PLANE[ax + 1], f.x), lerp(RF_PLANE[ay], RF_PLANE[ay + 1], f.x));
    float2 bottom = float2(lerp(RF_PLANE[ax + side], RF_PLANE[ax + side + 1], f.x), lerp(RF_PLANE[ay + side], RF_PLANE[ay + side + 1], f.x));
    return lerp(top, bottom, f.y);
}

float rfHash(float2 ip) {
    float3 q = frac(float3(ip.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}
float rfNoise(float2 p) {
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(rfHash(i), rfHash(i + float2(1.0, 0.0)), f.x), lerp(rfHash(i + float2(0.0, 1.0)), rfHash(i + float2(1.0, 1.0)), f.x), f.y);
}
// Ripple height at a point of the flow frame (u along the stream, w across): two octaves.
float rfHeight(float2 q, float seed) {
    return rfNoise(q + seed) + 0.5 * rfNoise(q * 2.3 + seed + 5.1);
}

struct RiverLook { float2 dir; float speedMs; float mask; };
RiverLook rfLook(float2 flow) {
    RiverLook r;
    float len = length(flow);
    r.dir = len > 1e-4 ? flow / len : float2(0.0, -1.0);
    r.speedMs = len / RF_WU_PER_M;
    r.mask = smoothstep(0.08, 0.45, r.speedMs);   // where the flow dies away into a lake, the wind waves take over again
    return r;
}

// Slope of the ripples the flow carries. Two phases half a cycle apart, each a noise field moved downstream by the flow and faded in and out
// by a triangle, so the weights always add to 1 and nothing jumps or stretches. Streaks are longer where the water is fast. bank 0..1: near the
// bank the ripples turn to run along it, stand closer together and a little steeper. strength: the variant (B quiet, C stronger).
// One pattern has one direction and one size (1217): the noise is measured from the middle of the map, thousands of wu away, so a direction or a
// size that changes from pixel to pixel winds it up into swirls. The pixel takes the nearest pattern; a short cross-fade joins it to the next.
float2 rfRippleSlope(float2 wp, RiverLook r, float2 bankDir, float bank, float strength, float time, float footprint) {
    float2 dir = normalize(lerp(r.dir, bankDir, 0.6 * bank));
    float turn = atan2(dir.y, dir.x) / RF_DIR_STEP;
    float3 next = smoothstep(0.35, 0.65, float3(frac(turn), saturate(r.speedMs - 1.0), bank));   // direction, length, width
    float2 slope = float2(0.0);
    for (int j = 0; j < 8; ++j) {
        const bool3 up = bool3((j & 1) != 0, (j & 2) != 0, (j & 4) != 0);
        float part = (up.x ? next.x : 1.0 - next.x) * (up.y ? next.y : 1.0 - next.y) * (up.z ? next.z : 1.0 - next.z);
        if (part <= 0.0) continue;   // most pixels take one pattern
        float angle = (floor(turn) + (up.x ? 1.0 : 0.0)) * RF_DIR_STEP;
        dir = float2(cos(angle), sin(angle));
        float2 side = float2(-dir.y, dir.x);
        float Lu = up.y ? 48.0 : 24.0, Lw = up.z ? 7.0 : 12.0;   // a few metres, stretched along the river
        part *= smoothstep(1.5, 4.0, Lw / max(footprint, 1e-3));   // finer than the pixel: no sparkle, the water just gets its roughness
        for (int k = 0; k < 2; ++k) {
            float ph = frac(time / RF_CYCLE + 0.5 * float(k));
            float w = part * (1.0 - abs(2.0 * ph - 1.0));
            float2 s = wp - r.dir * (r.speedMs * RF_WU_PER_M * RF_CYCLE * ph);
            float2 q = float2(dot(s, dir) / Lu, dot(s, side) / Lw);
            float seed = 17.3 * float(k);
            const float e = 0.15;
            float gu = (rfHeight(q + float2(e, 0.0), seed) - rfHeight(q - float2(e, 0.0), seed)) / (2.0 * e);
            float gw = (rfHeight(q + float2(0.0, e), seed) - rfHeight(q - float2(0.0, e), seed)) / (2.0 * e);
            slope += w * (dir * (gu / Lu) + side * (gw / Lw));
        }
    }
    return slope * (4.0 * strength * (1.0 + 0.6 * bank));
}

// Broken foam: only where the water is fast, along the bank, in short torn streaks that run downstream. 0..1.
float rfBankFoam(float2 wp, RiverLook r, float bank, float shoreDistance, float strength, float time) {
    float fast = smoothstep(0.85, 1.35, r.speedMs) * r.mask;
    if (fast <= 0.0 || strength <= 0.0) return 0.0;
    float ph = frac(time / RF_CYCLE), ph2 = frac(ph + 0.5);
    float2 side = float2(-r.dir.y, r.dir.x);
    float a = rfNoise(float2(dot(wp - r.dir * (r.speedMs * RF_WU_PER_M * RF_CYCLE * ph), r.dir) / 20.0, dot(wp, side) / 3.5));
    float b = rfNoise(float2(dot(wp - r.dir * (r.speedMs * RF_WU_PER_M * RF_CYCLE * ph2), r.dir) / 20.0 + 9.0, dot(wp, side) / 3.5));
    float n = a * (1.0 - abs(2.0 * ph - 1.0)) + b * (1.0 - abs(2.0 * ph2 - 1.0));
    return fast * strength * (1.0 - smoothstep(0.0, 14.0, shoreDistance)) * smoothstep(0.62, 0.82, n) * bank;
}

#endif

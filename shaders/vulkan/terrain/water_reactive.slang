#include "glsl_compat.slang"
#ifndef WATER_REACTIVE_PROFILE
#define WATER_REACTIVE_PROFILE

// The offline regression compiles this exact material arithmetic as C++.
#ifdef __cplusplus
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
namespace mc2::waterreactive {
using glm::float2;
using glm::float3;
using glm::dot;
using glm::length;
using glm::smoothstep;
using glm::clamp;
using glm::max;
using glm::min;
using glm::exp;
using glm::sqrt;
using glm::sin;
using glm::abs;
using glm::float2x2;
using glm::floor;
using glm::fract;
using glm::mix;
using glm::cos;
using glm::pow;
using glm::atan;
#define WR_INLINE inline
#else
#define WR_INLINE
#endif

// The summed slope is clamped to kSlopeMax and the foam weight to kCrestMax by wr_combine.
#ifdef __cplusplus
constexpr float kSlopeMax = 0.60f, kCrestMax = 0.97f;
#else
static const float kSlopeMax = 0.60, kCrestMax = 0.97;
#endif


// MIT-adapted from gokayfem/glsl-studies liquids/lib 07/08 (Hoskins "Hash without Sine" hash, value noise, 4-octave
// fbm). See shaders/PROVENANCE and THIRD_PARTY_NOTICES.md. Shared by the Kelvin wake, the swash and the water swell.
WR_INLINE float gs_hash(float2 p) {
    float3 q = frac(float3(p.x, p.y, p.x) * float3(0.1031f, 0.1030f, 0.0973f));
    q += dot(q, float3(q.y, q.z, q.x) + 33.33f);
    return frac((q.x + q.y) * q.z);
}
WR_INLINE float gs_noise2(float2 p) {
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(gs_hash(i), gs_hash(i + float2(1.0f, 0.0f)), f.x),
               lerp(gs_hash(i + float2(0.0f, 1.0f)), gs_hash(i + float2(1.0f, 1.0f)), f.x), f.y);
}
WR_INLINE float gs_terrain(float2 p) {
    float2x2 m = glsl_mat2(1.62f, 1.19f, -1.19f, 1.62f);
    return 0.54f * gs_noise2(p) + 0.27f * gs_noise2(mul(m, p) + 7.1f) + 0.13f * gs_noise2(mul(m, mul(m, p)) + 19.0f)
         + 0.06f * gs_noise2(mul(m, mul(m, mul(m, p))) - 8.3f);
}

#ifndef __cplusplus
// glsl-studies liquids/lib/08 bubbleWalls: Voronoi F2-F1 border distance (the foam cell walls).
float gs_bubbleWalls(float2 p) {
    float2 cell = floor(p), f = frac(p);
    float d1 = 5.0, d2 = 5.0;
    for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
        float2 id = float2(i, j), q = id + 0.13 + 0.74 * float2(gs_hash(cell + id), gs_hash(cell + id + 19.0)) - f;
        float dd = dot(q, q);
        if (dd < d1) { d2 = d1; d1 = dd; } else d2 = min(d2, dd);
    }
    return sqrt(d2) - sqrt(d1);
}
#endif

// 1087: the rings of one step, of a landing and of a mech standing in the water. The packet of 15 equal waves before
// (glsl-studies 02) was steeper than the slope limit for 1.5 s: 6 or 7 hard rings of one length out to 80 wu. Now two or
// three low rings run out from the foot, grow longer and flatter, and are gone after about a second; the water's noise
// breaks them into arcs. strength (0..1) follows how hard the foot came down, seed tells one step's breaks from the next.
// Returns the radial slope; one ring stays below 0.15, so rings that cross add up without reaching kSlopeMax.
WR_INLINE float wr_stepRing(float2 d, float dist, float age, float radius, float strength, float seed, float pixelWidth) {
    if (age >= 1.25f) return 0.0f;
    float spread = sqrt(radius / 20.0f);
    float lambda = 0.32f * radius * (1.0f + 1.3f * age);   // wave length (wu)
    float x = (dist - 0.6f * radius - 42.0f * spread * age) / (0.75f * lambda);
    if (abs(x) > 3.0f) return 0.0f;
    float amp = 0.14f * strength * exp(-2.0f * age) * (1.0f - smoothstep(0.75f, 1.2f, age))
              * smoothstep(0.2f * radius, 0.6f * radius, dist);
    // The crests run through the packet faster than the packet itself, as on water.
    float phase = 6.2831853f * (dist - 0.6f * radius - 67.0f * spread * age) / lambda;
    float broken = smoothstep(0.25f, 0.75f, gs_noise2(d * (0.55f / lambda) + float2(37.0f * seed, 11.0f * seed)));
    // A ring narrower than a few pixels would alias: fade it instead.
    float keep = smoothstep(2.0f, 5.0f, lambda / max(pixelWidth, 1e-3f));
    return amp * exp(-x * x) * sin(phase) * broken * keep;
}

// glsl-studies liquids/lib/01 impact splash crown. The crown rises above the surface, so the water material takes its
// footprint: the pool ripple slope (poolHeight), the foam of the sheet rim with its fingers, and the shed beads.
WR_INLINE float wr_crownCrest(float a, float height) {
    float phase = 11.0f * a + 0.83f * sin(3.0f * a + 0.6f) + 0.32f * sin(5.0f * a - 0.7f);
    float fingers = pow(0.5f + 0.5f * cos(phase), 2.35f);
    float uneven = 0.54f + 0.27f * sin(4.0f * a + 1.7f) + 0.17f * cos(2.0f * a + 0.4f);
    return height * (0.71f + 0.12f * sin(3.0f * a) + (0.38f + 0.57f * uneven) * fingers);
}
WR_INLINE float wr_crownSheetRadius(float y, float a, float radius, float height) {
    float t = clamp(y / max(height, 0.015f), 0.0f, 1.65f);
    return radius + 0.115f * t * t + 0.030f * exp(-t * 11.0f) + 0.018f * t * cos(11.0f * a + 0.83f * sin(3.0f * a + 0.6f));
}
WR_INLINE float wr_crownPool(float r, float radius, float age, float lift) {
    float x = r - radius;
    float ring = 0.010f * sin(32.0f * x - 19.0f * age) * exp(-((x - 0.24f) / 0.44f) * ((x - 0.24f) / 0.44f));
    float c = r / max(0.1f, radius * 0.82f);
    float cavity = -0.10f * exp(-c * c) * lift;
    float b = x / 0.082f;
    return ring + cavity + 0.045f * exp(-b * b) * lift;
}
WR_INLINE float3 wr_crown(float2 d, float radius, float age, float pixelWidth) {
    float S = 2.0f * radius;
    float2 q = d / S;
    float r = max(length(q), 0.001f), px = pixelWidth / S;
    float t = clamp(age / 2.4f, 0.0f, 1.0f);
    float lift = smoothstep(0.025f, 0.23f, t) * (1.0f - smoothstep(0.48f, 0.91f, t));
    float rad = 0.24f + 0.48f * sqrt(t), height = 0.020f + 0.46f * lift;
    float slope = (wr_crownPool(r + 0.002f, rad, t, lift) - wr_crownPool(r - 0.002f, rad, t, lift)) / 0.004f;
    float a = atan2(q.y, q.x);
    float crest = wr_crownCrest(a, height);
    float rim = wr_crownSheetRadius(crest, a, rad, height);
    float w = 0.030f + 1.2f * px;
    float x = (r - rim) / w;
    float foam = exp(-x * x) * smoothstep(0.025f, 0.19f, lift) * clamp(crest / (1.2f * height), 0.0f, 1.0f);
    // Drops leave the rim on ballistic arcs (the study's eleven beads); seen on the surface as foam flecks.
    for (int j = 0; j < 11; j++) {
        float id = float(j), phase = 6.2831853f * id;
        float aj = phase / 11.0f;
        for (int k = 0; k < 3; k++) aj = (phase - 0.83f * sin(3.0f * aj + 0.6f) - 0.32f * sin(5.0f * aj - 0.7f)) / 11.0f;
        float rnd = gs_hash(float2(id, 23.0f));
        float release = 0.20f + 0.16f * rnd;
        float ageB = t - release;
        if (ageB <= 0.0f || ageB > 0.55f) continue;
        float launchRad = 0.24f + 0.48f * sqrt(release);
        float y0 = wr_crownCrest(aj, 0.48f);
        float y = y0 + 0.019f + ageB * (1.85f + 0.69f * rnd) - 6.5f * ageB * ageB;
        if (y <= 0.025f) continue;
        float dist = wr_crownSheetRadius(y0, aj, launchRad, 0.48f) + ageB * (0.92f + 0.33f * rnd);
        float2 c = float2(cos(aj), sin(aj)) * dist - q;
        float rb = max((0.014f + 0.016f * rnd) * smoothstep(0.0f, 0.030f, ageB), 0.7f * px);
        foam = max(foam, exp(-dot(c, c) / (rb * rb)) * 0.8f);
    }
    return float3(d / max(length(d), 0.001f) * slope, foam);
}

// Compact support also bounds the CPU tile footprint (224 world units).
// XY = normal slope, Z = foam weight; no displacement or history image. `vehicle` is the stamp type: 0 step or landing
// (rings), 1 moving mover (Kelvin wake; standing still: rings), 2 weapon hit on water (splash crown).
WR_INLINE float3 wr_profile(float2 d, float2 velocity, float radius, float age,
                          float vehicle, float pixelWidth, float seed) {
    float dist = length(d);
    if (dist >= 224.0f || age < 0.0f || age >= 3.0f) return float3(0.0f);
    float fade = smoothstep(0.0f, 0.12f, age) * (1.0f - smoothstep(1.2f, 2.8f, age));
    fade *= 1.0f - smoothstep(160.0f, 224.0f, dist);
    // Fade subpixel structure rather than aliasing it at the RTS zoom limit.
    fade *= 1.0f - smoothstep(5.0f, 18.0f, pixelWidth);
    float speed = length(velocity);
    // Stamp type: 0 ring, 1 legacy full wake (look A/C), 2 crown, 3 head (steady V in the mover frame), 4 trail (churn and
    // foam only). Types 3 and 4 carry the smoothed turn rate (+ = left) as the offset of vehicle from its integer, and the
    // per-mover seed in `seed`. Type 0 carries its own seed (0..1) as 0.4 * seed in that offset and its strength in `seed`.
    float ty = floor(vehicle + 0.5f);
    float turn = clamp(vehicle - ty, -0.4f, 0.4f) * 2.5f;
    bool isHead = ty > 2.5f && ty < 3.5f, isTrail = ty > 3.5f;
    if (isHead && speed <= 3.0f) return float3(0.0f);
    if (isTrail) fade = smoothstep(0.0f, 0.35f, age) * (1.0f - smoothstep(1.2f, 2.8f, age)) * (1.0f - smoothstep(160.0f, 224.0f, dist))
                      * (1.0f - smoothstep(5.0f, 18.0f, pixelWidth));
    if (isHead) fade *= smoothstep(3.0f, 14.0f, speed);
    if (ty > 1.5f && ty < 2.5f) {
        float crownFade = 1.0f - smoothstep(160.0f, 224.0f, dist);
        return wr_crown(d, radius, age, pixelWidth) * float3(1.0f, 1.0f, 1.0f)
             * (smoothstep(0.0f, 0.05f, age) * crownFade * (1.0f - smoothstep(5.0f, 18.0f, pixelWidth)));
    }
    if (ty > 0.5f && speed > 3.0f) {
        // Kelvin ship wake, MIT-adapted from gokayfem/glsl-studies liquids/lib/07 (constants verbatim). The mover frame
        // is the study's boat frame (+y forward) in hull units: the study hull is 0.444 long, ours is 2*radius.
        float2 heading = velocity / speed;
        float2 side = float2(-heading.y, heading.x);
        float unit = 4.5f * radius;
        float qx = dot(d, side) / unit, qy = dot(d, heading) / unit;
        float ax = abs(qx), aft = max(-qy, 0.01f), ratio = ax / aft;
        float root = sqrt(max(0.0f, 1.0f - 8.0f * ratio * ratio));
        float k1 = 2.0f * ratio / (1.0f + root), k2 = min(4.0f, (1.0f + root) / max(0.006f, 4.0f * ratio));
        float spd = 30.0f / speed;
        // Study's 33 is g/U^2: wavelength grows with speed squared. The head widens the range so a run is a narrower V.
        float K = 33.0f * clamp(spd * spd, isHead ? 0.10f : 0.25f, 2.5f);
        float c1 = sqrt(1.0f + k1 * k1), c2 = sqrt(1.0f + k2 * k2);
        float modulation = gs_terrain(7.0f * float2(qx, qy) + float2(0.12f * age + 37.0f * seed, 11.0f * seed));
        float pa = K * c1 * (aft - ax * k1) + 1.5f * seed;
        float pb = K * c2 * (aft - ax * k2) + 0.48f * (modulation - 0.5f);
        float pixel = pixelWidth / unit;
        float filterA = exp(-0.12f * pow(K * pixel * (1.0f + k1 * k1), 2.0f));
        float filterB = exp(-0.12f * pow(K * pixel * (1.0f + k2 * k2), 2.0f));
        float fan = smoothstep(0.04f, 0.24f, aft) * (1.0f - smoothstep(0.32f, 0.38f, ratio)) / (1.0f + 0.40f * aft);
        // Analytic gradient of the study's height (stationary phase: the amplitude gradient is dropped).
        float ampA = 0.012f * 33.0f * fan * filterA * cos(pa) * c1;
        float ampB = 0.008f * 33.0f * fan * (0.61f + 0.66f * modulation) * smoothstep(0.08f, 0.31f, ratio) * filterB * cos(pb) * c2;
        // A turning mover leans on its outer arm: that arm is stronger, the inner one weaker.
        float skew = isHead ? clamp(1.0f + 0.45f * turn * (qx < 0.0f ? 1.0f : -1.0f), 0.3f, 1.6f) : 1.0f;
        ampA *= skew; ampB *= skew;
        float hx = -(qx < 0.0f ? -1.0f : 1.0f) * (ampA * k1 + ampB * k2), hy = -(ampA + ampB);
        float2 slope = side * hx + heading * hy;
        // Churn stream and V bow foam lines.
        float af = max(0.0f, -qy - 0.15f);
        float churnWidth = 0.025f + 0.078f * sqrt(af);
        float swirl = qx + 0.034f * sqrt(af) * sin(12.0f * af - 2.8f * age);
        float stirred = exp(-swirl * swirl / (churnWidth * churnWidth)) * exp(-1.3f * af) * smoothstep(0.0f, 0.065f, af);
        float2 f = float2(qx * 48.0f, af * 24.0f - 4.0f * age);
        float turbulent = gs_terrain(f + 2.2f * float2(gs_noise2(f * 0.28f), gs_noise2(f * 0.24f + 3.0f)));
        float bow = exp(-abs(ax - (0.055f + 0.26f * max(0.0f, 0.10f - qy))) / (0.008f + 0.006f * af + 0.7f * pixel))
                  * smoothstep(-0.70f, -0.13f, qy) * (1.0f - smoothstep(0.04f, 0.15f, qy));
        float foam = stirred * smoothstep(0.25f, 0.66f, turbulent) + bow * (0.30f + 0.62f * turbulent);
        if (isHead) foam = bow * (0.30f + 0.62f * turbulent);   // the head carries the V and the bow; the trail carries the churn
        if (isTrail) { foam = stirred * smoothstep(0.25f, 0.66f, turbulent); slope = float2(0.0f); }
        return float3(slope * fade, clamp(1.30f * foam, 0.0f, 0.97f) * fade);
    }
    // Rings: a step (type 0) or a mover standing in the water, which puts a weak ring down every quarter second.
    bool isStep = ty < 0.5f;
    float ring = wr_stepRing(d, dist, age, radius, isStep ? seed : 0.3f, isStep ? turn : seed, pixelWidth);
    return float3(d / max(dist, 0.001f) * (ring * fade), 0.0f);
}

// Smooth saturation (slope 1 at 0, asymptote m): overlapping responses add and then roll off. A hard clamp made flat
// plateaus (the posterized bands) where neighbouring mechs' responses overlapped.
WR_INLINE float wr_soft(float x, float m) { return m * x / sqrt(m * m + x * x); }
// Sum of every stamp's wr_profile -> the slope that perturbs the normal and the foam weight.
WR_INLINE float3 wr_combine(float3 sum) {
    return float3(wr_soft(sum.x, kSlopeMax), wr_soft(sum.y, kSlopeMax), wr_soft(max(sum.z, 0.0f), kCrestMax));
}

#ifdef __cplusplus
} // namespace mc2::waterreactive
#endif
#undef WR_INLINE
#endif

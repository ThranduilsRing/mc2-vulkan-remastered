// SHADERIZE-00 (draft): GPU records for the missile salvo and a CPU mirror of the compute shader's per-thread decomposition.
// WHAT: SalvoGpuInput (64 B, one per drawing salvo) carries mm::SalvoInput with the bolt's sim position already reduced to its
// chord progress; SalvoGpuStyle (32 B) carries the per-salvo presentation scalars drawPacket derives from the model, the class
// style and the trail option; RocketSlot (64 B) is what pass 1 of shaders/vulkan/salvo_expand.comp.slang writes per rocket.
// rocketSlot()/puffSlot()/puffDisc() are the shader's algorithm in C++, built on missile_model_core.h.
// WHY: the CPU loops (salvoRockets, trailPuffs' count/stride passes, weaponbolt_render.cpp's oldest-first draw order) become one
// thread per rocket and one thread per puff slot on the GPU. tests/unit/test_missile_salvo_gpu.cpp proves this decomposition
// BIT-EXACT against the core's own loops on the CPU, so a GPU readback only has to bound transcendental/FMA drift, never order,
// indexing or budget. Render-only: nothing here reads or writes simulation state.
#pragma once

#include <cstddef>
#include <limits>
#include "missile_model_core.h"

namespace mc2::missile_model::gpu {

inline constexpr int kTrailSlots = kMaxPuffs;                       // trailPuffs never returns more than kMaxPuffs
inline constexpr int kMuzzleSlots = 3;                              // muzzlePuffs: at most three
inline constexpr int kSlotsPerRocket = kTrailSlots + kMuzzleSlots;  // 192: fixed slot range per rocket, rocket-major
inline constexpr int kDiscSegments = 8;
inline constexpr int kDiscVerts = 1 + kDiscSegments;                // weaponbolt_render.cpp puffDisc: centre + 8 rim
inline constexpr int kDiscIndices = 3 * kDiscSegments;
inline constexpr float kPuffAlpha = 0.38f;                          // weaponbolt_render.cpp:338
inline constexpr float kSmokeLifeScale = 0.85f;                     // weaponbolt_render.cpp:338
inline constexpr int kFramePuffBudget = 6000;                       // weaponbolt_render.cpp:341

// One drawing salvo, 64 B, std430-compatible (every vec3 is followed by a scalar). Mirrors salvo_expand.comp.slang SalvoInput.
struct SalvoGpuInput {
    float launch[3]; uint32_t seed;
    float aim[3];    uint32_t countFirst;   // count (bits 0-15, clamped 1..kMaxRockets) | firstRocket (bits 16-31)
    float target[3]; float progress;        // salvoProgress(in): the only use of SalvoInput::current, computed by the core itself
    float flight, fan, apex, boost;
};
static_assert(sizeof(SalvoGpuInput) == 64);
static_assert(offsetof(SalvoGpuInput, aim) == 16 && offsetof(SalvoGpuInput, target) == 32 && offsetof(SalvoGpuInput, flight) == 48);

// Per-salvo presentation, 32 B. Mirrors salvo_expand.comp.slang SalvoStyle.
struct SalvoGpuStyle {
    float diameter;      // model.mesh.diameter (body; exhaust and ribbon widths)
    float trailD;        // diameter * styleFor(kind).trailWidth (puff size)
    float smoke;         // styleFor(kind).smokeSeconds * kSmokeLifeScale * trailLook.smokeScale
    float growth;        // trailLook.growth
    float landed;        // FxPacket::missileLanded (always 0 today: drawPacket skips hit bolts)
    uint32_t perRocket;  // puff budget per rocket (weaponbolt_render.cpp:341)
    uint32_t slotBase;   // first rocket slot of this salvo in the frame (salvo index * kMaxRockets)
    uint32_t flags;      // reserved (0)
};
static_assert(sizeof(SalvoGpuStyle) == 32);

// Compute push constants. Mirrors Params in salvo_expand.comp.slang.
struct alignas(16) SalvoGpuParams {
    float camera[4]{};
    float key[4]{};
    uint32_t counts[4]{};
    float ground[4]{};
    float heightMap[4]{};
    uint32_t pass[4]{};
};
static_assert(sizeof(SalvoGpuParams) == 96 && offsetof(SalvoGpuParams, pass) == 80);

// Pass 1 output, 64 B. valid == 0: the rocket has not left the rack (or k >= rockets in this bolt).
struct RocketSlot {
    float pos[3]; float launched;
    float dir[3]; float flight;
    float age; int32_t index; int32_t newest; int32_t stride;   // newest: trail index j of the newest born puff
    int32_t trail; int32_t muzzle; uint32_t valid; uint32_t pad;
};
static_assert(sizeof(RocketSlot) == 64);

inline SalvoGpuInput pack(const SalvoInput& in) {
    SalvoGpuInput g{};
    const int total = std::clamp(in.count, 1, kMaxRockets);
    const int first = std::clamp(in.firstRocket, 0, total - 1);
    for (int a = 0; a < 3; ++a) { g.launch[a] = in.launch[a]; g.aim[a] = in.aim[a]; g.target[a] = in.target[a]; }
    g.seed = in.seed;
    g.countFirst = static_cast<uint32_t>(total) | (static_cast<uint32_t>(first) << 16);
    g.progress = salvoProgress(in);
    g.flight = in.flight; g.fan = in.fan; g.apex = in.apex; g.boost = in.boost;
    return g;
}
// The core's SalvoInput minus `current` (its only reader, salvoProgress, is folded into progress).
inline SalvoInput unpack(const SalvoGpuInput& g) {
    SalvoInput in;
    in.seed = g.seed;
    in.launch = {g.launch[0], g.launch[1], g.launch[2]};
    in.aim = {g.aim[0], g.aim[1], g.aim[2]};
    in.target = {g.target[0], g.target[1], g.target[2]};
    in.count = static_cast<int>(g.countFirst & 0xFFFFu);
    in.firstRocket = static_cast<int>(g.countFirst >> 16);
    in.flight = g.flight; in.fan = g.fan; in.apex = g.apex; in.boost = g.boost;
    return in;
}

// Rockets out of the rack for a salvo, without building them (the CPU still needs the count for the frame puff budget).
inline int launchedRockets(const SalvoGpuInput& g) {
    const SalvoInput in = unpack(g);
    const int total = std::clamp(in.count, 1, kMaxRockets), first = std::clamp(in.firstRocket, 0, total - 1);
    const int n = std::clamp(total - first, 1, kMaxRockets);
    const float step = rippleStep(in, total);
    int w = 0;
    for (int k = 0; k < n; ++k) {
        const float start = step * static_cast<float>(first + k);
        if ((g.progress - start) / std::max(1.0f - start, 1e-4f) > 0.0f) ++w;
    }
    return w;
}
inline uint32_t perRocketBudget(int rocketsDrawnThisFrame) {
    return static_cast<uint32_t>(std::clamp(kFramePuffBudget / std::max(rocketsDrawnThisFrame, 1), 6, kFramePuffBudget));
}

// trailPuffs' loop bound: puffs j = newest, newest - stride, ... younger than smoke, at most kMaxPuffs.
inline int trailCount(float age, float flight, int newest, int stride, float smoke) {
    if (flight <= 0.0f || age < 0.0f) return 0;
    int n = 0;
    for (int j = newest; j >= 0 && n < kMaxPuffs; j -= stride) {
        if (age - puffAgeAt(j) >= smoke) break;
        ++n;
    }
    return n;
}

// Newest puff already born at `flown`: the CPU's `while (puffAgeAt(j + 1) <= flown) ++j` (core :378), bounded for the shader. The table part
// is at most kMaxPuffs - 1 steps; past it the ages are linear (+0.0146 s per puff), so the start is closed form and at most 4 correction steps follow.
inline int newestPuff(float flown) {
    int j = 0;
    while (j < kMaxPuffs - 1 && puffAgeAt(j + 1) <= flown) ++j;
    if (j == kMaxPuffs - 1) {
        j += std::max(static_cast<int>(std::floor((flown - kPuffAge[kMaxPuffs - 1]) / 0.0146f)) - 1, 0);
        for (int c = 0; c < 4 && puffAgeAt(j + 1) <= flown; ++c) ++j;
    }
    return j;
}

// Thread k of pass 1 (one per rocket slot of a salvo). Equals salvoRockets(in)[k] plus the trail plan drawPacket derives.
inline RocketSlot rocketSlot(const SalvoGpuInput& g, const SalvoGpuStyle& st, int k) {
    RocketSlot o{};
    const SalvoInput in = unpack(g);
    const int total = std::clamp(in.count, 1, kMaxRockets), first = std::clamp(in.firstRocket, 0, total - 1);
    const int n = std::clamp(total - first, 1, kMaxRockets);
    if (k < 0 || k >= n) return o;
    const float step = rippleStep(in, total);
    const int i = first + k;
    const float start = step * static_cast<float>(i);
    const float q = (g.progress - start) / std::max(1.0f - start, 1e-4f);
    if (q <= 0.0f) return o;   // start grows with i, so the launched rockets are a prefix: slot k == salvoRockets()[k]
    const glm::vec3 pos = rocketAt(in, i, q);
    const glm::vec3 ahead = rocketAt(in, i, std::min(q + 0.004f, 1.0f)) - pos;
    const glm::vec3 chord = in.aim - in.launch;
    const glm::vec3 d = glm::length(ahead) > 1e-3f ? ahead : chord;
    const glm::vec3 dir = glm::length(d) > 1e-6f ? glm::normalize(d) : glm::vec3(1.0f, 0.0f, 0.0f);
    for (int a = 0; a < 3; ++a) { o.pos[a] = pos[a]; o.dir[a] = dir[a]; }
    o.launched = q;
    o.flight = in.flight * (1.0f - start);
    o.age = q * o.flight;
    o.index = i;
    o.valid = 1u;
    // Puff plan (weaponbolt_render.cpp:547-557): muzzle bloom, then the budget pass (stride 1) and the drawn stride.
    o.muzzle = (st.landed != 0.0f || o.age < 0.0f || o.age >= kMuzzleSeconds) ? 0 : kMuzzleSlots;
    const float age = o.age + st.landed;
    const float flown = std::min(age, o.flight);
    const int j = newestPuff(flown);
    o.newest = j;
    const int t0 = trailCount(age, o.flight, j, 1, st.smoke);
    const int per = std::clamp(static_cast<int>(st.perRocket), 1, std::numeric_limits<int>::max());
    o.stride = std::clamp((t0 + per - 1) / per, 1, std::numeric_limits<int>::max());
    o.trail = trailCount(age, o.flight, j, o.stride, st.smoke);
    return o;
}

// Thread s of pass 2 (kSlotsPerRocket per rocket), in drawPacket's draw order: trail oldest first, then the muzzle bloom.
// Returns false for an empty slot (the shader writes a degenerate disc there).
inline bool puffSlot(const SalvoGpuInput& g, const SalvoGpuStyle& st, const RocketSlot& r, int s, Puff& p) {
    if (!r.valid || s < 0) return false;
    const SalvoInput in = unpack(g);
    if (s < r.trail) {   // trailPuffs body, puff number t-1-s of the newest-first list
        const int j = r.newest - (r.trail - 1 - s) * r.stride;
        const float age = r.age + st.landed;
        const float since = age - puffAgeAt(j);
        const uint32_t k = in.seed * 7919u + static_cast<uint32_t>(r.index) * 613u + static_cast<uint32_t>(j) * 31u;
        const uint32_t gg = in.seed * 7919u + static_cast<uint32_t>(r.index) * 613u + static_cast<uint32_t>(j / 5) * 131u;
        const glm::vec3 h(hash01(k), hash01(gg + 104729u), hash01(gg + 1299709u));
        p.pos = rocketAt(in, r.index, puffAgeAt(j) / r.flight);
        p.radius = puffRadius(since, st.trailD, st.growth) * (0.8f + 0.4f * hash01(gg)) * (0.92f + 0.16f * h.x);
        p.alpha = std::pow(1.0f - since / st.smoke, 1.5f);
        p.warm = std::max(0.0f, 1.0f - since / 0.03f);
        p.id = k;
        p.drift = glm::vec3(1.0f - 2.0f * h.y, 1.0f - 2.0f * h.z, 0.55f) * since;
        return true;
    }
    if (s < r.trail + r.muzzle) {   // muzzlePuffs body
        const int j = s - r.trail;
        const float age = r.age;
        const float diameter = st.trailD;
        const glm::vec3 dir(r.dir[0], r.dir[1], r.dir[2]);
        const uint32_t k = in.seed * 31u + static_cast<uint32_t>(r.index) * 613u + static_cast<uint32_t>(j) * 7919u;
        const glm::vec3 h(hash01(k), hash01(k + 7u), hash01(k + 13u));
        p.pos = in.launch + glm::vec3(h.x - 0.5f, h.y - 0.5f, (h.z - 0.5f) * 0.5f) * diameter;
        p.radius = diameter * (0.9f + 4.0f * age / kMuzzleSeconds) * (0.8f + 0.4f * h.x);
        p.alpha = 1.0f - age / kMuzzleSeconds;
        p.warm = std::max(0.0f, 1.0f - age / 0.08f);
        p.id = k;
        p.drift = glm::vec3(h.y - 0.5f, h.z - 0.5f, 0.6f) * (3.0f * age) + dir * (6.0f * age);
        return true;
    }
    return false;
}
inline float puffWiden(const RocketSlot& r, int s) { return s < r.trail ? 1.0f + 0.5f * static_cast<float>(r.stride - 1) : 1.0f; }

// One disc in MC2 world space (the shader converts to render space on write). Port of the puffDisc lambda,
// weaponbolt_render.cpp:479-544, with the terrain height passed in (CPU: land->getTerrainElevation; GPU: height texture).
struct DiscVertex { glm::vec3 pos; glm::vec4 col; glm::vec2 uv; };
inline bool puffDisc(const Puff& p, float widen, float ground, const glm::vec3& cam, const glm::vec3& key, DiscVertex out[kDiscVerts]) {
    constexpr float kXY[kDiscSegments][2] = {{1.0f, 0.0f}, {0.70710678f, 0.70710678f}, {0.0f, 1.0f}, {-0.70710678f, 0.70710678f},
        {-1.0f, 0.0f}, {-0.70710678f, -0.70710678f}, {0.0f, -1.0f}, {0.70710678f, -0.70710678f}};
    const glm::vec3 up(0.0f, 0.0f, 1.0f);
    const float radius = p.radius * widen;
    glm::vec3 c = p.pos + p.drift;
    const float fade = std::clamp((c.z - ground) / radius + 1.0f, 0.0f, 1.0f);
    c.z = std::max(c.z, ground + 0.55f * radius);
    const float alpha = kPuffAlpha * p.alpha * fade;
    const glm::vec3 toCam = cam - c;
    const float dist = glm::length(toCam);
    if (dist < 1e-3f || alpha <= 0.004f) return false;
    const glm::vec3 v = toCam / dist;
    glm::vec3 right = glm::cross(up, v);
    right = glm::length(right) < 1e-3f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(right);
    const glm::vec3 upv = glm::cross(v, right);
    const float age01 = 1.0f - std::pow(std::max(p.alpha, 0.0f), 1.0f / 1.5f);
    const glm::vec2 wind(glm::dot(p.drift, right), glm::dot(p.drift, upv));
    const float theta = (glm::length(wind) > 1e-3f ? std::atan2(wind.y, wind.x) : 6.2831853f * hash01(p.id * 5u + 1u)) +
        0.6f * (hash01(p.id * 13u + 5u) - 0.5f);
    const float stretch = std::sqrt(1.0f + 0.45f * age01 * (0.5f + hash01(p.id * 17u + 9u)));
    const float ct = std::cos(theta), stn = std::sin(theta);
    const glm::vec3 major = (right * ct + upv * stn) * stretch, minor = (right * -stn + upv * ct) / stretch;
    const glm::vec2 l(glm::dot(key, right), glm::dot(key, upv));
    const glm::vec3 tint = glm::mix(glm::vec3(1.25f, 1.25f, 1.27f), glm::vec3(1.3f, 0.98f, 0.75f), p.warm * 0.8f) * (0.9f + 0.2f * hash01(p.id * 7u + 3u));
    const auto shade = [&](float nl) { return tint * (0.60f + 0.32f * std::max(0.0f, nl)); };
    const float seedU = 4.0f * static_cast<float>(p.id & 63u), seedV = 4.0f * static_cast<float>((p.id >> 6) & 63u);
    out[0] = {c, glm::vec4(shade(glm::dot(key, v)), alpha), {seedU, seedV}};
    for (int s = 0; s < kDiscSegments; ++s) {
        const float X = kXY[s][0], Y = kXY[s][1];
        const float lump = 1.0f + 0.3f * (2.0f * hash01(p.id * 31u + static_cast<unsigned>(s)) - 1.0f);
        out[s + 1] = {c + (major * X + minor * Y) * (radius * lump), glm::vec4(shade((X * ct - Y * stn) * l.x + (X * stn + Y * ct) * l.y), 0.0f),
                      {seedU + X * lump, seedV + Y * lump}};
    }
    return true;
}

}  // namespace mc2::missile_model::gpu

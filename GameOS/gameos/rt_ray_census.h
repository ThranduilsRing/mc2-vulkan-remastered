// rt_ray_census.h -- PERF-52 ray census (queue 155): the counter layout shared with shaders/vulkan/include/rt_ray_census.glsl and the
// log line the host prints from it. Vulkan-free and header-only (tests/unit/test_rt_ray_census.cpp); the buffer, the binding (16 of the
// sun set) and the readback live in vk_rt_scene.cpp behind the build option MC2_RT_RAY_CENSUS (default OFF: nothing here is used then).
// scripts/tests/test_rt_ray_census_slots.py pins the slot numbers of this header against the GLSL defines.
#ifndef MC2_RT_RAY_CENSUS_H
#define MC2_RT_RAY_CENSUS_H

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace mc2vk::rt::census {

enum Slot : uint32_t {
    kPixels = 0,           // RT_CENSUS_PIXELS
    kNdotLSkip = 1,        // RT_CENSUS_NDOTL_SKIP
    kCeilSkip = 2,         // RT_CENSUS_CEIL_SKIP
    kSunCacheHit = 3,      // RT_CENSUS_SUN_CACHE_HIT
    kSunRing = 4,          // RT_CENSUS_SUN_RING
    kSunRingRays = 5,      // RT_CENSUS_SUN_RING_RAYS
    kSunRingCeilOut = 6,   // RT_CENSUS_SUN_RING_CEIL_OUT
    kSunSingleRay = 7,     // RT_CENSUS_SUN_SINGLE_RAY
    kMoverRay = 8,         // RT_CENSUS_MOVER_RAY
    kTreeRay = 9,          // RT_CENSUS_TREE_RAY
    kTreeFloorSkip = 10,   // RT_CENSUS_TREE_FLOOR_SKIP
    kLampCall = 11,        // RT_CENSUS_LAMP_CALL
    kLampShortSkip = 12,   // RT_CENSUS_LAMP_SHORT_SKIP
    kLampPropRays = 13,    // RT_CENSUS_LAMP_PROP_RAYS
    kLampMoverRays = 14,   // RT_CENSUS_LAMP_MOVER_RAYS
    kLampUnblocked = 15,   // RT_CENSUS_LAMP_UNBLOCKED
};
inline constexpr uint32_t kSlots = 16;    // RT_CENSUS_SLOTS
inline constexpr uint32_t kPasses = 2;    // RT_CENSUS_PASSES: 0 terrain patches, 1 ShadowResolve
inline constexpr uint32_t kWords = kSlots * kPasses;
inline constexpr uint32_t kBinding = 16;  // the sun set's binding for the counter buffer (after the bake's 14 / 15)

inline constexpr std::array<std::string_view, kSlots> kSlotNames = {
    "pixels", "ndotl_skip", "ceil_skip", "sun_cache_hit", "sun_ring", "sun_ring_rays", "sun_ring_ceil_out", "sun_single_ray",
    "mover_ray", "tree_ray", "tree_floor_skip", "lamp_call", "lamp_short_skip", "lamp_prop_rays", "lamp_mover_rays", "lamp_unblocked"};
inline constexpr std::array<std::string_view, kPasses> kPassNames = {"terrain", "shadow_resolve"};

constexpr uint32_t wordIndex(uint32_t pass, uint32_t slot) { return pass * kSlots + slot; }

// Counters never reset on the GPU; a window is the unsigned (wrap-safe) delta of two snapshots. Per-frame value = delta / frames.
constexpr uint32_t delta(uint32_t now, uint32_t before) { return now - before; }

// One log line per pass for a window of `frames` frames: "pass=terrain frames=N pixels=... tree_ray=..." with per-frame averages
// (integer, rounded down) of every slot. Empty when the spans are short, the pass is out of range or frames is 0.
inline std::string formatWindow(uint32_t pass, std::span<const uint32_t> now, std::span<const uint32_t> before, uint64_t frames) {
    if (pass >= kPasses || frames == 0 || now.size() < kWords || before.size() < kWords) return {};
    std::string out = "pass=";
    out += kPassNames[pass];
    out += " frames=" + std::to_string(frames);
    for (uint32_t s = 0; s < kSlots; ++s) {
        const uint32_t w = wordIndex(pass, s);
        out += ' ';
        out += kSlotNames[s];
        out += '=';
        out += std::to_string(static_cast<uint64_t>(delta(now[w], before[w])) / frames);
    }
    return out;
}

}  // namespace mc2vk::rt::census

#endif  // MC2_RT_RAY_CENSUS_H

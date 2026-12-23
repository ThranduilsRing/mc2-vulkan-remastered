// PERF-52 ray census (queue 155): the counter layout shared with rt_ray_census.glsl and the per-window log line (rt_ray_census.h).
// Header-only, no Vulkan. The slot numbers themselves are pinned against the GLSL defines by scripts/tests/test_rt_ray_census_slots.py.
#include "doctest.h"

#include <array>
#include <cstdint>
#include <ostream>  // doctest stringifies the std::string_view comparisons
#include <string>

#include "rt_ray_census.h"

namespace census = mc2vk::rt::census;

TEST_CASE("rt ray census/layout: slots per pass, word index, binding after the bake's 14/15") {
    CHECK(census::kSlots == 25);
    CHECK(census::kPasses == 3);
    CHECK(census::kWords == 75);
    CHECK(census::kBinding == 16);
    CHECK(census::wordIndex(0, census::kPixels) == 0);
    CHECK(census::wordIndex(1, census::kPixels) == 25);
    CHECK(census::wordIndex(1, census::kLampUnblocked) == 40);
    CHECK(census::wordIndex(2, census::kTreeHardBlocked) == 73);
    CHECK(census::wordIndex(2, census::kSunRingCutoutRays) == 74);
    CHECK(census::kSlotNames[census::kSunRingCutoutRays] == "sun_ring_cutout_rays");
    CHECK(census::kSlotNames[census::kTreeRay] == "tree_ray");
    CHECK(census::kPassNames[1] == "shadow_resolve");
}

TEST_CASE("rt ray census/window: per-frame averages of the delta, per pass") {
    std::array<uint32_t, census::kWords> before{}, now{};
    now[census::wordIndex(0, census::kPixels)] = 1000;
    now[census::wordIndex(0, census::kTreeRay)] = 400;
    now[census::wordIndex(1, census::kTreeRay)] = 77;   // the other pass never leaks into pass 0
    before[census::wordIndex(0, census::kPixels)] = 200;
    const std::string line = census::formatWindow(0, now, before, 4);
    CHECK(line.rfind("pass=terrain frames=4 pixels=200 ", 0) == 0);
    CHECK(line.find(" tree_ray=100 ") != std::string::npos);
    CHECK(line.find("=19") == std::string::npos);
    const std::string resolve = census::formatWindow(1, now, before, 7);
    CHECK(resolve.find("pass=shadow_resolve frames=7 ") == 0);
    CHECK(resolve.find(" tree_ray=11 ") != std::string::npos);
}

TEST_CASE("rt ray census/window: counters wrap without a huge delta") {
    std::array<uint32_t, census::kWords> before{}, now{};
    before[census::wordIndex(0, census::kSunRingRays)] = 0xFFFFFFF0u;
    now[census::wordIndex(0, census::kSunRingRays)] = 0x10u;   // wrapped: 0x20 rays in the window
    CHECK(census::formatWindow(0, now, before, 2).find(" sun_ring_rays=16 ") != std::string::npos);
}

TEST_CASE("rt ray census/window: invalid input gives no line") {
    std::array<uint32_t, census::kWords> a{};
    std::array<uint32_t, 3> shortSpan{};
    CHECK(census::formatWindow(3, a, a, 1).empty());
    CHECK(!census::formatWindow(2, a, a, 1).empty());   // the tree pass (TT-0)
    CHECK(census::formatWindow(0, a, a, 0).empty());
    CHECK(census::formatWindow(0, shortSpan, a, 1).empty());
}

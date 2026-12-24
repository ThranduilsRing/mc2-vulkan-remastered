#include "doctest.h"
#include "../../RenderCore/water_reactive.h"
#include "../../RenderCore/water_rocks.h"
#include "../../GameOS/gameos/vulkan_shadow_island_live.h"   // Mc2ShadowGeomFeed
#include "../../mclib/water_wake.h"
#include "../../shaders/include/water_reactive.hglsl"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <vector>

using namespace mc2::waterreactive;

TEST_CASE("WaterReactive/destroyed wet vehicles sink visually while live and dry units stay put") {
    CHECK(wreckSinkDepth(0, true, true, 0.5f, 20) == 4.0f);
    CHECK(wreckSinkDepth(39, true, true, 1.0f, 20) == 40.0f);
    CHECK(wreckSinkDepth(0, true, true, 20.0f, 1) == 32.0f);
    CHECK(wreckSinkDepth(4, false, true, 1.0f, 20) == 0.0f);
    CHECK(wreckSinkDepth(4, true, false, 1.0f, 20) == 0.0f);
    CHECK(wreckSinkDepth(4, true, true, 0.0f, 20) == 4.0f);
}

TEST_CASE("WaterReactive/only live moving units emit and death leaves rings to fade") {
    CHECK(shouldEmit(true, 2, 0));
    CHECK(shouldEmit(true, -2, 0));
    CHECK_FALSE(shouldEmit(false, 20, 0)); // destroyed, disabled or shut down
    CHECK_FALSE(shouldEmit(true, 0, 0));
    CHECK_FALSE(shouldEmit(true, 0.5f, 0.5f));
    Buffer b;
    b.submit(1, 1, 0, 0, 20, shouldEmit(true, 2, 0), true, true);
    b.submit(1, 1.5f, 1, 0, 20, shouldEmit(false, 2, 0), true, true);
    CHECK(b.takeStats().emitted == 1);
    CHECK(b.size() == 1);
    GpuFrame gpu;
    b.snapshot(2, gpu);
    CHECK(gpu.stamps[0].positionRadiusAge[3] == doctest::Approx(1));
    b.advance(4);
    CHECK(b.size() == 0);
}

TEST_CASE("WaterReactive/wet visible sources only and hidden history removal") {
    Buffer b;
    b.submit(1, 1, 0, 0, 20, false, true, false);
    b.submit(2, 1, 0, 0, 20, true, false, false);
    CHECK(b.size() == 0);
    b.submit(1, 1, 0, 0, 20, true, true, false);
    CHECK(b.size() == 1);
    b.submit(1, 1.1f, 0, 0, 20, true, false, false);
    CHECK(b.size() == 0);
    b.submit(1, 1.2f, 0, 0, 20, true, true, false);
    b.submit(1, 1.3f, 0, 0, 20, false, true, false);
    CHECK(b.size() == 1); // A dry exit leaves the last ring to fade.
    b.advance(4.21f);
    CHECK(b.size() == 0);
}

TEST_CASE("WaterReactive/capacity drops oldest and tile lists keep newest") {
    Buffer b;
    for (uintptr_t i = 1; i <= kCapacity + 5; ++i)
        b.submit(i, 1, static_cast<float>(i), -1, 20, true, true, false);
    CHECK(b.size() == kCapacity);
    GpuFrame gpu;
    b.snapshot(1.25f, gpu);
    CHECK(gpu.stamps[0].positionRadiusAge[0] == 6);
    CHECK(gpu.stamps[127].positionRadiusAge[0] == 133);
    CHECK(gpu.stamps[0].positionRadiusAge[3] == doctest::Approx(0.25));
    const auto t = tile(0, -1);
    CHECK(gpu.counts[t] == kPerTile);
    CHECK(gpu.indices[t * kPerTile] == kCapacity - kPerTile);
    for (uint32_t i = 0; i < kTiles; ++i) {
        REQUIRE(gpu.counts[i] <= kPerTile);
        for (uint32_t j = 0; j < gpu.counts[i]; ++j)
            CHECK(gpu.indices[i * kPerTile + j] < kCapacity);
    }
    CHECK(gpu.counts[tile(10, 10)] == 0);
}

TEST_CASE("WaterReactive/three standing mechs keep every live ring in every tile they touch (no tile-edge cut)") {
    // Owner 2026-11-10: the outer rings ended in a straight line along a tile edge. Three standing mechs emit a stamp every
    // 0.55 s for 3 s each (~6 per mech); with 8 slots per tile the oldest were dropped per tile, differently per neighbour.
    Buffer b;
    const float ys[3] = {4015.0f, 4050.0f, 4096.0f};
    for (int step = 0; step <= 30; ++step)
        for (int m = 0; m < 3; ++m)
            b.submit(m + 1, 1.0f + step * 0.1f, 256.0f, ys[m], 13, true, true, false);
    GpuFrame gpu;
    b.snapshot(4.0f, gpu);
    const uint32_t live = b.size();
    CHECK(live >= 15);
    for (int ty = 15; ty <= 16; ++ty)
        CHECK(gpu.counts[tile(1, ty)] == live); // every live stamp reaches both tile rows around y=4096
}

TEST_CASE("WaterReactive/cadence velocity reset invalid input and stationary rings") {
    Buffer b;
    b.submit(1, 1, 0, 0, 20, true, true, true);
    for (int i = 1; i <= 4; ++i)
        b.submit(1, 1 + i * 0.1f, i * 5.0f, 0, 20, true, true, true);
    CHECK(b.size() == 2);
    GpuFrame gpu;
    b.snapshot(1.4f, gpu);
    CHECK(gpu.stamps[1].velocityType[0] == doctest::Approx(50));
    b.submit(1, 1.5f, 2000, 0, 20, true, true, true);
    CHECK(b.size() == 2); // Teleport emits no stretched connecting wake.
    b.submit(2, 1.5f, std::numeric_limits<float>::infinity(), 0, 20, true, true, false);
    CHECK(b.size() == 2);
    b.advance(0); // Replay/mission clock reset.
    CHECK(b.size() == 0);
    b.submit(1, 0, 0, 0, 20, true, true, false);
    for (int i = 1; i <= 7; ++i)
        b.submit(1, i * 0.1f, 0, 0, 20, true, true, false);
    CHECK(b.size() == 2);
    b.clear();
    b.snapshot(1, gpu);
    CHECK(b.size() == 0);
    for (const auto n : gpu.counts) CHECK(n == 0);
}

namespace {
// The strongest slope of one ring stamp (type 0 + 0.4 seed, strength in w) over a fan of directions and radii.
float ringPeak(float radius, float age, float strength, float seed, float pixel = 1.0f, float from = 0.0f, float to = 224.0f) {
    float best = 0.0f;
    for (int a = 0; a < 48; ++a)
        for (float r = from; r < to; r += 0.5f) {
            const glm::vec2 d = r * glm::vec2(std::cos(a * 0.1309f), std::sin(a * 0.1309f));
            best = std::max(best, glm::length(wr_profile(d, glm::vec2(0), radius, age, 0.4f * seed, pixel, strength)));
        }
    return best;
}
}

TEST_CASE("WaterReactive/shared shader step ring support radial age and pixel fade") {
    const auto sample = [](glm::vec2 p, float age, float pixel = 1.0f) {
        return wr_profile(p, glm::vec2(0), 20, age, 0.2f, pixel, 1.0f);
    };
    CHECK(glm::length(sample({500, 0}, 0.4f)) == 0);
    CHECK(glm::length(sample({30, 0}, 3)) == 0);
    CHECK(glm::length(sample({30, 0}, 0)) == 0);
    CHECK(ringPeak(20, 0.4f, 1.0f, 0.5f, 20.0f) == 0);
    CHECK(ringPeak(20, 0.4f, 1.0f, 0.5f) > 0.02f);
    for (float r = 1.0f; r < 80.0f; r += 0.5f)
        for (const glm::vec2 dir : {glm::vec2(1, 0), glm::vec2(0.6f, -0.8f)}) {
            const auto v = sample(r * dir, 0.4f);
            CHECK(std::abs(v.x * dir.y - v.y * dir.x) < 1e-5f);   // radial
            CHECK(v.z == 0.0f);                                    // no foam
        }
    CHECK(std::isfinite(sample({0, 0}, 0.4f).x));
    CHECK(ringPeak(20, 0.4f, 0.0f, 0.5f) == 0);                   // no strength, no ring
}

TEST_CASE("WaterReactive/shared shader vehicle wake trails velocity and mirrors") {
    const glm::vec2 v(80, 0);
    // Inside the Kelvin cone (ratio < 1/sqrt(8)); the study's noise modulation is not mirrored, so only signs mirror.
    const auto ring = wr_profile({-60, 10}, v, 20, 0.5f, 0, 1);
    const auto left = wr_profile({-60, 10}, v, 20, 0.5f, 1, 1);
    const auto right = wr_profile({-60, -10}, v, 20, 0.5f, 1, 1);
    CHECK(glm::length(left - ring) > 0.001f);
    CHECK(std::isfinite(left.x + left.y + left.z + right.x + right.y + right.z));
    CHECK(left.z >= 0.0f);
    const auto ahead = wr_profile({60, 35}, v, 20, 0.5f, 1, 1);
    CHECK(glm::length(ahead) == 0);   // nothing ahead of the bow
    const auto reverse = wr_profile({60, 10}, -v, 20, 0.5f, 1, 1);
    CHECK(glm::length(reverse) > 0.001f);
}

TEST_CASE("WaterReactive/frozen clock keeps stamps at age zero where the profile is invisible, and stats count the chain") {
    // The visual-capture sweep pauses scenarioTime: a stamp emitted at the pose never ages, and age 0 is faded to nothing.
    mc2::waterreactive::Buffer buffer;
    for (int frame = 0; frame < 120; ++frame)
        buffer.submit(0x10, 10.0f, 256, 4096, 13, true, true, false);
    mc2::waterreactive::GpuFrame frozen;
    buffer.snapshot(10.0f, frozen);
    CHECK(buffer.size() == 1);
    CHECK(frozen.stamps[0].positionRadiusAge[3] == 0);
    const auto& w = frozen.stamps[0].velocityType;
    CHECK(glm::length(wr_profile({20, 0}, {0, 0}, 13, 0, w[2], 1, w[3])) == 0);
    buffer.snapshot(10.4f, frozen);
    CHECK(ringPeak(13, 0.4f, w[3], w[2] / 0.4f) > 0.001f);
    const auto st = buffer.takeStats();
    CHECK(st.submits == 120);
    CHECK(st.wet == 120);
    CHECK(st.vis == 120);
    CHECK(st.wetVisible == 120);
    CHECK(st.emitted == 1);
    CHECK(buffer.takeStats().submits == 0);
}

TEST_CASE("WaterReactive/1087 one step over its life: low, two or three rings, gone by 70 wu and 1.3 s") {
    // Owner 12-22 "these rings looks bad": the packet before was squeezed flat at the slope limit for 1.5 s, 25 to 30 degrees steep,
    // 7 rings of one length out to about 80 wu (E:/mc2-live/proofs/1087-step-rings/ring.py). A run's step at the stamp radius of 20 wu.
    float steepest = 0.0f, far = 0.0f, late = 0.0f;
    int rings = 0;
    for (float age = 0.0f; age < 3.0f; age += 0.02f)
        for (int a = 0; a < 16; ++a) {
            const glm::vec2 dir(std::cos(a * 0.3927f), std::sin(a * 0.3927f));
            float prev2 = 0.0f, prev = 0.0f;
            int crests = 0;
            for (float r = 0.0f; r < 224.0f; r += 0.25f) {
                const auto v = wr_profile(r * dir, glm::vec2(0), 20, age, 0.4f * 0.37f, 1.0f, 1.0f);
                const float s = glm::dot(glm::vec2(v), dir);
                steepest = std::max(steepest, std::abs(s));
                if (r > 70.0f) far = std::max(far, std::abs(s));
                if (age > 1.3f) late = std::max(late, std::abs(s));
                if (prev > prev2 && prev >= s && prev > 0.03f) ++crests;   // a ring steeper than 0.03
                prev2 = prev; prev = s;
            }
            rings = std::max(rings, crests);
        }
    CHECK(steepest <= 0.15f);
    CHECK(steepest >= 0.06f);   // still there
    CHECK(rings >= 1);
    CHECK(rings <= 3);
    CHECK(far < 0.02f);
    CHECK(late < 0.02f);
    // A walk is weaker than a run; the rings grow flatter as they run out.
    CHECK(ringPeak(20, 0.2f, Buffer::stepStrength(Buffer::Gait::Walk), 0.37f) < 0.7f * ringPeak(20, 0.2f, Buffer::stepStrength(Buffer::Gait::Run), 0.37f));
    CHECK(ringPeak(20, 0.7f, 1.0f, 0.37f) < 0.5f * ringPeak(20, 0.15f, 1.0f, 0.37f));
    // Every stamp radius stays as low, and nothing of it reaches the end of the tile footprint.
    for (const float radius : {8.0f, 40.0f}) {
        CHECK(ringPeak(radius, 0.15f, 1.0f, 0.37f) <= 0.15f);
        CHECK(ringPeak(radius, 0.5f, 1.0f, 0.37f, 1.0f, 150.0f) == 0);
    }
}

TEST_CASE("WaterReactive/1087 a step's rings are broken arcs, not a full circle") {
    // At the radius where the ring is steepest, a good share of the directions shows almost nothing of it.
    for (const float seed : {0.1f, 0.37f, 0.8f}) {
        const float age = 0.3f;
        const auto at = [&](float r, int a) {
            return glm::length(wr_profile(r * glm::vec2(std::cos(a * 0.0982f), std::sin(a * 0.0982f)), glm::vec2(0), 20, age, 0.4f * seed, 1, 1));
        };
        float bestR = 0.0f, best = 0.0f;
        for (float r = 0.0f; r < 80.0f; r += 0.25f)
            for (int a = 0; a < 64; ++a)
                if (at(r, a) > best) { best = at(r, a); bestR = r; }
        int faint = 0;
        for (int a = 0; a < 64; ++a) {
            float here = 0.0f;
            for (float r = bestR - 4.0f; r <= bestR + 4.0f; r += 0.25f) here = std::max(here, at(r, a));
            faint += here < 0.25f * best;
        }
        CHECK(faint >= 6);
    }
}

TEST_CASE("WaterReactive/1087 two mechs running side by side: their rings add up below 0.3") {
    // Two mechs 40 wu apart run east at 70 wu/s, a foot down every 0.3 s for each, the feet 8 wu either side of the mech.
    Buffer b;
    b.setMode(1);
    const auto kA = uintptr_t{0x10}, kB = uintptr_t{0x20};
    float worst = 0.0f;
    int foot = 0;
    for (int frame = 0; frame <= 150; ++frame) {
        const float now = 1.0f + frame / 30.0f, x = 70.0f * (now - 1.0f);
        b.submit(kA, now, x, 0.0f, 20, true, true, true);
        b.submit(kB, now, x - 6.0f, 40.0f, 20, true, true, true);
        if (frame % 9 == 0) {
            const float side = (foot++ % 2) ? 8.0f : -8.0f;
            b.submitFootPlant(now, x + 10.0f, side, 20, Buffer::Gait::Run);
            b.submitFootPlant(now, x + 4.0f, 40.0f - side, 20, Buffer::Gait::Run);
        }
        if (frame < 60 || frame % 10) continue;
        GpuFrame gpu;
        b.snapshot(now, gpu);
        for (float py = -60.0f; py <= 100.0f; py += 1.5f)
            for (float px = x - 150.0f; px <= x + 60.0f; px += 1.5f) {
                glm::vec3 sum(0.0f);
                for (uint32_t i = 0; i < b.size(); ++i) {
                    const auto& st = gpu.stamps[i];
                    if (std::floor(st.velocityType[2] + 0.5f) != 0.0f) continue;   // the rings only: the V and the trail stay as they are
                    sum += wr_profile(glm::vec2(px, py) - glm::vec2(st.positionRadiusAge[0], st.positionRadiusAge[1]),
                                      glm::vec2(st.velocityType[0], st.velocityType[1]), st.positionRadiusAge[2], st.positionRadiusAge[3],
                                      st.velocityType[2], 1.0f, st.velocityType[3]);
                }
                worst = std::max(worst, glm::length(glm::vec2(sum)));
            }
    }
    CHECK(worst > 0.05f);
    CHECK(worst <= 0.3f);
}

TEST_CASE("WaterReactive/1087 a mech standing in the water rings weaker than a walking step") {
    // The key only seeds the noise that breaks the ring. Fixed keys, not addresses: with an address the one line sampled here
    // lay in a gap of the noise in some runs (main 207c81491d). Some seeds may leave a gap on it, not all of them.
    float worst = 0.0f;
    for (uintptr_t key = 0x10; key <= 0x100; key += 0x10) {
        Buffer b;
        b.setMode(1);
        for (int frame = 0; frame <= 120; ++frame) {
            const float now = 1.0f + frame / 30.0f;
            b.submit(key, now, 0.0f, 0.0f, 20, true, true, true);
            if (frame < 45 || frame % 5) continue;
            GpuFrame gpu;
            b.snapshot(now, gpu);
            for (float py = 0.0f; py <= 60.0f; py += 0.5f) {
                glm::vec3 sum(0.0f);
                for (uint32_t i = 0; i < b.size(); ++i) {
                    const auto& st = gpu.stamps[i];
                    sum += wr_profile(glm::vec2(0.0f, py) - glm::vec2(st.positionRadiusAge[0], st.positionRadiusAge[1]),
                                      glm::vec2(st.velocityType[0], st.velocityType[1]), st.positionRadiusAge[2], st.positionRadiusAge[3],
                                      st.velocityType[2], 1.0f, st.velocityType[3]);
                }
                worst = std::max(worst, glm::length(glm::vec2(sum)));
            }
        }
    }
    CHECK(worst > 0.003f);
    CHECK(worst < ringPeak(20, 0.15f, Buffer::stepStrength(Buffer::Gait::Walk), 0.37f));
}

TEST_CASE("WaterReactive/1087 the C++ copy of the ring and profile is the shader's text") {
    // The tests above compile shaders/include/water_reactive.hglsl; the game draws shaders/vulkan/terrain/water_reactive.slang.
    const auto root = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
    const auto read = [](const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        std::string s(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>{});
        std::erase(s, '\r');   // a CRLF checkout compares the same text
        return s;
    };
    const auto region = [](const std::string& s) {
        const auto a = s.find("WR_INLINE float wr_stepRing");
        const auto b = a == std::string::npos ? a : s.find("\n#ifdef __cplusplus\n", a);
        return b == std::string::npos ? std::string() : s.substr(a, b - a);
    };
    std::string shader = region(read(root / "shaders/vulkan/terrain/water_reactive.slang"));
    const std::string copy = region(read(root / "shaders/include/water_reactive.hglsl"));
    REQUIRE(!shader.empty());
    REQUIRE(!copy.empty());
    for (const auto& [from, to] : {std::pair<std::string, std::string>{"float2x2", "mat2"}, {"float2", "vec2"}, {"float3", "vec3"}, {"atan2(", "atan("}})
        for (auto at = shader.find(from); at != std::string::npos; at = shader.find(from, at + to.size()))
            shader.replace(at, from.size(), to);
    CHECK(shader == copy);
}

TEST_CASE("WaterReactive/splash crown (stamp type 2) puts foam on its rim and fingers, fades, stays bounded") {
    float foam = 0.0f, slope = 0.0f;
    for (float age = 0.3f; age < 2.5f; age += 0.1f)
        for (float r = 0.0f; r < 223.0f; r += 0.5f)
            for (float a = 0.0f; a < 6.28f; a += 0.7f) {
                const auto v = wr_profile({r * std::cos(a), r * std::sin(a)}, {0, 0}, 14, age, 2, 1);
                CHECK(std::isfinite(v.x + v.y + v.z));
                foam = std::max(foam, v.z);
                slope = std::max(slope, std::abs(v.x) + std::abs(v.y));
            }
    CHECK(foam > 0.2f);
    CHECK(slope > 0.01f);
    CHECK(glm::length(wr_profile({100, 0}, {0, 0}, 14, 3.0f, 2, 1)) == 0);
    CHECK(glm::length(wr_profile({10, 0}, {0, 0}, 14, 0.0f, 2, 1)) == 0);
    CHECK(glm::length(wr_profile({10, 0}, {0, 0}, 14, 1.0f, 2, 18)) == 0);   // sub-pixel at the zoom limit
    Buffer b;
    b.submitImpact(1.0f, 10, 20, 12);
    GpuFrame f;
    b.snapshot(1.5f, f);
    CHECK(b.size() == 1);
    CHECK(f.stamps[0].velocityType[2] == 2.0f);
    CHECK(f.stamps[0].positionRadiusAge[3] == doctest::Approx(0.5f));
}

TEST_CASE("WaterReactive/overlap saturates smoothly (no flat plateaus)") {
    // Owner 2026-11-10: posterized milky bands where neighbouring mechs' responses overlap. A hard clamp made plateaus; the
    // combine must stay strictly increasing and below the cap.
    float prev = -1.0f;
    for (float s = 0.0f; s <= 3.0f; s += 0.05f) {
        const auto c = wr_combine(glm::vec3(s * 0.3f, -s * 0.3f, s * 0.4f));
        CHECK(c.z > prev);
        CHECK(c.z < kCrestMax);
        CHECK(std::abs(c.x) < kSlopeMax);
        prev = c.z;
    }
    CHECK(wr_combine(glm::vec3(0.05f, 0.0f, 0.05f)).x == doctest::Approx(0.05f).epsilon(0.01));
}

#include "../../shaders/include/water_shallow.hglsl"
TEST_CASE("WaterShallow/opacity follows the water column: wading stays clear, deep water keeps the full veil") {
    using mc2::watershallow::ws_column_veil;
    CHECK(ws_column_veil(0) == doctest::Approx(0.40f));
    CHECK(ws_column_veil(-5) == doctest::Approx(0.40f));       // land side of the field never exceeds the floor
    CHECK(ws_column_veil(3) * 0.87f < 0.55f);                   // a 3 wu wade: legs/floor clearly visible (the flat sheet was 0.87)
    CHECK(ws_column_veil(16) < 0.95f);                           // a 16 wu wade is still not fully opaque
    CHECK(ws_column_veil(30) > 0.95f);                           // deep water is as opaque as before
    CHECK(ws_column_veil(5) < ws_column_veil(10));              // monotonic
    CHECK(ws_column_veil(10) < ws_column_veil(30));
    CHECK(ws_column_veil(1000) <= 1.0f);
}

TEST_CASE("WaterReactive/dirty ring slots agree for every shader-readable entry") {
    Buffer b;
    for (uintptr_t i = 1; i <= 40; ++i) b.submit(i, 1, static_cast<float>(i) * 3.0f, -1, 20, true, true, false);
    auto clean = std::make_unique<GpuFrame>();
    auto dirty = std::make_unique<GpuFrame>();
    std::memset(dirty.get(), 0xAB, sizeof(GpuFrame));
    b.snapshot(1.25f, *clean);
    b.snapshot(1.25f, *dirty);
    CHECK(clean->counts == dirty->counts);
    CHECK(std::memcmp(clean->stamps.data(), dirty->stamps.data(), b.size() * sizeof(Stamp)) == 0);
    for (uint32_t t = 0; t < kTiles; ++t)
        for (uint32_t i = 0; i < dirty->counts[t]; ++i) {
            CHECK(clean->indices[t * kPerTile + i] == dirty->indices[t * kPerTile + i]);
            CHECK(dirty->indices[t * kPerTile + i] < b.size());
        }
    b.clear(); b.snapshot(2, *dirty);
    for (auto n : dirty->counts) CHECK(n == 0);
}

TEST_CASE("WaterReactive/look B head stamp is updated in place, velocity is smoothed, trail carries no V, seed and turn are present") {
    Buffer b;
    b.setMode(1);
    // A position that steps at the sim tick: every other frame the mover does not move. Raw differences alternate 0/spike.
    float x = 0;
    for (int i = 0; i <= 40; ++i) {
        if (i % 2 == 0) x += 6.0f;
        b.submit(0x1230, 1 + i * 0.05f, x, 0, 20, true, true, true);
    }
    GpuFrame gpu;
    b.snapshot(3.0f, gpu);
    const uint32_t events = b.size();
    CHECK(events >= 7);                                    // trail stamps every 0.25 s
    const Stamp& head = gpu.stamps[events];                // the one head follows the events
    CHECK(std::round(head.velocityType[2]) == 3.0f);
    CHECK(head.positionRadiusAge[0] == doctest::Approx(x));
    CHECK(head.velocityType[0] == doctest::Approx(60.0f).epsilon(0.25)); // 6 wu per 0.1 s
    CHECK(std::abs(head.velocityType[1]) < 1.0f);
    CHECK(head.velocityType[3] > 0.0f);
    CHECK(head.velocityType[3] < 1.0f);
    for (uint32_t i = 0; i < events; ++i) {
        CHECK(std::round(gpu.stamps[i].velocityType[2]) == 4.0f);
        if (i >= 3) CHECK(gpu.stamps[i].velocityType[0] > 20.0f);   // smoothed: no 0 samples once the EMA has settled
        CHECK(gpu.stamps[i].velocityType[0] < 120.0f);
    }
    // Two movers get different seeds.
    b.submit(0x4560, 3.0f, 0, 500, 20, true, true, true);
    b.snapshot(3.0f, gpu);
    float seeds[2] = {0, 0}; int n = 0;
    for (uint32_t i = b.size(); i < b.size() + 2; ++i) seeds[n++] = gpu.stamps[i].velocityType[3];
    CHECK(seeds[0] != seeds[1]);
}

TEST_CASE("WaterReactive/look B turn rate follows the heading change and a stopped mover has no head V") {
    Buffer b;
    b.setMode(1);
    float th = 0, x = 0, y = 0;
    for (int i = 0; i <= 40; ++i) {
        th += 0.02f;                                       // 0.4 rad/s, left
        x += 3.0f * std::cos(th); y += 3.0f * std::sin(th);
        b.submit(3, 1 + i * 0.05f, x, y, 20, true, true, true);
    }
    GpuFrame gpu;
    b.snapshot(3.0f, gpu);
    CHECK(gpu.stamps[b.size()].velocityType[2] > 3.05f);   // + turn (left)
    b.setMode(0);
    GpuFrame legacy;
    b.snapshot(3.0f, legacy);
    CHECK(legacy.stamps[b.size()].velocityType[2] == 0.0f);   // look A: no head stamp
}

TEST_CASE("WaterReactive/foot plants add a ring only in look B") {
    Buffer b;
    b.submitFootPlant(1, 0, 0, 10, Buffer::Gait::Walk);
    CHECK(b.size() == 0);
    b.setMode(1);
    b.submitFootPlant(1, 0, 0, 10, Buffer::Gait::Walk);
    CHECK(b.size() == 1);
    GpuFrame gpu;
    b.snapshot(1.0f, gpu);
    CHECK(std::floor(gpu.stamps[0].velocityType[2] + 0.5f) == 0.0f);   // a ring (type 0, its seed in the fraction)
    CHECK(gpu.stamps[0].velocityType[3] == 1.0f);                      // no mover wading near it: a landing, full strength
    b.advance(1.0f + kStepLifetime);
    CHECK(b.size() == 0);                                              // its rings are gone: it leaves the tiles
}

TEST_CASE("WaterReactive/1087 a step is as strong as the mech's gait, not its speed") {
    // Self-review 12-23, film-C-25 ui_ack: in mc2_01 the Werewolf walks at about 51 wu/s and the Bushwacker at 31; they run at 100
    // to 140. A strength read off the speed rang a Werewolf's walk at 0.92 of a run. A slow run (40 wu/s) is still a run.
    using G = Buffer::Gait;
    for (const auto& [speed, gait, strength] : {std::tuple{51.0f, G::Walk, 0.55f}, {31.0f, G::Walk, 0.55f}, {120.0f, G::Walk, 0.55f},
                                                {40.0f, G::Run, 1.0f}, {120.0f, G::Run, 1.0f}, {31.0f, G::Land, 1.0f}}) {
        Buffer b;
        b.setMode(1);
        for (int frame = 0; frame <= 60; ++frame)
            b.submit(0x10, 1.0f + frame / 30.0f, speed * frame / 30.0f, 0.0f, 20, true, true, true);
        const uint32_t before = b.size();
        b.submitFootPlant(3.0f, speed * 2.0f + 10.0f, 8.0f, 20, gait);
        GpuFrame gpu;
        b.snapshot(3.0f, gpu);
        CHECK(gpu.stamps[before].velocityType[3] == doctest::Approx(strength).epsilon(0.02));
    }
    // The mech gestures (mclib/mech3d.h): walk, reverse and limp are walks; run is a run; jump, falls and getting up land.
    for (const int g : {2, 4, 9, 11, 12, 13, 16}) CHECK(Buffer::gaitOfGesture(g) == G::Walk);
    for (const int g : {6, 7}) CHECK(Buffer::gaitOfGesture(g) == G::Run);
    for (const int g : {14, 15, 20, 21, 22}) CHECK(Buffer::gaitOfGesture(g) == G::Land);
}

namespace {
// A box standing at (cx, cy) from z0 to z1. Every face has its own four vertices, as a mesh with hard edges stores them.
void addBox(std::vector<std::array<float, 3>>& v, std::vector<uint32_t>& t, float cx, float cy, float half, float z0, float z1) {
    const float c[8][3] = {{cx - half, cy - half, z0}, {cx + half, cy - half, z0}, {cx + half, cy + half, z0}, {cx - half, cy + half, z0},
                           {cx - half, cy - half, z1}, {cx + half, cy - half, z1}, {cx + half, cy + half, z1}, {cx - half, cy + half, z1}};
    const int faces[6][4] = {{0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}, {4, 5, 6, 7}, {3, 2, 1, 0}};
    for (const auto& f : faces) {
        const auto base = static_cast<uint32_t>(v.size());
        for (int i : f) v.push_back({c[i][0], c[i][1], c[i][2]});
        for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) t.push_back(base + i);
    }
}
}

TEST_CASE("WaterRocks/one mesh with several boulders gives one circle for each piece that crosses the water") {
    using namespace mc2::waterrocks;
    std::vector<std::array<float, 3>> v;
    std::vector<uint32_t> t;
    addBox(v, t, 100, 200, 10, -5, 5);    // stands in the water
    addBox(v, t, 160, 200, 4, -5, 5);     // its neighbour
    addBox(v, t, 200, 200, 10, 1, 5);     // dry
    addBox(v, t, 240, 200, 10, -9, -1);   // sunk
    addBox(v, t, 300, 200, 1, -5, 5);     // too small
    addBox(v, t, 500, 200, 90, -5, 5);    // a quay
    std::vector<Circle> out;
    waterlineCircles(v, t, 0.0f, out);
    REQUIRE(out.size() == 2);
    std::ranges::sort(out, {}, &Circle::x);
    CHECK(out[0].x == doctest::Approx(100).epsilon(0.001)); CHECK(out[0].y == doctest::Approx(200).epsilon(0.001));
    CHECK(out[0].radius > 10); CHECK(out[0].radius < 14.2f);   // between the half side and the half diagonal
    CHECK(out[1].x == doctest::Approx(160).epsilon(0.001));
    CHECK(out[1].radius == doctest::Approx(0.4f * out[0].radius).epsilon(0.001));
    // Broken input adds nothing.
    t.push_back(9999); t.push_back(0); t.push_back(1);
    std::vector<Circle> none;
    waterlineCircles(v, t, 0.0f, none);
    waterlineCircles({}, {}, 0.0f, none);
    CHECK(none.empty());
}

TEST_CASE("WaterRocks/a piece inside a larger one of the same prop is dropped, other props are left alone") {
    using namespace mc2::waterrocks;
    std::vector<Circle> c = {{0, 0, 20}, {2, 0, 5}, {0, 0, 20}, {40, 0, 5}};
    dropContained(c, 1);   // the first circle belongs to another prop
    REQUIRE(c.size() == 3);
    CHECK(c[0].radius == 20); CHECK(c[1].radius == 20); CHECK(c[2].x == 40);
}

TEST_CASE("WaterRocks/dry: a foundation under flat dry ground is no rock, a piece on the beach and one in the sea are") {
    using mc2::waterrocks::Circle; using mc2::waterrocks::groundIsWet;
    // 9 x 9 heights 128 wu apart, x and y from -512 to 512: dry ground at 0, water at -1, the two eastern columns of the sea bed at -40.
    std::vector<float> h(81, 0.0f);
    for (size_t row = 0; row < 9; ++row) h[row * 9 + 7] = h[row * 9 + 8] = -40.0f;
    const auto wet = [&h](float x, float y) { return groundIsWet(h, 9, 512, Circle{x, y, 5}, -1.0f); };
    CHECK_FALSE(wet(-300, 0)); CHECK_FALSE(wet(100, 200));   // the +2 for the edge of a beach would take all of these
    CHECK(wet(200, 0));                                       // dry tile next to the water: the edge of the beach
    CHECK(wet(300, -200)); CHECK(wet(450, 500)); CHECK(wet(5000, 5000));
    h[7] = h[8] = 90.0f; h[9 + 7] = h[9 + 8] = 90.0f;         // a hill in the north east
    CHECK_FALSE(wet(450, 500)); CHECK(wet(450, -500));
    CHECK(groundIsWet(std::span<const float>(h).first(80), 9, 512, Circle{-300, 0, 5}, -1.0f));   // no terrain to ask: keep it
}

TEST_CASE("WaterRocks/the next map's geometry at the same address and size is measured again") {
    using namespace mc2::waterrocks;
    struct Packet { uint32_t firstIndex, indexCount, baseVertex; };
    // Two maps in ONE block: map 1 has the type's box in vertices 0..23, map 2 the same number of bytes with the type in vertices 24..47.
    std::vector<std::array<float, 3>> v1, v2, other;
    std::vector<uint32_t> i1, i2, skip;
    addBox(v1, i1, 0, 0, 5, -5, 5); addBox(v1, i1, 0, 0, 5, -5, 5);
    addBox(other, skip, 0, 0, 5, -5, 5);
    addBox(v2, i2, 0, 0, 5, -5, 5); addBox(v2, i2, 40, 0, 9, -7, 7);
    std::vector<std::array<float, 3>> block = v1;
    const void* const address = block.data();
    const PropMesh mesh{std::as_bytes(std::span(block)), sizeof(block[0]), i1};   // i1 and i2 hold the same indices
    REQUIRE(i1 == i2);
    const std::vector<Packet> map1 = {{0, 36, 0}}, map2 = {{36, 36, 0}};
    const auto place = [](const std::array<float, 3>& p) { return p; };
    std::vector<uint32_t> slot, triangles;
    std::vector<std::array<float, 3>> positions;

    TypeBoxes boxes;
    CHECK(boxes.begin(1, 1));
    CHECK_FALSE(boxes.begin(1, 1));   // the same geometry: nothing to measure again
    const TypeBox first = boxes.of(mesh, std::span<const Packet>(map1), 0);
    CHECK(first.lastVertex == 23); CHECK(first.hi[2] == 5);
    CHECK(gatherType(mesh, std::span<const Packet>(map1), first, place, slot, positions, triangles));
    CHECK(positions.size() == 24); CHECK(triangles.size() == 36);

    std::ranges::copy(v2, block.begin());
    REQUIRE(block.data() == address); REQUIRE(mesh.vertexCount() == 48);
    // The old box does not fit the new geometry: nothing is gathered and no slot outside its range is touched.
    CHECK_FALSE(gatherType(mesh, std::span<const Packet>(map2), first, place, slot, positions, triangles));
    CHECK(slot.size() == 24); CHECK(positions.empty()); CHECK(triangles.empty());

    CHECK(boxes.begin(2, 1));   // another number, so it is measured again
    const TypeBox second = boxes.of(mesh, std::span<const Packet>(map2), 0);
    CHECK(second.firstVertex == 24); CHECK(second.lastVertex == 47); CHECK(second.hi[2] == 7);
    REQUIRE(gatherType(mesh, std::span<const Packet>(map2), second, place, slot, positions, triangles));
    std::vector<Circle> out;
    waterlineCircles(positions, triangles, 0.0f, out);
    REQUIRE(out.size() == 1);
    CHECK(out[0].x == doctest::Approx(40).epsilon(0.001));
    // A type whose indices leave the block has no box.
    const std::vector<Packet> broken = {{0, 36, 40}};
    CHECK_FALSE(measureType(mesh, std::span<const Packet>(broken)).valid);
    CHECK_FALSE(gatherType(mesh, std::span<const Packet>(broken), measureType(mesh, std::span<const Packet>(broken)), place, slot, positions, triangles));
}

// The game's own accessor of the finalized prop geometry, compiled verbatim from gos_static_prop_batcher_shadow.cpp (see CMakeLists).
namespace geometryfeed {
struct GpuStaticPropPacket { uint32_t firstIndex, indexCount; int32_t baseVertex; };
struct GpuStaticPropType { uint32_t firstPacket, packetCount; };
constexpr size_t kVertexStride = sizeof(std::array<float, 3>);
bool s_geometryFinalized = false, s_fatalRegistrationFailure = false;
uint64_t s_sharedVboBytes = 0, s_sharedIboBytes = 0, s_generation = 0;
std::vector<GpuStaticPropPacket> s_packets;
std::vector<GpuStaticPropType> s_types;
uint64_t mc2_static_prop_geometry_generation() { return s_generation; }
#include "prop_geometry_feed.inc"
}

TEST_CASE("WaterRocks/the next map's packets are read again when it has as many packets and types") {
    using namespace mc2::waterrocks;
    using namespace geometryfeed;
    // Both maps: two types, two packets, 72 vertices, 108 indices. Map 1's first type is one dry box and its second two, map 2's first type is
    // a dry box and one standing in the water at x = 40, its second one dry box.
    struct Map { std::vector<std::array<float, 3>> vertices; std::vector<uint32_t> indices; };
    Map map1, map2;
    const auto type = [](Map& m, auto... boxes) {
        std::vector<std::array<float, 3>> v;
        std::vector<uint32_t> t;
        (addBox(v, t, boxes[0], 0, 5, boxes[1], boxes[2]), ...);
        const GpuStaticPropPacket packet{static_cast<uint32_t>(m.indices.size()), static_cast<uint32_t>(t.size()), static_cast<int32_t>(m.vertices.size())};
        m.vertices.insert(m.vertices.end(), v.begin(), v.end());
        m.indices.insert(m.indices.end(), t.begin(), t.end());
        return packet;
    };
    using Box = std::array<float, 3>;   // x, bottom, top
    const Box dry{0, 2, 7}, wet{40, -7, 7};
    const std::vector<GpuStaticPropPacket> packets1 = {type(map1, dry), type(map1, dry, dry)}, packets2 = {type(map2, dry, wet), type(map2, dry)};
    REQUIRE(map1.vertices.size() == map2.vertices.size()); REQUIRE(map1.indices.size() == map2.indices.size());

    TypeBoxes boxes;
    const auto rocksOf = [&boxes](const Map& m, uint32_t t) {
        std::vector<Circle> out;
        Mc2ShadowGeomFeed feed{};
        REQUIRE(::mc2_shadow_island_get_geometry_feed(&feed) == 1);
        REQUIRE(feed.typeCount == 2); REQUIRE(feed.packetCount == 2);
        boxes.begin(s_generation, feed.typeCount);
        const PropMesh mesh{std::as_bytes(std::span(m.vertices)), feed.vertexStride, m.indices};
        const std::span<const Mc2ShadowPacket> packets{feed.packets + feed.typeFirstPacket[t], feed.typePacketCount[t]};
        std::vector<uint32_t> slot, triangles;
        std::vector<std::array<float, 3>> positions;
        if (gatherType(mesh, packets, boxes.of(mesh, packets, t), [](const std::array<float, 3>& p) { return p; }, slot, positions, triangles))
            waterlineCircles(positions, triangles, 0.0f, out);
        return out;
    };
    const auto load = [](const Map& m, const std::vector<GpuStaticPropPacket>& packets) {
        s_packets = packets; s_types = {{0, 1}, {1, 1}};
        s_sharedVboBytes = m.vertices.size() * kVertexStride; s_sharedIboBytes = m.indices.size() * sizeof(uint32_t);
        ++s_generation; s_geometryFinalized = true;
    };
    Mc2ShadowGeomFeed none{};
    CHECK(::mc2_shadow_island_get_geometry_feed(&none) == 0);   // nothing loaded yet
    load(map1, packets1);
    CHECK(rocksOf(map1, 0).empty()); CHECK(rocksOf(map1, 1).empty());
    load(map2, packets2);
    const std::vector<Circle> rocks = rocksOf(map2, 0);
    REQUIRE(rocks.size() == 1);
    CHECK(rocks[0].x == doctest::Approx(40).epsilon(0.001));
    CHECK(rocksOf(map2, 1).empty());
    // The spans of the types alone can change too.
    s_types = {{1, 1}, {0, 1}}; ++s_generation;
    CHECK(rocksOf(map2, 0).empty()); CHECK(rocksOf(map2, 1).size() == 1);
}

namespace {
// What the shader has of every rock at that rock's own place and all over its reach: its `keep` there, 0 when its tile does not name it.
// Also checks that every tile in the rock's reach names it, so that no part of its foam ends at a tile's edge.
std::vector<float> rocksSeen(const GpuFrame& frame, const std::vector<Rock>& rocks) {
    std::vector<float> seen(rocks.size(), 0.0f);
    const auto named = [&frame](float x, float y) {   // the places the tile at (x, y) names
        const uint32_t range = frame.rockRanges[rockTile(static_cast<int>(std::floor(x / kRockTileWidth)), static_cast<int>(std::floor(y / kRockTileWidth)))];
        return std::span(frame.rockIndices).subspan(range & 0xffffu, range >> 16);
    };
    const auto at = [&named](float x, float y, uint32_t k) { return std::ranges::count(named(x, y), k) == 1; };
    for (size_t r = 0; r < rocks.size(); ++r) {
        for (const uint32_t k : named(rocks[r].x, rocks[r].y)) {
            const Rock& g = frame.rocks[k];
            if (g.x != rocks[r].x || g.y != rocks[r].y) continue;
            seen[r] = g.keep;
            for (int step = 0; step < 16; ++step) {
                const float a = static_cast<float>(step) * 0.3926991f, reach = g.radius + ssRockReach(g.radius) - 0.01f;
                if (!at(g.x + reach * std::cos(a), g.y + reach * std::sin(a), k)) seen[r] = -1.0f;   // cut at a tile's edge
            }
        }
    }
    return seen;
}
// Moves the view from (x, 0) in steps of `step` wu and returns the largest change of any rock from one step to the next.
float largestChange(Buffer& b, const std::vector<Rock>& rocks, float x, float y, float dx, float dy, int steps) {
    auto frame = std::make_unique<GpuFrame>();
    std::vector<float> before;
    float worst = 0;
    for (int i = 0; i <= steps; ++i) {
        *frame = {};
        b.snapshot(1.25f, *frame, rocks, x + dx * static_cast<float>(i), y + dy * static_cast<float>(i));
        auto now = rocksSeen(*frame, rocks);
        for (size_t r = 0; r < now.size(); ++r) {
            REQUIRE(now[r] >= 0.0f);
            if (i > 0) worst = std::max(worst, std::abs(now[r] - before[r]));
        }
        before = std::move(now);
    }
    return worst;
}
void fillWithMovers(Buffer& b, float x, float y) {   // all 128 places, all in one tile
    for (uintptr_t i = 1; i <= kCapacity; ++i) b.submit(i, 1, x + static_cast<float>(i) * 0.1f, y, 20, true, true, false);
    REQUIRE(b.size() == kCapacity);
}
}

TEST_CASE("WaterRocks/view: no rock's foam jumps when the view crosses the distance limit") {
    Buffer b;
    const std::vector<Rock> rocks = {rockAt(0, 0, 8), rockAt(130, -250, 60)};
    auto frame = std::make_unique<GpuFrame>();
    b.snapshot(1.25f, *frame, rocks, 2899, 0);
    CHECK(rocksSeen(*frame, rocks)[0] == 1.0f);        // the near picture is the plain one, to the bit
    b.snapshot(1.25f, *frame, rocks, 3499.9f, 0);
    CHECK(rocksSeen(*frame, rocks)[0] < 1.0e-5f);
    b.snapshot(1.25f, *frame, rocks, 3584.1f, 0);
    CHECK(rocksSeen(*frame, rocks)[0] == 0.0f);
    // A fade over 600 wu: 1.5 / 600 for each wu at its steepest.
    CHECK(largestChange(b, rocks, 2800, 0, 0.5f, 0, 1700) < 0.0013f);
    CHECK(largestChange(b, rocks, 2800, -2800, 0.4f, -0.5f, 1700) < 0.0013f);
}

TEST_CASE("WaterRocks/full: movers that use every place and fill a tile change no rock, and rocks change no mover") {
    Buffer movers, none;
    fillWithMovers(movers, 100, 10);
    std::vector<Rock> rocks;
    for (int i = 0; i < 40; ++i) rocks.push_back(rockAt(60.0f + static_cast<float>(i % 8) * 20.0f, 10.0f + static_cast<float>(i / 8) * 20.0f, 6));   // 40 in the movers' tile
    rocks.push_back(rockAt(60 + 32 * 256.0f, 1500, 8));       // far: would wrap into a near tile
    auto alone = std::make_unique<GpuFrame>();
    auto mixed = std::make_unique<GpuFrame>();
    auto plain = std::make_unique<GpuFrame>();
    none.snapshot(1.25f, *alone, rocks, 0, 0);
    movers.snapshot(1.25f, *mixed, rocks, 0, 0);
    movers.snapshot(1.25f, *plain, {}, 5000, 5000);
    CHECK(mixed->counts[tile(0, 0)] == kPerTile);
    CHECK(std::memcmp(mixed.get(), plain.get(), offsetof(GpuFrame, rocks)) == 0);
    CHECK(std::memcmp(mixed->rocks.data(), alone->rocks.data(), sizeof(GpuFrame) - offsetof(GpuFrame, rocks)) == 0);
    CHECK(std::ranges::all_of(plain->rockRanges, [](uint32_t range) { return range >> 16 == 0; }));
    const auto seen = rocksSeen(*mixed, rocks);
    for (int i = 0; i < 40; ++i) CHECK(seen[static_cast<size_t>(i)] == 1.0f);
    CHECK(seen[40] == 0.0f);
}

TEST_CASE("WaterRocks/crowd: more rocks than places, two of them change places where neither can be seen") {
    Buffer b;
    fillWithMovers(b, 100, 10);
    std::vector<Rock> rocks;
    uint32_t h = 7;
    const auto next = [&h] { h = h * 1664525u + 1013904223u; return static_cast<float>(h >> 16) / 65536.0f; };
    for (uint32_t i = 0; i < 5 * kRockCapacity; ++i) { const float x = 6000.0f * next() - 3000.0f, y = 6000.0f * next() - 3000.0f; rocks.push_back(rockAt(x, y, 2.0f + 58.0f * next())); }
    for (int i = 0; i < 90; ++i) rocks.push_back(rockAt(700.0f + 9.0f * static_cast<float>(i % 10), 9.0f * static_cast<float>(i / 10), 5));   // a heap in one tile
    auto frame = std::make_unique<GpuFrame>();
    b.snapshot(1.25f, *frame, rocks, 0, 0);
    const auto seen = rocksSeen(*frame, rocks);
    CHECK(std::ranges::count_if(seen, [](float s) { return s > 0.0f; }) >= static_cast<std::ptrdiff_t>(kRockCapacity) - 1);
    // The limit is 1200 wu and more here and moves at most as fast as the view: 2 * 1.5 / (0.17 * 1200) for each wu, 0.25 wu a step.
    CHECK(largestChange(b, rocks, -300, -300, 0.25f, 0.05f, 400) < 0.005f);
    CHECK(largestChange(b, rocks, 200, -400, 0.02f, 0.25f, 400) < 0.005f);
}

TEST_CASE("WaterRocks/change: the foam of a prop that falls goes in small steps, a new one's comes so, a mission's first list stands at once") {
    using mc2::waterrocks::Circle; using mc2::waterrocks::Shown;
    const std::vector<Circle> first = {{0, 0, 5}, {40, 0, 7}, {40, 0, 7}}, fallen = {{0, 0, 5}, {40, 0, 7}, {41, 2, 3}};
    Shown shown;
    shown.set(first, true); shown.advance(100.0f);
    REQUIRE(shown.items().size() == 3);
    for (const auto& i : shown.items()) CHECK(i.keep == 1.0f);
    shown.set(fallen, false);
    REQUIRE(shown.items().size() == 4);
    float old = 1, fresh = 0;
    for (int frame = 1; frame <= 60 * 2; ++frame) {
        if (frame == 40) shown.set(fallen, false);   // read again while it fades
        shown.advance(100.0f + static_cast<float>(frame) / 60.0f);
        CHECK(shown.items()[0].keep == 1.0f); CHECK(shown.items()[1].keep == 1.0f);
        float o = 0, f = 0;
        for (const auto& i : shown.items()) { if (!i.stays) o = i.keep; if (i.circle.radius == 3) f = i.keep; }
        CHECK(old - o >= 0.0f); CHECK(old - o < 0.0112f); CHECK(f - fresh >= 0.0f); CHECK(f - fresh < 0.0112f);   // 1 / (60 * 1.5) a frame
        old = o; fresh = f;
    }
    CHECK(shown.items().size() == 3); CHECK(fresh == 1.0f); CHECK(old == 0.0f);
    shown.advance(50.0f);                            // the clock of a loaded game may go back
    shown.advance(std::numeric_limits<float>::quiet_NaN());
    CHECK(shown.items().size() == 3); CHECK(shown.items()[2].keep == 1.0f);
    shown.set(std::span<const Circle>(fallen).first(2), false); shown.advance(50.75f);
    CHECK(shown.items()[2].keep == 0.5f);
}

TEST_CASE("WaterReactive/1167 a clock a frame back is no reset, a mission clock reset is") {
    Buffer b;
    b.submit(1, 1.0f, 0, 0, 20, true, true, true);
    b.submit(1, 1.3f, 5, 0, 20, true, true, true);   // a trail stamp each 0.25 s
    const uint32_t before = b.size();
    REQUIRE(before >= 1);
    b.advance(1.3f - 1.0f / 30.0f);                  // the movers' clock: a frame behind the water pass
    CHECK(b.size() == before);
    b.advance(1.3f - 0.2f);
    CHECK(b.size() == before);
    b.advance(0.2f);                                 // a mission restart
    CHECK(b.size() == 0);
}

#include "doctest.h"
#include "../../RenderCore/water_reactive.h"
#include "../../RenderCore/water_rocks.h"
#include "../../mclib/water_wake.h"
#include "../../shaders/include/water_reactive.hglsl"
#include <cstring>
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

TEST_CASE("WaterReactive/shared shader capillary packet support symmetry age and pixel fade") {
    const auto sample = [](glm::vec2 p, float age, float pixel = 1.0f) {
        return wr_profile(p, glm::vec2(0), 20, age, 0, pixel);
    };
    CHECK(glm::length(sample({500, 0}, 1)) == 0);
    CHECK(glm::length(sample({50, 0}, 3)) == 0);
    CHECK(glm::length(sample({50, 0}, 0)) == 0);
    CHECK(glm::length(sample({50, 0}, 1, 20)) == 0);
    auto p = sample({53, 0}, 1), n = sample({-53, 0}, 1), y = sample({0, 53}, 1);
    CHECK(std::abs(p.x) > 0.001f);
    CHECK(p.x == doctest::Approx(-n.x));
    CHECK(p.x == doctest::Approx(y.y));
    CHECK(p.y == 0);
    CHECK(p.z == 0.0f);
    // Attenuation is age, independent of radius.
    CHECK(glm::length(sample({20 + 2.8f * 28 + 5, 0}, 2.8f)) < glm::length(p) * 0.05f);
    CHECK(std::isfinite(sample({0, 0}, 1).x));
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
    const int key = 1;
    for (int frame = 0; frame < 120; ++frame)
        buffer.submit(reinterpret_cast<uintptr_t>(&key), 10.0f, 256, 4096, 13, true, true, false);
    mc2::waterreactive::GpuFrame frozen;
    buffer.snapshot(10.0f, frozen);
    CHECK(buffer.size() == 1);
    CHECK(frozen.stamps[0].positionRadiusAge[3] == 0);
    CHECK(glm::length(wr_profile({20, 0}, {0, 0}, 13, 0, 0, 1)) == 0);
    buffer.snapshot(10.4f, frozen);
    CHECK(glm::length(wr_profile({13 + 0.4f * 28, 0}, {0, 0}, 13, 0.4f, 0, 1)) > 0.001f);
    const auto st = buffer.takeStats();
    CHECK(st.submits == 120);
    CHECK(st.wet == 120);
    CHECK(st.vis == 120);
    CHECK(st.wetVisible == 120);
    CHECK(st.emitted == 1);
    CHECK(buffer.takeStats().submits == 0);
}

TEST_CASE("WaterReactive/capillary packet reads at the play camera, bounded, fades out, carries no ring or foam") {
    // glsl-studies 02: the packet replaces the old ring. Scan a radial cut through a standing mech's stamp.
    const auto peak = [](float age, float pixel) {
        glm::vec2 best(0.0f);
        for (float r = 0.0f; r < 223.0f; r += 0.25f) {
            const auto v = wr_profile({r, 0}, {0, 0}, 13, age, 0, pixel);
            best = glm::max(best, glm::vec2(std::abs(v.x), v.z));
        }
        return best;
    };
    const auto fresh = peak(0.6f, 1.0f);
    CHECK(fresh.x >= 0.10f);
    CHECK(fresh.x <= kSlopeMax * 4.0f);   // wr_combine caps the sum; one packet stays finite and moderate
    CHECK(fresh.y == 0.0f);               // no foam from the packet (the study has none)
    CHECK(peak(2.99f, 1.0f).x < fresh.x * 0.02f);
    CHECK(peak(0.6f, 18.0f).x == 0);      // sub-pixel structure fades rather than aliases
    CHECK(glm::length(wr_profile({224.5f, 0}, {0, 0}, 40, 0.6f, 0, 1)) == 0);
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
    b.submitFootPlant(1, 0, 0, 10);
    CHECK(b.size() == 0);
    b.setMode(1);
    b.submitFootPlant(1, 0, 0, 10);
    CHECK(b.size() == 1);
    GpuFrame gpu;
    b.snapshot(1.0f, gpu);
    CHECK(gpu.stamps[0].velocityType[2] == 0.0f);          // a capillary ring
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

TEST_CASE("WaterRocks/movers keep their slots and no rocks leaves the frame untouched") {
    Buffer b;
    for (uintptr_t i = 1; i <= 100; ++i) b.submit(i, 1, static_cast<float>(i), 10, 20, true, true, false);
    auto plain = std::make_unique<GpuFrame>();
    auto same = std::make_unique<GpuFrame>();
    auto mixed = std::make_unique<GpuFrame>();
    b.snapshot(1.25f, *plain);
    b.snapshot(1.25f, *same, {}, 5000, 5000);
    CHECK(std::memcmp(plain.get(), same.get(), sizeof(GpuFrame)) == 0);

    std::vector<Stamp> rocks;
    for (int i = 0; i < 60; ++i) rocks.push_back(rockStamp(1200.0f + static_cast<float>(i) * 10.0f, 10, 8));   // away from the movers
    rocks.push_back(rockStamp(50, 10, 8));                       // in the movers' full tile
    rocks.push_back(rockStamp(50 + 32 * 256.0f, 1500, 8));       // far: would wrap into a near tile
    b.snapshot(1.25f, *mixed, rocks, 0, 0);
    CHECK(std::memcmp(plain->stamps.data(), mixed->stamps.data(), b.size() * sizeof(Stamp)) == 0);
    for (uint32_t t = 0; t < kTiles; ++t) {
        REQUIRE(mixed->counts[t] >= plain->counts[t]);
        REQUIRE(mixed->counts[t] <= kPerTile);
        for (uint32_t i = 0; i < plain->counts[t]; ++i) CHECK(mixed->indices[t * kPerTile + i] == plain->indices[t * kPerTile + i]);
        for (uint32_t i = plain->counts[t]; i < mixed->counts[t]; ++i) {
            const uint32_t s = mixed->indices[t * kPerTile + i];
            REQUIRE(s >= b.size()); REQUIRE(s < kCapacity);
            CHECK(mixed->stamps[s].velocityType[2] == kRockType);
            CHECK(mixed->stamps[s].positionRadiusAge[3] == 0);   // what tells a rock from a mover's head stamp
        }
    }
    CHECK(mixed->counts[tile(0, 0)] == kPerTile);
    CHECK(mixed->counts[tile(0, 5)] == 0);
    CHECK(mixed->counts[tile(4, 0)] > 0);
    // 28 free slots go to the nearest rocks.
    CHECK(mixed->stamps[b.size()].positionRadiusAge[0] == 50);
    CHECK(mixed->stamps[kCapacity - 1].positionRadiusAge[0] == 1200.0f + 26 * 10.0f);
}

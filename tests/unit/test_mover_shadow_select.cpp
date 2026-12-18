// SHADERIZE-06 s1: the static-sphere cache select returns the same casters, in the same order, as the per-prop select.
#include "doctest.h"
#include "gameos/shadow_mover_fit.h"
#include <cstring>
#include <random>
#include <vector>

using namespace mc2shadow;

namespace {
struct Prop { float m[16]; uint32_t typeID; };
struct Bounds { Vec3 lo, hi; bool valid; };

struct Fixture {
    std::vector<Bounds> bounds;
    std::vector<Prop> props;
    explicit Fixture(uint32_t seed) {
        std::mt19937 rng(seed);
        std::uniform_real_distribution<float> u(-1.0f, 1.0f);
        for (int t = 0; t < 12; ++t)
            bounds.push_back({{-1 - 3 * std::abs(u(rng)), -1, -1}, {1 + 4 * std::abs(u(rng)), 2 + 3 * std::abs(u(rng)), 5}, t != 5});
        for (int i = 0; i < 400; ++i) {
            Prop p{}; p.typeID = static_cast<uint32_t>(rng() % 14);   // 12 and 13 are out of range
            const float a = u(rng) * 3.14f, c = std::cos(a), s = std::sin(a);
            p.m[0] = c; p.m[1] = -s; p.m[4] = s; p.m[5] = c; p.m[10] = 1; p.m[15] = 1;
            p.m[3] = u(rng) * 800; p.m[7] = u(rng) * 800; p.m[11] = u(rng) * 40;
            props.push_back(p);
        }
    }
};

// The select exactly as written before the cache: sphere math per prop per frame.
std::vector<uint32_t> selectFresh(const Fixture& f, size_t first, size_t count, Vec3 sun, float ground, const ViewPlanes& view) {
    std::vector<uint32_t> out;
    for (size_t i = first; i < first + count; ++i) {
        const Prop& p = f.props[i];
        if (p.typeID >= f.bounds.size() || !f.bounds[p.typeID].valid) continue;
        const auto s = propWorldSphere(p.m, f.bounds[p.typeID].lo, f.bounds[p.typeID].hi);
        if (sweptShadowInView(s, sun, ground, view)) out.push_back(static_cast<uint32_t>(i));
    }
    return out;
}

std::vector<uint32_t> selectCached(const Fixture& f, StaticSphereCache& cache, uint64_t key, Vec3 sun, float ground, const ViewPlanes& view) {
    std::vector<uint32_t> out;
    cache.refresh(key, std::span<const Prop>(f.props), [&](const Prop& p, MoverSphere& s) {
        if (p.typeID >= f.bounds.size() || !f.bounds[p.typeID].valid) return false;
        s = propWorldSphere(p.m, f.bounds[p.typeID].lo, f.bounds[p.typeID].hi);
        return true;
    });
    for (size_t i = 0; i < f.props.size(); ++i)
        if (cache.valid[i] && sweptShadowInView(cache.sphere[i], sun, ground, view)) out.push_back(static_cast<uint32_t>(i));
    return out;
}

ViewPlanes viewAt(float x, float y) {
    float rows[16] = {0.002f, 0, 0, -x * 0.002f,  0, 0.003f, 0, -y * 0.003f,  0, 0, 0.01f, 0.5f,  0, 0, 0, 1};
    return makeViewPlanes(rows);
}
}

TEST_CASE("static sphere cache selects the same casters as the per-prop select") {
    for (uint32_t seed : {1u, 7u, 99u}) {
        Fixture f(seed);
        StaticSphereCache cache;
        const Vec3 sun{0.3f, 0.2f, 0.93f};
        // Several frames: moving camera and sun change every frame, the key holds.
        for (int frame = 0; frame < 6; ++frame) {
            const auto view = viewAt(frame * 90.0f - 200, frame * 40.0f - 100);
            const Vec3 s{sun.x + frame * 0.01f, sun.y, sun.z};
            const auto fresh = selectFresh(f, 0, f.props.size(), s, 0.0f, view);
            CHECK(selectCached(f, cache, 42, s, 0.0f, view) == fresh);
            CHECK(!fresh.empty());
        }
        // Registry generation bump: the feed changes and so does the key.
        f.props.erase(f.props.begin(), f.props.begin() + 37);
        f.props[3].m[3] += 300;
        f.bounds[2].hi.x += 5;
        const auto view = viewAt(0, 0);
        CHECK(selectCached(f, cache, 43, sun, 0.0f, view) == selectFresh(f, 0, f.props.size(), sun, 0.0f, view));
    }
}

TEST_CASE("static sphere cache: key 0 never caches and a length change recomputes") {
    Fixture f(5);
    StaticSphereCache cache;
    const Vec3 sun{0, 0, 1};
    const auto view = viewAt(0, 0);
    CHECK(selectCached(f, cache, 0, sun, 0.0f, view) == selectFresh(f, 0, f.props.size(), sun, 0.0f, view));
    f.props[0].m[3] += 500;   // changed content under key 0: must be seen
    CHECK(selectCached(f, cache, 0, sun, 0.0f, view) == selectFresh(f, 0, f.props.size(), sun, 0.0f, view));
    selectCached(f, cache, 9, sun, 0.0f, view);
    f.props.pop_back();       // same key, shorter feed: recomputed, not stale
    CHECK(selectCached(f, cache, 9, sun, 0.0f, view) == selectFresh(f, 0, f.props.size(), sun, 0.0f, view));
}

// Prop depth layers: exact duplicates drop, stacked same-facing overlap lifts, neighbours and back faces are untouched.
#include "doctest.h"

#include "gos_static_prop_depth_layers.h"

#include <cstdint>
#include <span>
#include <vector>

namespace {
struct F3 { float x, y, z; };
struct V { F3 position; F3 normal; };
struct T { std::uint32_t Vertices[3]; };

V up(float x, float z) { return {{x, 0, z}, {0, 1, 0}}; }

// Counter-clockwise seen from +Y with this cross-product convention gives +Y; the vertex normals agree.
std::vector<V> quadVerts() { return {up(0, 0), up(0, 4), up(4, 0), up(4, 4), up(1, 1), up(1, 2), up(2, 1)}; }

mc2_prop::DepthLayerPlan plan(const std::vector<V>& v, const std::vector<T>& t) {
    return mc2_prop::planDepthLayers<V, T>(std::span<const V>(v), std::span<const T>(t), 0.1f, 0.2f);
}
}

TEST_CASE("depth layers: a rotated exact duplicate drops the earlier copy") {
    const auto v = quadVerts();
    const std::vector<T> t = {{{0, 1, 2}}, {{1, 2, 0}}};
    const auto p = plan(v, t);
    CHECK(p.drop[0] == 1);
    CHECK(p.drop[1] == 0);
    CHECK(p.dropped == 1);
}

TEST_CASE("depth layers: a coplanar layer over a base is lifted along its front normal, the base is not") {
    const auto v = quadVerts();
    const std::vector<T> t = {{{0, 1, 2}}, {{4, 5, 6}}};
    const auto p = plan(v, t);
    CHECK(p.lifted == 1);
    CHECK(p.lift[0] == 0.0f);
    CHECK(p.lift[1] == doctest::Approx(0.1f));
    CHECK(std::abs(p.ny[1]) == doctest::Approx(1.0f));
}

TEST_CASE("depth layers: edge-sharing neighbours and opposite-facing triangles are left alone") {
    const auto v = quadVerts();
    const std::vector<T> neighbours = {{{0, 1, 2}}, {{1, 3, 2}}};
    CHECK(plan(v, neighbours).lifted == 0);
    const std::vector<T> backToBack = {{{0, 1, 2}}, {{0, 2, 1}}};
    const auto p = plan(v, backToBack);
    CHECK(p.lifted == 0);
    CHECK(p.dropped == 0);
}

namespace {
struct Inst { float modelMatrix[16]; };
Inst placed(float x, float z) { return {{1, 0, 0, x, 0, 1, 0, 0, 0, 0, 1, z, 0, 0, 0, 1}}; }
}

TEST_CASE("prop depth layers: an overlapping placement of the same type is scaled out, a distant one is not") {
    std::vector<Inst> store = {placed(149.3f, -3520.0f), placed(234.7f, -3520.0f)};   // Metropolitan back-to-back lobbies
    CHECK(mc2_prop::separateOverlappingPlacement(std::span<Inst>(store), 100.0f, 0.003f));
    CHECK(store[1].modelMatrix[0] == doctest::Approx(1.003f));
    CHECK(store[1].modelMatrix[3] == doctest::Approx(234.7f));   // origin stays put
    store.push_back(placed(200.0f, -3520.0f));                    // overlaps both: one step above the scaled one
    CHECK(mc2_prop::separateOverlappingPlacement(std::span<Inst>(store), 100.0f, 0.003f));
    CHECK(store[2].modelMatrix[5] == doctest::Approx(1.006f));
    store.push_back(placed(149.3f, -4032.0f));
    CHECK_FALSE(mc2_prop::separateOverlappingPlacement(std::span<Inst>(store), 100.0f, 0.003f));
    CHECK(store[3].modelMatrix[0] == 1.0f);
}

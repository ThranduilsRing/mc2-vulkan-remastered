// PERF-03.3 S5: patching the retained object-map terrain mesh after a height edit must equal a full rebuild over the new heights
// (positions, indices, row boxes), for a crater-sized dirty rect, on the coarse (parity diagonals) and visual (raw-corner diagonals) grids.
#include "doctest.h"
#include "../../GameOS/gameos/shadow_object_mesh.h"
#include <cmath>
#include <vector>

using namespace mc2shadow;

namespace {

std::vector<float> terrain(int side, float phase) {
    std::vector<float> h(static_cast<size_t>(side) * side);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) h[static_cast<size_t>(y) * side + x] = 40.0f * std::sin(0.31f * x + phase) + 25.0f * std::cos(0.23f * y) + ((x * 7 + y * 13) % 5);
    return h;
}

void crater(std::vector<float>& h, int side, int cx, int cy, int r) {
    for (int y = cy - r; y <= cy + r; ++y)
        for (int x = cx - r; x <= cx + r; ++x)
            if (x >= 0 && y >= 0 && x < side && y < side) h[static_cast<size_t>(y) * side + x] -= 30.0f * (1.0f - float((x - cx) * (x - cx) + (y - cy) * (y - cy)) / float(r * r + 1));
}

void check(bool visual, int cx, int cy) {
    const int side = 97;
    const float spacing = visual ? 32.0f : 128.0f, half = spacing * (side - 1) * 0.5f;
    std::vector<float> before = terrain(side, 0.0f), after = before;
    crater(after, side, cx, cy, 6);
    // visual: the "raw" heights drive the diagonals; here they are the unfiltered heights, edited by the same crater
    ObjectMesh patched;
    buildObjectMesh(patched, before, side, spacing, half, visual, visual ? std::span<const float>(before) : std::span<const float>());
    const LightBasis basis = lightBasis(Vec3{0.3f, 0.2f, 0.9f});
    std::vector<LightBox> rows(side - 1);
    for (int y = 0; y < side - 1; ++y) { Vec3 lo, hi; objectRowBounds(patched, y, lo, hi); rows[y] = lightBox(basis, lo, hi); }

    const ObjectMeshDelta d = patchObjectMesh(patched, after, visual ? std::span<const float>(after) : std::span<const float>());
    REQUIRE(d.any);
    for (int y = d.rowLo; y <= d.rowHi; ++y) { Vec3 lo, hi; objectRowBounds(patched, y, lo, hi); rows[y] = lightBox(basis, lo, hi); }

    ObjectMesh full;
    buildObjectMesh(full, after, side, spacing, half, visual, visual ? std::span<const float>(after) : std::span<const float>());
    CHECK(patched.positions == full.positions);
    CHECK(patched.indices == full.indices);
    for (int y = 0; y < side - 1; ++y) {
        Vec3 lo, hi; objectRowBounds(full, y, lo, hi);
        const LightBox b = lightBox(basis, lo, hi);
        CHECK(rows[y].lx0 == b.lx0); CHECK(rows[y].ly0 == b.ly0); CHECK(rows[y].lx1 == b.lx1); CHECK(rows[y].ly1 == b.ly1);
    }
    // the reported ranges cover every byte that differs from the pre-edit mesh
    ObjectMesh old;
    buildObjectMesh(old, before, side, spacing, half, visual, visual ? std::span<const float>(before) : std::span<const float>());
    for (size_t i = 0; i < old.positions.size(); ++i)
        if (old.positions[i] != full.positions[i]) { CHECK(i / 3 >= d.vtxLo); CHECK(i / 3 < d.vtxHi); }
    for (size_t i = 0; i < old.indices.size(); ++i)
        if (old.indices[i] != full.indices[i]) { CHECK(i / 6 >= d.quadLo); CHECK(i / 6 < d.quadHi); }
    // a second patch with nothing changed touches nothing
    CHECK_FALSE(patchObjectMesh(patched, after, visual ? std::span<const float>(after) : std::span<const float>()).any);
}

}  // namespace

TEST_CASE("object mesh patch equals a full rebuild: coarse grid, mid-map crater") { check(false, 48, 48); }
TEST_CASE("object mesh patch equals a full rebuild: coarse grid, crater on the border") { check(false, 1, 95); }
TEST_CASE("object mesh patch equals a full rebuild: visual grid, mid-map crater") { check(true, 40, 55); }
TEST_CASE("object mesh patch equals a full rebuild: visual grid, crater on the border") { check(true, 96, 0); }

TEST_CASE("object mesh patch limited to the edit rect equals a full rebuild") {
    for (const bool visual : {false, true}) {
        const int side = 97;
        const float spacing = visual ? 32.0f : 128.0f, half = spacing * (side - 1) * 0.5f;
        std::vector<float> before = terrain(side, 0.0f), after = before;
        crater(after, side, 40, 55, 6);
        const auto raw = [&](const std::vector<float>& h) { return visual ? std::span<const float>(h) : std::span<const float>(); };
        ObjectMesh patched, full;
        buildObjectMesh(patched, before, side, spacing, half, visual, raw(before));
        const TexelRect rect{40 - 8, 55 - 8, 40 + 8, 55 + 8};
        const ObjectMeshDelta d = patchObjectMesh(patched, after, raw(after), &rect);
        REQUIRE(d.any);
        buildObjectMesh(full, after, side, spacing, half, visual, raw(after));
        CHECK(patched.positions == full.positions);
        CHECK(patched.indices == full.indices);
    }
}

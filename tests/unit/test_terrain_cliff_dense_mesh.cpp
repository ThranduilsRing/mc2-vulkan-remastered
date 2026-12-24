// TERRAIN-CLIFF-DISPLACE S1 dense cliff mesh (GameOS/gameos/terrain_cliff_dense_mesh.h): vertex and triangle counts, no T-junction inside a
// block (every vertex on a triangle edge is one of its ends), extra edge vertices collinear with the fine edge, one winding, full coverage,
// the TR-BL bit only strictly inside split cells, and the D = 2 fallback past the UINT16 vertex limit.
#include "doctest.h"
#include "terrain_cliff_dense_mesh.h"
#include "terrain_lod_rules.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>
#include "Gates/own/MC2_TERRAIN_CLIFF_DISPLACE.h"
#include "Gates/own/MC2_TERRAIN_CLIFF_DISPLACE_AMP.h"

namespace {
using mc2terrain::DenseMesh;

struct V { int x, y; bool trbl; };
std::vector<V> unpack(const DenseMesh& m) {
    std::vector<V> v;
    for (const auto& d : m.verts) v.push_back({d.x & 0x3FFF, d.y & 1023, (d.x & mc2terrain::kDenseTrBl) != 0});
    return v;
}
int64_t cross2(const V& a, const V& b, const V& c) {
    return static_cast<int64_t>(b.x - a.x) * (c.y - a.y) - static_cast<int64_t>(b.y - a.y) * (c.x - a.x);
}
// Every triangle edge holds no other vertex strictly inside it; all triangles wind the same way; areas sum to the block.
void checkWatertight(const DenseMesh& m, int qcX, int qcY) {
    const auto v = unpack(m);
    int64_t area = 0;
    std::set<std::pair<int, int>> edges;
    for (size_t t = 0; t < m.indices.size(); t += 3) {
        const int i[3] = {m.indices[t], m.indices[t + 1], m.indices[t + 2]};
        const int64_t a = cross2(v[i[0]], v[i[1]], v[i[2]]);
        REQUIRE(a < 0);   // {tl, bl, br} winding of the fine mesh
        area -= a;
        for (int k = 0; k < 3; ++k) edges.insert({std::min(i[k], i[(k + 1) % 3]), std::max(i[k], i[(k + 1) % 3])});
    }
    const int64_t side = static_cast<int64_t>(m.D);
    CHECK(area == 2 * (qcX * 4 * side) * (qcY * 4 * side));
    for (const auto& [a, b] : edges)
        for (size_t k = 0; k < v.size(); ++k) {
            if (static_cast<int>(k) == a || static_cast<int>(k) == b || cross2(v[a], v[b], v[k]) != 0) continue;
            const bool inside = (v[k].x - v[a].x) * (v[k].x - v[b].x) + (v[k].y - v[a].y) * (v[k].y - v[b].y) < 0;
            REQUIRE_FALSE(inside);
        }
}
}  // namespace

TEST_CASE("cliff dense mesh: all-dense and no-dense block counts") {
    auto built = mc2terrain::buildCliffDenseMesh(1, 1, 4, [](int, int) { return true; }, [](int, int) { return false; });
    REQUIRE(built);
    DenseMesh m = *built;
    CHECK(m.verts.size() == 17u * 17u - 4u * 12u);   // the 12 off-lattice vertices of each block edge snap to the fine corners
    CHECK(m.indices.size() == (16u * 16u * 2u - 4u * 4u * 3u) * 3u);   // D - 1 sub-quad triangles collapse per edge cell
    checkWatertight(m, 1, 1);
    built = mc2terrain::buildCliffDenseMesh(1, 1, 4, [](int, int) { return false; }, [](int, int) { return false; });
    REQUIRE(built);
    m = *built;
    CHECK(m.verts.size() == 5u * 5u);   // the fine mesh, offsets in 1/D fine units
    CHECK(m.indices.size() == 4u * 4u * 6u);
}

TEST_CASE("cliff dense mesh: dense beside plain fans the boundary cells, edge vertices on the fine edge") {
    const auto trbl = [](int fx, int fy) { return ((fx * 7 + fy * 3) & 1) != 0; };
    const auto built = mc2terrain::buildCliffDenseMesh(2, 1, 4, [](int qx, int) { return qx == 0; }, trbl);
    REQUIRE(built);
    const DenseMesh& m = *built;
    // Quad 0: 17 x 17 lattice less 12 off-lattice vertices on each of its 3 block edges. Quad 1: its other fine corners (4 columns x 5 rows)
    // + one fan centre per boundary cell.
    CHECK(m.verts.size() == 289u - 36u + 20u + 4u);
    // 512 dense less 3 collapsed per block-edge cell (12 cells) + 4 fans of (4 corners + 3 shared edge vertices) + 12 plain cells x 2.
    CHECK(m.indices.size() == (512u - 36u + 4u * 7u + 12u * 2u) * 3u);
    checkWatertight(m, 2, 1);
    for (const V& x : unpack(m)) {
        const bool interior = x.x % 4 != 0 && x.y % 4 != 0;
        if (x.x > 16) {   // plain quad: fine corners and fan centres only
            CHECK((interior ? (x.x % 4 == 2 && x.y % 4 == 2) : (x.x % 4 == 0 && x.y % 4 == 0)));
        }
        if (x.x == 16) CHECK_FALSE(x.trbl);   // the dense/plain boundary: on the fine edge x = 4 (collinear with it)
        CHECK(x.trbl == (interior && trbl(x.x / 4, x.y / 4)));
    }
}

// Review r4: a dense cell on a block edge put D - 1 extra vertices on it, which the neighbour block (the fine mesh, or a plain facing cell)
// does not have: a T-junction, a crack once the relief moves them. Every block edge now holds only fine-lattice vertices.
TEST_CASE("cliff dense mesh: block edges hold only fine-lattice vertices, so any neighbour meets them") {
    const auto trbl = [](int fx, int fy) { return ((fx * 5 + fy) & 1) != 0; };
    const auto patterns = {+[](int, int) { return true; }, +[](int qx, int qy) { return ((qx + qy) & 1) == 0; },
                           +[](int qx, int qy) { return qx == 1 && qy == 0; }};
    for (const auto dense : patterns)
        for (int D : {2, 4}) {
            const auto built = mc2terrain::buildCliffDenseMesh(2, 2, D, dense, trbl);
            REQUIRE(built);
            checkWatertight(*built, 2, 2);
            const int last = 2 * 4 * D;
            for (const V& x : unpack(*built)) {
                if (x.x == 0 || x.x == last) CHECK(x.y % D == 0);
                if (x.y == 0 || x.y == last) CHECK(x.x % D == 0);
            }
        }
}

TEST_CASE("cliff dense mesh: D = 2 fallback past the UINT16 vertex limit") {
    const auto all = [](int, int) { return true; };
    const auto none = [](int, int) { return false; };
    CHECK(mc2terrain::buildCliffDenseMesh(16, 16, 4, all, none).has_value());   // 257^2 less 4 x 192 snapped edge vertices = 65281 fits
    CHECK_FALSE(mc2terrain::buildCliffDenseMesh(17, 16, 4, all, none).has_value());   // 273 x 257 less 4 x 204 / 192 > 65535
    const auto m = mc2terrain::buildCliffDenseMeshFallback(17, 16, all, none);
    REQUIRE(m);
    CHECK(m->D == 2);
    CHECK(m->verts.size() == 137u * 129u - 2u * 68u - 2u * 64u);
    const auto m4 = mc2terrain::buildCliffDenseMeshFallback(4, 4, all, none);
    REQUIRE(m4);
    CHECK(m4->D == 4);
    CHECK_FALSE(mc2terrain::buildCliffDenseMesh(1, 1, 3, all, none).has_value());   // odd D: no lattice fan centre
}

TEST_CASE("cliff quad flag: the MOVE rise threshold") {
    std::vector<float> h(9, 0.0f);
    CHECK_FALSE(mc2terrain::cliffQuadFlag(h.data(), 3, 0, 0));
    h[4] = 91.0f;   // (1,1): quad (0,0)'s SE corner, on its TL-BR diagonal (even parity)
    CHECK(mc2terrain::cliffQuadFlag(h.data(), 3, 0, 0));
    CHECK(mc2terrain::cliffQuadFlag(h.data(), 3, 1, 0));   // odd parity: (1,1) is quad (1,0)'s SW corner, on its TR-BL diagonal
    h[4] = 90.0f;
    CHECK_FALSE(mc2terrain::cliffQuadFlag(h.data(), 3, 0, 0));
}

// 909 r4 (owner 12-22): the relief ships on at amplitude 60; MC2_TERRAIN_CLIFF_DISPLACE=0 restores the flat cliffs.
TEST_CASE("cliff displace/on by default at amplitude 60, =0 turns it off") {
    {
        mc2::gate::ScopedOverride<"MC2_TERRAIN_CLIFF_DISPLACE"> on(nullptr);
        mc2::gate::ScopedOverride<"MC2_TERRAIN_CLIFF_DISPLACE_AMP"> amp(nullptr);
        mc2::gate::invalidateAll();
        CHECK(mc2::gate::get<"MC2_TERRAIN_CLIFF_DISPLACE">());
        CHECK(mc2::gate::get<"MC2_TERRAIN_CLIFF_DISPLACE_AMP">() == doctest::Approx(60.0));
    }
    {
        mc2::gate::ScopedOverride<"MC2_TERRAIN_CLIFF_DISPLACE"> off("0");
        mc2::gate::invalidateAll();
        CHECK_FALSE(mc2::gate::get<"MC2_TERRAIN_CLIFF_DISPLACE">());
    }
    mc2::gate::invalidateAll();
}

// Review r4 + r5: no relief from a height that is not the cliff rock, and none when no dense mesh can draw (the POM share would drop on flat geometry).
// The guard reads the rock layer itself (the vertex shader samples layer 2 alpha of the rock array), not bit 32 (layer 5 of another array).
TEST_CASE("cliff displace/frame amplitude: rock bound, its height varies, dense meshes live") {
    CHECK(mc2terrain::cliffDisplaceFrameAmp(60.0f, 1u | 2u, true, true) == 60.0f);
    CHECK(mc2terrain::cliffDisplaceFrameAmp(60.0f, 0u, true, true) == 0.0f);          // concrete detail off (fallback array, pending upload, Low preset)
    CHECK(mc2terrain::cliffDisplaceFrameAmp(60.0f, 1u, true, true) == 0.0f);          // detail bound, no rock layers: layer 2 alpha is road detail
    CHECK(mc2terrain::cliffDisplaceFrameAmp(60.0f, 1u | 2u, false, true) == 0.0f);    // a rock without a height: nothing may swell
    CHECK(mc2terrain::cliffDisplaceFrameAmp(60.0f, 1u | 2u | 32u, true, true) == 60.0f);   // bit 32 describes another array: it changes nothing
    CHECK(mc2terrain::cliffDisplaceFrameAmp(60.0f, 1u | 2u, true, false) == 0.0f);    // diag meshes not live: no dense block can draw
    CHECK(mc2terrain::cliffDisplaceFrameAmp(-5.0f, 1u | 2u, true, true) == 0.0f);
}

namespace {
std::vector<uint8_t> alphaImage(int side, uint8_t (*alpha)(int, int)) {
    std::vector<uint8_t> px(static_cast<size_t>(side) * side * 4, 77);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) px[(static_cast<size_t>(y) * side + x) * 4 + 3] = alpha(x, y);
    return px;
}
}  // namespace

TEST_CASE("cliff displace/frame amplitude: rock height varies = 60, constant alpha = 0") {
    using mc2terrain::rockHeightVaries;
    CHECK(rockHeightVaries(alphaImage(64, [](int x, int y) { return static_cast<uint8_t>((x * 3 + y * 5) & 255); })));
    CHECK(rockHeightVaries(alphaImage(32, [](int x, int) { return static_cast<uint8_t>(x * 6); })));   // a 32x32 image with height counts
    CHECK_FALSE(rockHeightVaries(alphaImage(64, [](int, int) { return uint8_t(0); })));
    CHECK_FALSE(rockHeightVaries(alphaImage(64, [](int, int) { return uint8_t(255); })));
    CHECK_FALSE(rockHeightVaries(alphaImage(64, [](int x, int) { return static_cast<uint8_t>(200 + (x & 7)); })));   // range 7 < 8
    CHECK_FALSE(rockHeightVaries({}));
    const bool flat = rockHeightVaries(alphaImage(64, [](int, int) { return uint8_t(255); }));
    CHECK(mc2terrain::cliffDisplaceFrameAmp(60.0f, 1u | 2u, flat, true) == 0.0f);
    const bool varied = rockHeightVaries(alphaImage(64, [](int x, int) { return static_cast<uint8_t>(x * 4); }));
    CHECK(mc2terrain::cliffDisplaceFrameAmp(60.0f, 1u | 2u, varied, true) == 60.0f);
}

namespace {
// A side x side cell map with relief in the rectangle [x0, x1) x [y0, y1) (cells).
std::vector<uint8_t> reliefRect(int side, int x0, int y0, int x1, int y1) {
    std::vector<uint8_t> c(static_cast<size_t>(side) * side, 0);
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) c[static_cast<size_t>(y) * side + x] = 1;
    return c;
}
}  // namespace

// Cliff foot (r5): walkable ground beside a cliff must not be lifted: the foot distance is 0 on every cell without relief and on its border, and
// rises by the distance from there, so the relief weight (smoothstep 0..24 of it) is 0 there. The tip had a soft 128 wu edge that lifted passable quads.
TEST_CASE("cliff displace/foot distance: 0 without relief and on its border, 24 or more two vertices further in") {
    const int side = 16;   // 4 x 4 quads
    const auto cells = reliefRect(side, 4, 4, 12, 12);
    const auto foot = [&](float xw, float yw) { return mc2terrain::cliffFootDistance(cells, side, xw, yw); };
    CHECK(foot(2 * 32.0f, 2 * 32.0f) == 0);              // a cell without relief
    CHECK(foot(3.5f * 32.0f, 8 * 32.0f) == 0);           // another one, beside the relief
    CHECK(foot(4 * 32.0f, 8 * 32.0f) == 0);              // the border between the two
    CHECK(foot(4 * 32.0f + 8.0f, 8 * 32.0f) == 8);       // one vertex (8 wu) in
    CHECK(foot(4 * 32.0f + 16.0f, 8 * 32.0f) == 16);
    CHECK(foot(4 * 32.0f + 24.0f, 8 * 32.0f) >= 24);     // three vertices in: the full weight
    CHECK(foot(8 * 32.0f, 8 * 32.0f) == 63);             // deep inside: capped
    CHECK(foot(0.0f, 0.0f) == 0);                        // the map corner
    CHECK(foot(-10.0f, 8 * 32.0f) == 0);                 // off the map counts as no relief
    // The relief meets the map border: the border cells outside the map are no relief.
    const auto edge = reliefRect(side, 0, 0, 16, 16);
    CHECK(mc2terrain::cliffFootDistance(edge, side, 0.0f, 8 * 32.0f) == 0);
    CHECK(mc2terrain::cliffFootDistance(edge, side, 8.0f, 8 * 32.0f) == 8);
    // The same on a shared block edge: two blocks of 2 x 2 quads (side 8 cells each) place the same vertices and read the same global cells.
    for (int D : {2, 4}) {
        const auto cellOf = [&](int blockX, int lx, int ly) {   // a lattice vertex of block (blockX, 0) at 1/D units, in wu from the map corner
            return mc2terrain::cliffFootDistance(cells, side, (static_cast<float>(blockX * 8) + static_cast<float>(lx) / static_cast<float>(D)) * 32.0f,
                                                 static_cast<float>(ly) / static_cast<float>(D) * 32.0f);
        };
        for (int ly = 0; ly <= 8 * D; ++ly) CHECK(cellOf(0, 8 * D, ly) == cellOf(1, 0, ly));   // right edge of block 0 = left edge of block 1
    }
    // Packed into dense meshes built from the same cells: both blocks store the same foot distance on the shared edge.
    for (int D : {2, 4}) {
        const auto build = [&](int blockX) {
            return mc2terrain::buildCliffDenseMesh(2, 2, D, [](int, int) { return true; }, [](int, int) { return false; },
                [&](int lx, int ly) { return mc2terrain::cliffFootDistance(cells, side, (static_cast<float>(blockX * 8) + static_cast<float>(lx) / static_cast<float>(D)) * 32.0f,
                                                                           static_cast<float>(ly) / static_cast<float>(D) * 32.0f); });
        };
        const auto left = build(0), right = build(1);
        REQUIRE(left);
        REQUIRE(right);
        std::map<int, int> a, b;
        for (const auto& v : left->verts) if ((v.x & 0x3FFF) == 8 * D) a[v.y & 1023] = (v.y >> 10) & 63;
        for (const auto& v : right->verts) if ((v.x & 0x3FFF) == 0) b[v.y & 1023] = (v.y >> 10) & 63;
        CHECK_FALSE(a.empty());
        CHECK(a == b);
    }
}

TEST_CASE("cliff displace/keep-out: passable, wall, gate, overlay, building block the quad; a tree blocks only its cells") {
    const int quads = 4, side = 16;
    const std::vector<uint8_t> flags(static_cast<size_t>(quads) * quads, 1);   // every quad is a cliff
    std::vector<uint8_t> keep(static_cast<size_t>(side) * side, 0);
    CHECK(mc2terrain::reliefCells(flags, keep, quads) == std::vector<uint8_t>(static_cast<size_t>(side) * side, 1));
    CHECK(mc2terrain::reliefCells(flags, {}, quads) == std::vector<uint8_t>(static_cast<size_t>(side) * side, 1));   // no upload: all flagged quads
    // Passable, wall, gate, overlay, cement, building and turret all block the whole quad (the game side calls keepOutQuad for each).
    mc2terrain::keepOutQuad(keep, side, 1, 2);
    auto cells = mc2terrain::reliefCells(flags, keep, quads);
    int blocked = 0;
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const bool inQuad = x / 4 == 1 && y / 4 == 2;
            CHECK(cells[static_cast<size_t>(y) * side + x] == (inQuad ? 0 : 1));
            blocked += cells[static_cast<size_t>(y) * side + x] == 0;
        }
    CHECK(blocked == 16);
    mc2terrain::keepOutQuad(keep, side, -1, 0);   // off the map: nothing
    mc2terrain::keepOutQuad(keep, side, 4, 0);
    CHECK(mc2terrain::reliefCells(flags, keep, quads) == cells);
    // A tree at the middle of cell (9, 9): its own cell only (8 wu of margin stays inside the 32 wu cell); at a cell border: the neighbour too.
    std::vector<uint8_t> trees(static_cast<size_t>(side) * side, 0);
    mc2terrain::keepOutTree(trees, side, 9.5f * 32.0f, 9.5f * 32.0f);
    CHECK(std::count(trees.begin(), trees.end(), 1) == 1);
    CHECK(trees[9 * side + 9] == 1);
    mc2terrain::keepOutTree(trees, side, 12.0f * 32.0f + 4.0f, 3.5f * 32.0f);   // 4 wu from the border: the cell west of it is within 8 wu
    CHECK(trees[3 * side + 12] == 1);
    CHECK(trees[3 * side + 11] == 1);
    CHECK(trees[3 * side + 13] == 0);
    CHECK(std::count(trees.begin(), trees.end(), 1) == 3);
    mc2terrain::keepOutTree(trees, side, -100.0f, 5000.0f);   // off the map: nothing, no crash
    mc2terrain::keepOutTree(trees, side, side * 32.0f + 100.0f, 5.0f);
    mc2terrain::keepOutTree(trees, side, 5.0f, -9.0f);
    CHECK(std::count(trees.begin(), trees.end(), 1) == 3);
    // The editor keeps every cell out: all flagged quads stay flat.
    std::vector<uint8_t> all(static_cast<size_t>(side) * side, 0);
    mc2terrain::keepOutAll(all);
    CHECK(std::count(all.begin(), all.end(), 1) == static_cast<long>(all.size()));
    std::vector<uint8_t> flaggedAll(static_cast<size_t>(quads) * quads, 1);
    const auto none = mc2terrain::reliefCells(flaggedAll, all, quads);
    CHECK(std::count(none.begin(), none.end(), 1) == 0);
    // Only flagged quads can have relief at all.
    std::vector<uint8_t> some(static_cast<size_t>(quads) * quads, 0);
    some[0] = 1;
    const auto flagged = mc2terrain::reliefCells(some, {}, quads);
    CHECK(std::count(flagged.begin(), flagged.end(), 1) == 16);
}

namespace {
using mc2terrain::CliffBlock;
// A 3 x 3 grid of 20 x 20 quad blocks; every block holds relief unless `flat`; f per block from `f`.
std::vector<CliffBlock> grid3(const std::array<float, 9>& f, const std::array<bool, 9>& relief) {
    std::vector<CliffBlock> b;
    for (int i = 0; i < 9; ++i) b.push_back({(i % 3) * 20, (i / 3) * 20, 20, 20, relief[static_cast<size_t>(i)], f[static_cast<size_t>(i)]});
    return b;
}
}  // namespace

TEST_CASE("cliff displace/corner weights: both blocks of a shared edge agree, a fading block takes its corners to 0") {
    std::array<bool, 9> all{}; all.fill(true);
    std::array<float, 9> f{}; f.fill(1.0f);
    // Every level, morph and visibility pattern of the centre block and its east neighbour.
    for (int mc = 0; mc <= 255; mc += 51)
        for (int me = 0; me <= 255; me += 51)
            for (bool eastRelief : {true, false}) {
                std::array<bool, 9> rel = all; rel[5] = eastRelief;
                std::array<float, 9> ff = f; ff[4] = 1.0f - mc / 255.0f; ff[5] = 1.0f - me / 255.0f;
                const auto w = mc2terrain::cliffCornerWeights(grid3(ff, rel));
                // Block 4's NE/SE corners are block 5's NW/SW corners: the same value.
                CHECK(w[4][1] == w[5][0]);
                CHECK(w[4][3] == w[5][2]);
                // The centre block's corners fall with its own f.
                for (int k = 0; k < 4; ++k) CHECK(w[4][static_cast<size_t>(k)] <= static_cast<int>(ff[4] * 63.0f + 0.5f));
            }
    // A level-1 block with relief (f = 0) takes the shared corners to 0, on both sides.
    std::array<float, 9> ff = f; ff[4] = 0.0f;
    auto w = mc2terrain::cliffCornerWeights(grid3(ff, all));
    for (int k = 0; k < 4; ++k) CHECK(w[4][static_cast<size_t>(k)] == 0);
    CHECK(w[5][0] == 0); CHECK(w[5][2] == 0); CHECK(w[3][1] == 0); CHECK(w[3][3] == 0); CHECK(w[1][2] == 0); CHECK(w[7][0] == 0);
    CHECK(w[5][1] == 63);   // the far corners of the east block are not touched
    // A flat (no relief) level-1 neighbour changes nothing.
    std::array<bool, 9> rel = all; rel[5] = false;
    ff = f; ff[5] = 0.0f;
    w = mc2terrain::cliffCornerWeights(grid3(ff, rel));
    for (int k = 0; k < 4; ++k) CHECK(w[4][static_cast<size_t>(k)] == 63);
    // A stitched or skirted block stays dense: only its own f decides; a block out of reach keeps f = 1 and leaves the corners at 63 (nothing jumps
    // in the step where it comes into reach, since reach never enters f).
    ff = f; w = mc2terrain::cliffCornerWeights(grid3(ff, all));
    for (const auto& b : w) for (uint8_t c : b) CHECK(c == 63);
    // The same corner from four blocks takes the smallest f.
    ff = f; ff[0] = 0.5f; ff[1] = 0.25f; ff[3] = 0.75f;
    w = mc2terrain::cliffCornerWeights(grid3(ff, all));
    CHECK(w[0][3] == w[1][2]);
    CHECK(w[0][3] == w[3][1]);
    CHECK(w[0][3] == w[4][0]);
    CHECK(w[4][0] == static_cast<int>(0.25f * 63.0f + 0.5f));
    // A block whose dense mesh could not be made (f = 0) zeroes its corners too.
    ff = f; ff[8] = 0.0f;
    w = mc2terrain::cliffCornerWeights(grid3(ff, all));
    CHECK(w[8][0] == 0); CHECK(w[4][3] == 0); CHECK(w[7][1] == 0); CHECK(w[5][2] == 0);
}

TEST_CASE("cliff displace/packed word and packed vertex") {
    const int32_t word = mc2terrain::packCliffWord(4, 63, 1, 32, 0);
    CHECK((word & 15) == 3);
    CHECK(((word >> 4) & 15) == 4);
    CHECK(((word >> 8) & 63) == 63);
    CHECK(((word >> 14) & 63) == 1);
    CHECK(((word >> 20) & 63) == 32);
    CHECK(((word >> 26) & 63) == 0);
    CHECK(mc2terrain::packCliffWord(2, 0, 0, 0, 0) != 0);   // the dense mark survives all-zero corners (the caller picks the fine mesh then)
    // Position and foot distance survive the round trip, for every value.
    for (int pos : {0, 1, 255, 512, 1023})
        for (int foot : {0, 1, 24, 62, 63}) {
            const int16_t y = mc2terrain::packDenseY(pos, foot);
            CHECK((y & 1023) == pos);
            CHECK(((y >> 10) & 63) == foot);
        }
    // A position above 1023 is refused by the builder (D = 2 and D = 4 over 1023 lattice units: 2 * 4 * 128 + 1).
    const auto all = [](int, int) { return true; };
    const auto none = [](int, int) { return false; };
    CHECK(mc2terrain::buildCliffDenseMesh(63, 1, 4, all, none).has_value());          // 63 * 4 * 4 = 1008 fits in 10 bits
    CHECK_FALSE(mc2terrain::buildCliffDenseMesh(64, 1, 4, all, none).has_value());    // 1024 does not
    const auto ok = mc2terrain::buildCliffDenseMesh(2, 2, 4, all, none, [](int x, int y) { return (x + y) & 63; });
    REQUIRE(ok);
    for (const auto& v : ok->verts) CHECK(((v.y >> 10) & 63) == ((((v.x & 0x3FFF) + (v.y & 1023))) & 63));
}

// No step at a level change (r5): the block's relief fraction f (cliffOwnFraction of its own morph) is 0 on both sides of every switch of its detail level, and moves by
// at most 0.08 per 1% of distance. Swept through the real chooseSseLevel, out and back (hysteresis).
TEST_CASE("cliff displace/no step at a level change") {
    using namespace mc2lod;
    LevelErrors e{};
    const float err[kLodStepCount] = {0.0f, 21.0f, 60.0f, 140.0f, 300.0f, 700.0f};   // wu; the smallest level-1 error of the stock cliff blocks is 21
    for (int k = 0; k < kLodStepCount; ++k) e[static_cast<size_t>(k)] = err[k];
    const float numerator = 1.0e6f;   // px * wu of the camera: error px = e * numerator / w^2
    const auto fOf = [](const LodPick& p) { return p.level == 0 ? mc2terrain::cliffOwnFraction(static_cast<uint32_t>(p.morph * 255.0f + 0.5f)) : 0.0f; };
    int prev = 0, switches = 0;
    bool sawOne = false, sawZero = false;
    for (int pass = 0; pass < 2; ++pass) {
        float w = pass == 0 ? 600.0f : 40000.0f;
        const float end = pass == 0 ? 40000.0f : 600.0f;
        LodPick last = chooseSseLevel(e, prev, 1.0f, numerator, w, 0.0f);
        prev = last.level;
        float lastF = fOf(last);
        while (pass == 0 ? w < end : w > end) {
            w *= pass == 0 ? 1.01f : 1.0f / 1.01f;
            const LodPick p = chooseSseLevel(e, prev, 1.0f, numerator, w, 0.0f);
            const float f = fOf(p);
            CHECK(std::fabs(f - lastF) <= 0.08f);   // per 1% of distance
            if (p.level != last.level) {
                ++switches;
                CHECK(f == 0.0f);        // both sides of the switch carry no relief (exactly, not within the last morph step)
                CHECK(lastF == 0.0f);
            }
            sawOne = sawOne || f == 1.0f; sawZero = sawZero || f == 0.0f;
            last = p; lastF = f; prev = p.level;
        }
    }
    CHECK(switches >= 2);
    CHECK(sawOne);
    CHECK(sawZero);
}

TEST_CASE("cliff relief ramp: no step steeper than 45 degrees at strength 60") {
    CHECK(mc2terrain::cliffReliefMaxSlope(60.0f, 24.0f) > 1.0f);   // the r5 wall
    CHECK(mc2terrain::cliffReliefMaxSlope(60.0f, static_cast<float>(mc2terrain::kCliffReliefRampWu)) <= 1.0f);
}

TEST_CASE("cliff relief foot: the sideways move never passes the foot distance (no rock over the ground)") {
    for (const float nxy : {0.2f, 0.7f, 1.0f}) CHECK(mc2terrain::cliffPushLimit(40.0f, nxy) * nxy <= 40.0f + 1e-3f);
    CHECK(mc2terrain::cliffPushLimit(0.0f, 0.7f) == 0.0f);   // nothing lifts at the foot itself (the old limit allowed 21 wu there)
}

TEST_CASE("cliff relief share: the push weight is 0 on the ground side of a cell edge and the old push inside the cliff") {
    CHECK(mc2terrain::cliffRockShare(0, 0, 0, 0, 0.0f, 0.0f) == 0.0f);      // all four flags 0: ground
    CHECK(mc2terrain::cliffRockShare(0, 0, 0, 0, 0.5f, 0.5f) == 0.0f);
    CHECK(mc2terrain::cliffRockShare(1, 1, 1, 1, 0.3f, 0.7f) == 1.0f);      // cell fully inside the cliff: unchanged
    CHECK(mc2terrain::cliffRockShare(1, 0, 1, 0, 1.0f, 0.5f) == 0.0f);      // cliff edge vertex on the ground column
    CHECK(mc2terrain::cliffRockShare(1, 0, 1, 0, 0.5f, 0.5f) == doctest::Approx(0.25f));   // halfway: a quarter
}

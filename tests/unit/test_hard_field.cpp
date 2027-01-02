#include "doctest.h"
#include "GameOS/gameos/hard_field.h"
#include "GameOS/gameos/hard_sources.h"
#include "GameOS/gameos/hard_audit.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <random>
using namespace mc2hard;

namespace {
using Sdf = std::function<double(double, double)>;  // signed wu distance, + inside, from the map corner (x right, y down)
constexpr double kNear = 40.0;                      // samples this close to the map edge feel the zero outside it

Sdf line(double deg, double cx, double cy) {
    const double a = deg * 3.14159265358979323846 / 180.0;
    return [=](double x, double y) { return std::cos(a) * (x - cx) + std::sin(a) * (y - cy); };
}
Sdf pad(double cx, double cy, double half) {
    return [=](double x, double y) {
        const double qx = std::fabs(x - cx) - half, qy = std::fabs(y - cy) - half;
        return -(std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0));
    };
}
struct Scene {
    int side;
    Sdf sdf[2];
    bool hard = false;
    uint8_t operator()(int plane, int sx, int sy) const {
        const double d = sdf[plane]((sx + 0.5) * kSampleWu, (sy + 0.5) * kSampleWu);
        return hard ? (d >= 0 ? 255 : 0) : static_cast<uint8_t>(std::clamp(std::lround(128 + 127 * d / 4), 0L, 255L));
    }
};
TileInfo none(int, int, int) { return {}; }
Scene uniform(double v) { return {6, {[=](double, double) { return v; }, [=](double, double) { return v; }}, true}; }
Scene stripes(int side, bool both) {
    const Sdf bars = [](double x, double) { return std::fmod(x, kTileWu) < kTileWu / 2 ? 2.0 : -2.0; };
    return {side, {bars, both ? bars : [](double, double) { return -1.0; }}, true};
}
// Largest |float (or decoded byte) - exact| over interior samples of the given tile rows within `reach` wu of the contour.
double worst(const Scene& s, int plane, int row0, int row1, double reach, bool decoded, const std::function<bool(double, double)>& keep = {}) {
    const double w = s.side * kTileWu;
    double err = 0;
    std::vector<float> d(kBlockBytes);
    for (int ty = row0; ty <= row1; ++ty)
        for (int tx = 0; tx < s.side; ++tx) {
            blockFloat(s.side, s, plane, tx, ty, d.data());
            for (int by = 1; by <= kTile; ++by)
                for (int bx = 1; bx <= kTile; ++bx) {
                    const double x = (tx * kTile + bx - 1 + 0.5) * kSampleWu, y = (ty * kTile + by - 1 + 0.5) * kSampleWu;
                    const double exact = s.sdf[plane](x, y);
                    if (std::fabs(exact) > reach || x < kNear || y < kNear || x > w - kNear || y > w - kNear || (keep && !keep(x, y))) continue;
                    const float v = d[by * kBlockSide + bx];
                    err = std::max(err, std::fabs((decoded ? decode(detail::quantise(v)) : v) - exact));
                }
        }
    return err;
}
uint8_t byteAt(const Field& f, int plane, int tx, int ty, int bx, int by) {
    const uint32_t i = f.records[2 * (size_t(ty) * f.side + tx) + plane] & kIndexMask;
    return i == 0 ? 0 : i == 1 ? 255 : f.blocks[size_t(i - 2) * kBlockBytes + by * kBlockSide + bx];
}
int borderMismatches(const Field& f, int plane, int& compared) {
    int bad = 0;
    for (int ty = 0; ty < f.side; ++ty)
        for (int tx = 0; tx < f.side; ++tx)
            for (int i = 0; i < kBlockSide; ++i)
                for (int k = 0; k < 2; ++k) {
                    if (tx + 1 < f.side) ++compared, bad += byteAt(f, plane, tx, ty, kTile + 1 - k, i) != byteAt(f, plane, tx + 1, ty, 1 - k, i);
                    if (ty + 1 < f.side) ++compared, bad += byteAt(f, plane, tx, ty, i, kTile + 1 - k) != byteAt(f, plane, tx, ty + 1, i, 1 - k);
                }
    return bad;
}
} // namespace

TEST_CASE("hard field: straight edges, four angles, ramp and hard levels") {
    for (double deg : {0.0, 17.0, 45.0, 73.0}) {
        Scene s{6};
        s.sdf[0] = s.sdf[1] = line(deg, 384.0 + 1.3, 384.0 + 0.7);
        const double f = worst(s, 0, 0, 5, 24, false), q = worst(s, 0, 0, 5, 24, true);
        s.hard = true;
        const double h = worst(s, 0, 0, 5, 24, false);
        std::printf("hard field t1-3 angle %g: float %.4f wu, byte %.4f wu, hard %.4f wu\n", deg, f, q, h);
        CHECK((f <= 0.15 && q <= 0.30 && h <= 2.9));
    }
}

TEST_CASE("hard field: square pad corner") {
    Scene s{6};
    s.sdf[0] = s.sdf[1] = pad(384.3, 383.6, 100.0);
    const double e = worst(s, 0, 0, 5, 3, false, [](double x, double y) { return std::fabs(x - 384.3) > 100.0 && std::fabs(y - 383.6) > 100.0; });
    std::printf("hard field t4 corner error %.4f wu\n", e);
    // Marching squares cuts a sharp corner by a chord inside one cell and no closing is allowed: 1.68 wu measured.
    CHECK(e <= 2.0);
}

TEST_CASE("hard field: blocks agree across tile borders; distanceAt steps") {
    Scene s{6};
    s.sdf[0] = line(0, 384.0, 100.0);   // edge exactly on a tile border
    s.sdf[1] = line(90, 100.0, 384.0);
    const Field f = build(s.side, s, none);
    for (int plane = 0; plane < 2; ++plane) {
        int compared = 0;
        const int bad = borderMismatches(f, plane, compared);
        std::printf("hard field t5 plane %d: %d rim bytes compared, %d differ\n", plane, compared, bad);
        CHECK((compared > 0 && bad == 0));
    }
    Scene t{6};
    t.sdf[0] = t.sdf[1] = line(17, 384.0 + 1.7, 192.0);
    const Field g = build(t.side, t, none);
    const float half = t.side * kTileWu / 2;
    float inner = 0, border = 0, prev = distanceAt(g, 0, -half + 0.5f, half - 192.0f, half);
    for (int x = 1; x < t.side * 128; ++x) {
        const float v = distanceAt(g, 0, -half + 0.5f + x, half - 192.0f, half);
        float& step = x % 128 == 0 ? border : inner;
        step = std::max(step, std::fabs(v - prev));
        prev = v;
    }
    std::printf("hard field t6 largest step: inside tiles %.4f wu, at borders %.4f wu\n", inner, border);
    CHECK((inner <= 1.5f && border <= inner + 0.05f));
}

TEST_CASE("hard field: saturation, hole, two planes") {
    Scene s{6};
    s.sdf[0] = s.sdf[1] = line(0, 384.0, 100.0);
    const Field f = build(s.side, s, none);
    const float half = s.side * kTileWu / 2;
    float lo = 0, hi = 0;
    for (uint8_t b : f.blocks) lo = std::min(lo, decode(b)), hi = std::max(hi, decode(b));
    std::printf("hard field t7 decoded extremes %.2f %.2f\n", lo, hi);
    CHECK((lo == -32.0f && hi == 31.75f));
    for (float off : {-200.0f, -100.0f, 100.0f, 200.0f}) CHECK(distanceAt(f, 0, off, 0, half) == (off < 0 ? -32.0f : 31.75f));
    const Sdf p = pad(384.0, 384.0, 12.0), inv = [=](double x, double y) { return -p(x, y); };
    Scene h{6, {inv, inv}};
    const float centre = distanceAt(build(h.side, h, none), 0, 0, 0, half);
    std::printf("hard field t8 hole centre %.3f wu\n", centre);
    CHECK(centre < 0);
    Scene two{6, {line(17, 384.0 + 1.3, 384.0 + 0.7), line(73, 384.0 - 2.1, 384.0 + 1.1)}};
    const double e0 = worst(two, 0, 1, 2, 24, false), e1 = worst(two, 1, 1, 2, 24, false);
    std::printf("hard field t9 slab %.4f wu, road %.4f wu\n", e0, e1);
    CHECK((e0 <= 0.15 && e1 <= 0.15));
}

TEST_CASE("hard field: empty and solid maps, record fields") {
    const auto info = [](int plane, int tx, int ty) { return TileInfo{uint8_t(plane + 1), uint8_t(tx % 8), uint8_t(ty % 4)}; };
    const Scene empty = uniform(-1.0), solid = uniform(1.0);
    const Field e = build(empty.side, empty, info), f = build(solid.side, solid, info);
    uint32_t perimeter = 0;
    for (int ty = 0; ty < solid.side; ++ty)
        for (int tx = 0; tx < solid.side; ++tx) {
            const bool edge = tx == 0 || ty == 0 || tx == solid.side - 1 || ty == solid.side - 1;
            perimeter += edge;
            for (int plane = 0; plane < 2; ++plane) {
                const size_t at = 2 * (size_t(ty) * f.side + tx) + plane;
                CHECK((e.records[at] & 0x7FFFFu) == 0);
                CHECK((f.records[at] & kIndexMask) >= (edge ? 2u : 1u));
                CHECK((f.records[at] >> 14) == (16u | unsigned(plane + 1) << 5 | unsigned(tx % 8) << 8 | unsigned(ty % 4) << 11));
                if (!edge) CHECK(decode(255) == distanceAt(f, plane, 0, 0, solid.side * kTileWu / 2));
            }
        }
    std::printf("hard field t10 empty blocks %u, solid blocks %u (perimeter tiles %u, two planes)\n", e.realBlocks(), f.realBlocks(), perimeter);
    CHECK((e.realBlocks() == 0 && f.realBlocks() == 2 * perimeter && e.peakScratchBytes == detail::kClassifyBytes + kBlockBytes));
}

TEST_CASE("hard field: block budget") {
    const Field over = build(80, stripes(80, true), none);
    std::printf("hard field t11 side 80 both planes: overflow %d, records %zu, blocks %zu\n", over.overflow, over.records.size(), over.blocks.size());
    CHECK((over.overflow && over.records.empty() && over.blocks.empty() && over.peakScratchBytes == sizeof(Workspace) + detail::kClassifyBytes));
    const Field fits = build(79, stripes(79, false), none);
    std::printf("hard field t12 side 79 one plane: overflow %d, blocks %u\n", fits.overflow, fits.realBlocks());
    CHECK((!fits.overflow && fits.realBlocks() == 79u * 79u));
}

TEST_CASE("hard field: cost, determinism") {
    constexpr int side = 120;
    const int n = side * kTile;
    std::vector<uint8_t> grid(size_t(n) * n, 0);
    int chosen = 0;
    for (int ty = 0; ty < side; ++ty)
        for (int tx = 0; tx < side; ++tx) {
            if ((uint32_t(tx) * 73856093u ^ uint32_t(ty) * 19349663u) % 100 >= 8) continue;
            ++chosen;
            for (int y = 12; y < 20; ++y)
                for (int x = 12; x < 20; ++x) grid[size_t(ty * kTile + y) * n + tx * kTile + x + (tx + ty) % 4] = 255;  // distinct payloads
        }
    const auto level = [&](int plane, int sx, int sy) -> uint8_t { return plane ? 0 : grid[size_t(sy) * n + sx]; };
    const auto t0 = std::chrono::steady_clock::now();
    const Field f = build(side, level, none);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("hard field t13 %d edge tiles: %.1f ms, %zu bytes, scratch %zu bytes, blocks %u\n", chosen, ms,
                f.records.size() * 4 + f.blocks.size(), f.peakScratchBytes, f.realBlocks());
    // The aim is 80 ms; 280 ms measured on a busy PC. 400 guards against a regression, the aim stays open.
    CHECK((f.realBlocks() == unsigned(chosen) && ms <= 400.0 && f.peakScratchBytes <= 64 * 1024 && f.peakScratchBytes == sizeof(Workspace) + kTransformLocals + detail::kClassifyBytes + kBlockBytes));
    Field r = f;
    const uint32_t count = r.realBlocks();
    for (uint32_t i = 0; i < count; ++i)
        std::copy_n(f.blocks.begin() + size_t(count - 1 - i) * kBlockBytes, kBlockBytes, r.blocks.begin() + size_t(i) * kBlockBytes);
    for (uint32_t& rec : r.records)
        if ((rec & kIndexMask) >= 2) rec = (rec & ~kIndexMask) | (2 + count - 1 - ((rec & kIndexMask) - 2));
    CHECK((digest(f) == digest(build(side, level, none)) && digest(f) == digest(r)));
    r.blocks[0] ^= 1;
    CHECK(digest(f) != digest(r));  // a changed byte is seen
}

namespace {
struct Grid {  // levels a test edits between rebuilds; counts reads outside the map
    int side, n;
    std::vector<uint8_t> g[2];
    mutable long outside = 0;
    explicit Grid(int s) : side(s), n(s * kTile), g{std::vector<uint8_t>(size_t(n) * n), std::vector<uint8_t>(size_t(n) * n)} {}
    uint8_t operator()(int plane, int x, int y) const {
        if (x < 0 || y < 0 || x >= n || y >= n) return ++outside, uint8_t(0);
        return g[plane][size_t(y) * n + x];
    }
    void box(int plane, int x0, int y0, int w, int h, uint8_t v) {
        for (int y = y0; y < y0 + h; ++y) std::fill_n(g[plane].begin() + size_t(y) * n + x0, w, v);
    }
    void bar(int plane, int tx, int ty, uint8_t v) { box(plane, tx * kTile + 12, ty * kTile + 12, 8, 8, v); }
};
bool sameAsBuild(const Field& f, const Grid& g) { return digest(f) == digest(build(g.side, g, none)); }
} // namespace

TEST_CASE("hard field: rebuildTiles equals a full build") {
    Grid g(12);
    g.box(0, 100, 90, 150, 150, 255);
    Field f = build(g.side, g, none);
    const uint64_t v0 = f.version;
    const mc2::save::Digest first = digest(f);
    const Field before = f;
    const uint32_t t = 5 * 12 + 5;
    g.box(1, 5 * kTile + 4, 5 * kTile + 6, 20, 9, 255);
    rebuildTiles(f, std::span<const uint32_t>(&t, 1), g, none);
    CHECK(sameAsBuild(f, g));
    CHECK(f.version > v0);
    bool listed = true;  // a block is listed exactly when its bytes moved, or it is new
    for (uint32_t i = 2; i < 2 + f.realBlocks(); ++i) {
        const bool moved = i >= 2 + before.realBlocks() || std::memcmp(f.blocks.data() + size_t(i - 2) * kBlockBytes, before.blocks.data() + size_t(i - 2) * kBlockBytes, kBlockBytes) != 0;
        listed &= moved == std::binary_search(f.changedBlocks.begin(), f.changedBlocks.end(), i);
    }
    CHECK((listed && !f.changedBlocks.empty()));
    g.box(1, 5 * kTile + 4, 5 * kTile + 6, 20, 9, 0);
    rebuildTiles(f, std::span<const uint32_t>(&t, 1), g, none);
    CHECK(digest(f) == first);
    // the map border and a corner, with a duplicate name: no read outside the map
    const uint32_t edge[] = {5, 0, 5, 11 * 12 + 11};
    g.box(1, 5 * kTile + 2, 0, 12, 6, 255);
    g.box(1, 0, 0, 5, 5, 255);
    g.box(0, 12 * kTile - 6, 12 * kTile - 6, 6, 6, 255);
    rebuildTiles(f, edge, g, none);
    std::printf("hard field t14 border and corner: %ld reads outside\n", g.outside);
    CHECK((sameAsBuild(f, g) && g.outside == 0));

    std::mt19937 rng(7);  // a road tile in and out at random places; live blocks must not leak
    for (int round = 0; round < 50; ++round) {
        const int tx = rng() % 12, ty = rng() % 12;
        const uint32_t one = ty * 12 + tx;
        g.bar(1, tx, ty, g(1, tx * kTile + 12, ty * kTile + 12) ? 0 : 255);
        rebuildTiles(f, std::span<const uint32_t>(&one, 1), g, none);
        REQUIRE(sameAsBuild(f, g));
    }
    CHECK(f.liveBlocks() == build(g.side, g, none).realBlocks());
}

TEST_CASE("hard field: rebuildTiles at the block budget, and cost") {
    Grid g(112);  // a bar in every tile of plane 0: exactly kMaxBlocks
    for (int ty = 0; ty < g.side; ++ty)
        for (int tx = 0; tx < g.side; ++tx) g.bar(0, tx, ty, 255);
    Field f = build(g.side, g, none);
    REQUIRE((!f.overflow && f.liveBlocks() == kMaxBlocks));
    const uint32_t t = 50 * 112 + 50;
    Field over = f;
    g.bar(1, 50, 50, 255);  // one block more than the budget
    rebuildTiles(over, std::span<const uint32_t>(&t, 1), g, none);
    CHECK((over.overflow && over.records.empty() && over.blocks.empty()));
    g.bar(0, 50, 50, 0);    // the block it loses makes room for the one it gains
    rebuildTiles(f, std::span<const uint32_t>(&t, 1), g, none);
    CHECK((!f.overflow && f.liveBlocks() == kMaxBlocks && sameAsBuild(f, g)));

    Grid h(120);
    h.box(0, 600, 600, 90, 90, 255);
    Field big = build(h.side, h, none);
    const uint32_t one = 40 * 120 + 40;
    h.bar(1, 40, 40, 255);
    const auto t0 = std::chrono::steady_clock::now();
    rebuildTiles(big, std::span<const uint32_t>(&one, 1), h, none);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("hard field t15 one tile of 120 x 120: %.2f ms\n", ms);
    CHECK(ms <= 2.0);
}

TEST_CASE("hard field: the game's fetch shape, two word planes of stride side + 1") {
    constexpr int side = 8, stride = side + 1;
    std::vector<uint32_t> words(2 * size_t(stride) * stride, 0);
    for (int r = 2; r <= 4; ++r)
        for (int c = 1; c <= 5; ++c) words[size_t(r) * stride + c] = 0x80000000u;                         // slab: pure
    for (int c = 0; c < side; ++c) words[size_t(stride) * stride + size_t(6) * stride + c] = 0x80000000u | 1;  // road art of layer 1 across row 6
    long outside = 0;
    const auto wordAt = [&](int plane, int row, int col) -> uint32_t {
        if (row < 0 || col < 0 || row >= stride || col >= stride) return 0;   // off the map, as the game's fetch
        const size_t i = size_t(plane) * stride * stride + size_t(row) * stride + col;
        outside += i >= words.size();
        return i < words.size() ? words[i] : 0;
    };
    const auto atlas16 = [](int layer, int, int) -> double { return layer == 1 ? 255.0 : 0.0; };
    const auto none_art = [](int, int, double, double) { return 0.0; };
    const auto level = [&](int plane, int x, int y) -> uint8_t {
        const int tx = x / kTile, ty = y / kTile, sx = x % kTile, sy = y % kTile;
        return plane == 0 ? slabLevel(true, ty, tx, sx, sy, 16, wordAt, atlas16)
                          : roadLevel(RoadSource::RoadArt, ty, tx, sx, sy, 16, wordAt, atlas16, none_art);
    };
    const auto info = [&](int plane, int tx, int ty) { return plane == 1 ? TileInfo{1, 1, 1} : TileInfo{wordAt(0, ty, tx) ? uint8_t(1) : uint8_t(0), 0, 1}; };
    const Field a = build(side, level, info), b = build(side, level, info);
    CHECK(outside == 0);
    CHECK((!a.overflow && a.liveBlocks() > 0));
    CHECK(digest(a) == digest(b));
    CHECK(decode(byteAt(a, kSlab, 3, 3, 10, 10)) >= 0.0f);   // inside the slab
    CHECK(decode(byteAt(a, kRoad, 3, 3, 10, 10)) < 0.0f);    // the road plane is empty there
}

TEST_CASE("hard field: PrepareHardField runs in the one function every load path calls, before the vegetation gate") {
    const auto root = std::filesystem::path(MC2_REPO_ROOT);
    const auto read = [&](const char* path) {
        std::ifstream file(root / path);
        REQUIRE(file.good());
        return std::string((std::istreambuf_iterator<char>(file)), {});
    };
    const std::string scatter = read("GameAdapters/GroundScatter.cpp");
    const auto body = scatter.find("bool loadMission(");
    REQUIRE(body != std::string::npos);
    const auto prepare = scatter.find("gos_terrain_indirect_PrepareHardField();", body);
    const auto gated = scatter.find("return load(", body);
    REQUIRE(prepare != std::string::npos);
    CHECK(prepare < gated);
    for (const auto* path : {"code/mission_init_load.cpp", "code/saveload_load.cpp", "editor/EditorData_terrain.cpp"}) {
        CAPTURE(path);
        CHECK(read(path).find("GroundScatter::loadMission(") != std::string::npos);
    }
    CHECK(read("GameAdapters/VegetationAdapter.cpp").find("PrepareHardField();") == std::string::npos);
}

TEST_CASE("hard field: the card packing keeps the records and puts each block on its cell") {
    Field f;
    f.side = 2;
    f.records.assign(8, 0);
    f.blocks.assign(size_t(kBlockBytes) * 6, 0);   // blocks 2..7; 3 and 4 are free, 7 survives
    for (int i = 0; i < 6; ++i) std::fill_n(f.blocks.begin() + size_t(i) * kBlockBytes, kBlockBytes, uint8_t(10 + i));
    f.blocks[size_t(5) * kBlockBytes + 1 * kBlockSide + 1] = 200;   // block 7, sample (0, 0)
    f.blocks[size_t(5) * kBlockBytes + 32 * kBlockSide + 32] = 201; // block 7, sample (31, 31)
    f.records[0] = 2; f.records[1] = 1; f.records[3] = 7 | (3u << 14);
    const GpuImage pack = packForGpu(f);
    REQUIRE(pack.valid());
    CHECK(pack.words[0] == kGpuMagic);
    CHECK(pack.words[1] == uint32_t(f.side));
    CHECK(pack.words[2] == pack.cellsPerRow);
    for (size_t i = 0; i < f.records.size(); ++i) CHECK(pack.words[4 + i] == f.records[i]);
    CHECK(pack.words.size() == 4 + f.records.size());
    // Highest live index 7 needs 6 cells: 3 per row, so the image is 3 cells wide and the freed 3 and 4 stay zero.
    CHECK(size_t(pack.cellsPerRow) * pack.cellsPerRow >= 6);
    CHECK(size_t(pack.cellsPerRow - 1) * (pack.cellsPerRow - 1) < 6);
    CHECK(pack.atlas.size() == size_t(pack.atlasSide) * pack.atlasSide);
    uint32_t px, py;
    gpuPixel(pack.cellsPerRow, 2, 0, 0, px, py);
    CHECK(px == 1); CHECK(py == 1);
    gpuPixel(pack.cellsPerRow, 2, 31, 31, px, py);
    CHECK(px == 32); CHECK(py == 32);
    gpuPixel(pack.cellsPerRow, 2 + pack.cellsPerRow, 0, 0, px, py);
    CHECK(px == 1); CHECK(py == 1 + kBlockSide);
    CHECK(pack.atlas[size_t(1) * pack.atlasSide + 1] == 10);      // block 2 sample (0, 0) is its rim-shifted pixel
    gpuPixel(pack.cellsPerRow, 7, 0, 0, px, py);
    CHECK(pack.atlas[size_t(py) * pack.atlasSide + px] == 200);
    gpuPixel(pack.cellsPerRow, 7, 31, 31, px, py);
    CHECK(pack.atlas[size_t(py) * pack.atlasSide + px] == 201);
    gpuPixel(pack.cellsPerRow, 3, 5, 5, px, py);
    CHECK(pack.atlas[size_t(py) * pack.atlasSide + px] == 0);     // freed block: no bytes
}

TEST_CASE("hard field: an empty or overflowed field packs as the invalid dummy") {
    const GpuImage none = packForGpu(Field{});
    CHECK_FALSE(none.valid());
    CHECK(none.words.size() == 4);
    CHECK(none.words[3] == 0);
    CHECK(none.atlasSide == 1);
    CHECK(none.atlas.size() == 1);
}

TEST_CASE("hard audit: each differing sample lands in the class that explains it, and the rest is unexplained") {
    using namespace mc2hard::audit;
    constexpr int side = 8, n = side * kTile;
    std::vector<uint8_t> level[2] = {std::vector<uint8_t>(size_t(n) * n, 0), std::vector<uint8_t>(size_t(n) * n, 0)};
    std::vector<Tile> tiles(size_t(side) * side);
    const auto tile = [&](int tx, int ty) -> Tile& { return tiles[size_t(ty) * side + tx]; };
    const auto fill = [&](int plane, int tx, int ty) {
        for (int y = 0; y < kTile; ++y)
            for (int x = 0; x < kTile; ++x) level[plane][size_t(ty * kTile + y) * n + tx * kTile + x] = 255;
    };
    struct Case { int tx, ty, expect; };   // one sample at the tile centre is where the coverage disagrees
    const std::vector<Case> cases = {{1, 1, 1}, {3, 1, 2}, {5, 1, 4}, {1, 4, 7}, {5, 4, 0}};
    tile(1, 1).slabSource = SlabSource::CookedCorner; fill(0, 1, 1);
    tile(3, 1).maskOffTransition = true;
    tile(5, 1).roadSource = RoadSource::NoImage; tile(5, 1).roadOwner = kOwnerOverlayPass; tile(5, 1).kind = 1; fill(1, 5, 1);
    tile(1, 4).slabSource = SlabSource::OwnAlpha; fill(0, 1, 4);
    tile(5, 4).slabSource = SlabSource::Pure; fill(0, 5, 4);
    const auto centre = [&](const Case& c) { return std::pair{c.tx * kTile + kTile / 2, c.ty * kTile + kTile / 2}; };
    const auto [holeX, holeY] = centre(cases[3]);
    level[0][size_t(holeY) * n + holeX] = 127;   // a contour within one sample

    const Field f = build(side, [&](int plane, int x, int y) { return level[plane][size_t(y) * n + x]; }, [&](int plane, int tx, int ty) {
        const Tile& t = tile(tx, ty);
        TileInfo ti;
        if (plane == 0) { ti.source = uint8_t(t.slabSource); ti.owner = t.slabSource != SlabSource::None; }
        else {
            ti.source = uint8_t(t.roadSource);
            ti.kind = t.roadSource != RoadSource::None ? t.kind : 0;
            ti.owner = t.roadOwner == kOwnerOverlayPass ? 2 : 0;
        }
        return ti;
    });
    Input in;
    in.field = &f; in.side = side; in.halfMap = side * kTileWu / 2;
    in.level[0] = &level[0]; in.level[1] = &level[1]; in.tiles = &tiles;
    const auto cpu = [&](float wx, float wy) {
        const int x = int(std::floor((wx + in.halfMap) / kSampleWu)), y = int((in.halfMap - wy) / kSampleWu);
        bool flipped = false;
        for (const Case& c : cases) flipped |= centre(c) == std::pair{x, y};
        return drawnAt(in, x, y) != flipped;
    };
    const Corner closed{worldX(in, holeX), worldY(in, holeY), true}, open{worldX(in, 7 * kTile + 5), worldY(in, 7 * kTile + 5), true};
    const auto rule = [](int row, int col, float, float) { return row == 1 && col == 3 ? 1.0f : 0.0f; };   // the corner rule reaches only the mask-off tile
    const Result r = run(in, cpu, rule, {closed, open});
    CHECK(r.ok);
    CHECK(r.slab == 0); CHECK(r.road == 0); CHECK(r.uni == 0); CHECK(r.rec == 0);
    CHECK(r.maxNear <= 1.0);
    for (const Case& c : cases) {
        CAPTURE(c.expect);
        CHECK(r.b[c.expect] == size_t(std::count_if(cases.begin(), cases.end(), [&](const Case& o) { return o.expect == c.expect; })));
        REQUIRE(r.bAt[c.expect].count > 0);
        CHECK(r.bAt[c.expect].x[0] == doctest::Approx(worldX(in, centre(c).first)));
    }
    CHECK(r.c1 == 1); CHECK(r.c2 == 1);
    CHECK(r.holes == 1);

    Field broken = f;   // a tile of slab that the field lost must show as differing signs
    broken.records[2 * (size_t(1) * side + 1)] &= ~kIndexMask;
    in.field = &broken;
    CHECK(run(in, cpu, rule, {}).slab > 0);
}

TEST_CASE("hard audit: a corner-rule or mask-off sample the corner rule does not explain is unexplained") {
    using namespace mc2hard::audit;
    Tile corner, maskOff;
    corner.slabSource = SlabSource::CookedCorner;
    maskOff.maskOffTransition = true;
    CHECK(classifyB(corner, true, false, 0, 0, 0, false) == 0);     // hard only because of the overlay art
    CHECK(classifyB(maskOff, true, false, 0, 0, 0, false) == 0);
    CHECK(classifyB(corner, false, true, 255, 0, 9, true) == 0);    // the rule is hard too: it does not explain the miss
    CHECK(classifyB(corner, false, true, 255, 0, 9, false) == 1);
    CHECK(classifyB(maskOff, true, false, 0, 0, 0, true) == 2);
}

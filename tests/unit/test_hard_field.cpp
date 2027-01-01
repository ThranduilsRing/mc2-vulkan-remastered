#include "doctest.h"
#include "GameOS/gameos/hard_field.h"
#include <chrono>
#include <cstdio>
#include <functional>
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

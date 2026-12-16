#include "doctest.h"
#include "terrain_gi.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <stdexcept>

TEST_CASE("terrain GI transports sky and bounded first-hit colour into a valley") {
    using namespace mc2terrain::gi;
    std::vector<float> grid(49);
    std::vector<uint8_t> colour{255, 0, 0, 255};
    Source src{grid, 7, 448, colour, 1, 1, -448, 448, 768};
    const auto cook = [&] { return bake(src, 5, 128); };
    const auto centre = [](const auto& data, size_t channel) {
        uint16_t value;
        std::memcpy(&value, data.data() + sizeof(Header) + 12*8 + channel*2, 2);
        return value;
    };
    const auto flat = cook();
    CHECK(centre(flat, 3) == 0x3c00);
    CHECK(centre(flat, 0) == 0);
    for (size_t i = 0; i < grid.size(); ++i) grid[i] = 16.f * (i%7);
    CHECK(centre(cook(), 3) == 0x3c00);
    std::fill(grid.begin(), grid.end(), 0.f);
    for (int y = 0; y < 7; ++y)
        for (int x = 0; x < 7; ++x)
            if (x < 2 || x > 4 || y < 2 || y > 4) grid[y*7+x] = 384;
    CHECK(validatedSide(flat, src) == 0);
    auto red = cook();
    CHECK(validatedSide(red, src) == 5);
    CHECK(red == cook());
    CHECK(centre(red, 3) < 0x3c00);
    CHECK(centre(red, 0) > 0);
    CHECK(centre(red, 0) <= 0x3666); // half(0.4)
    CHECK(centre(red, 1) == 0);
    CHECK(centre(red, 2) == 0);
    colour[1] = colour[2] = 255;
    CHECK(validatedSide(red, src) == 0);
    auto neutral = cook();
    CHECK(centre(neutral, 0) == centre(neutral, 1));
    CHECK(centre(neutral, 0) == centre(neutral, 2));
    neutral.back() ^= 1;
    CHECK(validatedSide(neutral, src) == 0);
    neutral.pop_back();
    CHECK(validatedSide(neutral, src) == 0);
    std::fill(colour.begin(), colour.end(), 0);
    CHECK(centre(cook(), 0) == 0);
}

namespace {
using namespace mc2terrain::gi;
constexpr uint32_t kV = 7;
uint16_t texel(const std::vector<uint8_t>& data, size_t index, size_t channel) {
    uint16_t value;
    std::memcpy(&value, data.data() + sizeof(Header) + index*8 + channel*2, 2);
    return value;
}
template<class T> void patch(std::vector<uint8_t>& bytes, size_t offset, T value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}
Source makeSource(const std::vector<float>& grid, const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h) {
    return Source{grid, kV, 448, rgba, w, h, -448, 448, 768};
}
std::vector<float> valley(float base) {
    std::vector<float> g(kV*kV, base);
    for (uint32_t y = 0; y < kV; ++y)
        for (uint32_t x = 0; x < kV; ++x)
            if (x < 2 || x > 4 || y < 2 || y > 4) g[y*kV+x] = base + 384;
    return g;
}
} // namespace

TEST_CASE("terrain GI exposed receiver sees more sky than an enclosed one") {
    const auto grid = valley(0);
    const std::vector<uint8_t> rgba{255, 0, 0, 255};
    const auto out = bake(makeSource(grid, rgba, 1, 1), 5, 128);
    CHECK(texel(out, 0, 3) == 0x3c00);   // rim plateau
    CHECK(texel(out, 12, 3) < texel(out, 0, 3));
}

TEST_CASE("terrain GI planar slopes keep full sky on both triangle halves, also at high elevation") {
    const std::vector<uint8_t> rgba{200, 200, 200, 255};
    for (float base : {0.f, 262144.f}) {       // 262144 / 128 = 2048 cell units
        for (float step : {64.f, 256.f}) {      // 27 and 63 degrees
            std::vector<float> grid(kV*kV);
            for (uint32_t i = 0; i < grid.size(); ++i) grid[i] = base + step * float((i%kV) + (i/kV));
            const auto out = bake(makeSource(grid, rgba, 1, 1), 7, 64);
            for (size_t t = 0; t < 49; ++t) CHECK(texel(out, t, 3) == 0x3c00);
        }
    }
    const auto grid = valley(262144.f);
    const auto out = bake(makeSource(grid, std::vector<uint8_t>{255, 0, 0, 255}, 1, 1), 5, 128);
    CHECK(texel(out, 12, 3) < 0x3c00);
    CHECK(texel(out, 12, 0) > 0);
}

TEST_CASE("terrain GI non-uniform atlas follows world orientation") {
    const std::vector<uint8_t> red{255, 0, 0, 255}, green{0, 255, 0, 255};
    for (bool swap : {false, true}) {
        // Wall on the east (x >= 5): u past 0.5 -> right pixel.
        std::vector<float> east(kV*kV, 0.f);
        for (uint32_t y = 0; y < kV; ++y) for (uint32_t x = 5; x < kV; ++x) east[y*kV+x] = 384;
        std::vector<uint8_t> row;
        for (auto* c : swap ? std::array{&green, &red} : std::array{&red, &green}) row.insert(row.end(), c->begin(), c->end());
        const auto e = bake(makeSource(east, row, 2, 1), 5, 128);
        CHECK(texel(e, 12, swap ? 0 : 1) > 0);
        CHECK(texel(e, 12, swap ? 1 : 0) == 0);
        // Wall on the south (y >= 5): v past 0.5 -> bottom row (rows stored north to south).
        std::vector<float> south(kV*kV, 0.f);
        for (uint32_t y = 5; y < kV; ++y) for (uint32_t x = 0; x < kV; ++x) south[y*kV+x] = 384;
        const auto s = bake(makeSource(south, row, 1, 2), 5, 128);
        CHECK(texel(s, 12, swap ? 0 : 1) > 0);
        CHECK(texel(s, 12, swap ? 1 : 0) == 0);
    }
}

TEST_CASE("terrain GI rejects bad sources and sampling settings with invalid_argument") {
    const std::vector<uint8_t> rgba{255, 0, 0, 255};
    auto grid = valley(0);
    CHECK_NOTHROW(bake(makeSource(grid, rgba, 1, 1), 2, 1));   // degenerate but legal
    const auto pristine = bake(makeSource(grid, rgba, 1, 1), 2, 1);
    CHECK(validatedSide(pristine, makeSource(grid, rgba, 1, 1)) == 2);
    for (uint32_t side : {0u, 1u, 1025u}) CHECK_THROWS_AS(bake(makeSource(grid, rgba, 1, 1), side, 4), std::invalid_argument);
    for (uint32_t rays : {0u, 129u}) CHECK_THROWS_AS(bake(makeSource(grid, rgba, 1, 1), 4, rays), std::invalid_argument);
    for (float bad : {NAN, INFINITY, -INFINITY, 2e7f}) {
        auto g = grid; g[10] = bad;
        CHECK_THROWS_AS(bake(makeSource(g, rgba, 1, 1), 4, 4), std::invalid_argument);
        CHECK(validatedSide(pristine, makeSource(g, rgba, 1, 1)) == 0);
    }
    const std::vector<float> none;
    CHECK_THROWS_AS(bake(Source{none, kV, 448, rgba, 1, 1, -448, 448, 768}, 4, 4), std::invalid_argument);
    CHECK(validatedSide(pristine, Source{none, kV, 448, rgba, 1, 1, -448, 448, 768}) == 0);
    CHECK_THROWS_AS(bake(Source{grid, kV, 448, std::vector<uint8_t>{}, 1, 1, -448, 448, 768}, 4, 4), std::invalid_argument);
    CHECK_THROWS_AS(bake(Source{grid, kV, 448, rgba, 1, 1, -448, 448, 0}, 4, 4), std::invalid_argument);
    CHECK_THROWS_AS(bake(Source{grid, kV, 100, rgba, 1, 1, -448, 448, 768}, 4, 4), std::invalid_argument);
    grid[0] += 1;   // height source changed after the bake
    CHECK(validatedSide(pristine, makeSource(grid, rgba, 1, 1)) == 0);
}

TEST_CASE("terrain GI header mismatches each invalidate on a pristine copy") {
    const std::vector<uint8_t> rgba{255, 0, 0, 255};
    const auto grid = valley(0);
    const auto src = makeSource(grid, rgba, 1, 1);
    const auto pristine = bake(src, 5, 16);
    REQUIRE(validatedSide(pristine, src) == 5);
    const auto bad = [&](auto fn) { auto b = pristine; fn(b); return validatedSide(b, src); };
    CHECK(bad([](auto& b) { patch<uint32_t>(b, offsetof(Header, magic), 0); }) == 0);
    CHECK(bad([](auto& b) { patch<uint32_t>(b, offsetof(Header, side), 6); }) == 0);
    CHECK(bad([](auto& b) { patch<uint32_t>(b, offsetof(Header, side), 1); }) == 0);
    CHECK(bad([](auto& b) { patch<uint32_t>(b, offsetof(Header, rays), 0); }) == 0);
    CHECK(bad([](auto& b) { patch<uint32_t>(b, offsetof(Header, rays), 129); }) == 0);
    CHECK(bad([](auto& b) { patch<uint32_t>(b, offsetof(Header, vertices), kV + 1); }) == 0);
    CHECK(bad([](auto& b) { patch<float>(b, offsetof(Header, atlasX), 0.f); }) == 0);
    CHECK(bad([](auto& b) { patch<float>(b, offsetof(Header, atlasY), 0.f); }) == 0);
    CHECK(bad([](auto& b) { patch<float>(b, offsetof(Header, atlasSpan), 1.f); }) == 0);
    CHECK(bad([](auto& b) { patch<float>(b, offsetof(Header, halfMap), 1.f); }) == 0);
    CHECK(bad([](auto& b) { patch<uint32_t>(b, offsetof(Header, width), 2); }) == 0);
    CHECK(bad([](auto& b) { patch<uint32_t>(b, offsetof(Header, height), 2); }) == 0);
    CHECK(bad([](auto& b) { patch<uint64_t>(b, offsetof(Header, geometry), 1); }) == 0);
    CHECK(bad([](auto& b) { patch<uint64_t>(b, offsetof(Header, colour), 1); }) == 0);
    CHECK(bad([](auto& b) { patch<uint64_t>(b, offsetof(Header, checksum), 1); }) == 0);
    CHECK(bad([](auto& b) { b.pop_back(); }) == 0);
    CHECK(bad([](auto& b) { b.push_back(0); }) == 0);
    CHECK(bad([](auto& b) { b.resize(sizeof(Header) - 1); }) == 0);
    CHECK(bad([](auto&) {}) == 5);
}

TEST_CASE("terrain GI bumpy terrain is byte-identical across two bakes in one process") {
    std::vector<float> grid(kV*kV);
    for (uint32_t i = 0; i < grid.size(); ++i) grid[i] = float((i*37u) % 11u) * 40.f;
    const std::vector<uint8_t> rgba{10, 200, 90, 255, 240, 30, 30, 255};
    const auto src = makeSource(grid, rgba, 2, 1);
    const auto a = bake(src, 8, 16), b = bake(src, 8, 16);
    CHECK(a == b);
    CHECK(a.size() == sizeof(Header) + 8*8*8);
    for (size_t t = 0; t < 64; ++t) CHECK(texel(a, t, 3) <= 0x3c00);
}

// ---- slice 2a: CPU reference sampler (sampleBake) ----
namespace {
constexpr uint32_t kSide = 6;     // cells == 6, so texel centres land on exact cell halves (128-unit cells)
struct Bumpy {
    std::vector<float> grid;
    std::vector<uint8_t> rgba{10, 200, 90, 255, 240, 30, 30, 255};
    Bumpy() : grid(kV*kV) { for (uint32_t i = 0; i < grid.size(); ++i) grid[i] = float((i*37u) % 11u) * 40.f;
        // Walls east and south of the NW corner texel, and a lower wall north-east of the SW one; NE stays open.
        for (uint32_t k = 0; k <= 2; ++k) { grid[k*kV + 2] = 1500; grid[2*kV + k] = 1500; }
        for (uint32_t k = 0; k <= 2; ++k) { grid[(4 + k)*kV + 2] = 700; }
    }
    Source src() const { return makeSource(grid, rgba, 2, 1); }
};
float centreX(uint32_t col) { return 128.f*(col + .5f) - 448.f; }     // west -> east
float centreY(uint32_t row) { return 448.f - 128.f*(row + .5f); }     // row 0 is north
float decode(const std::vector<uint8_t>& d, size_t index, size_t c) {  // reference decode of normal halves only
    const uint16_t h = texel(d, index, c);
    return h ? std::ldexp(float(1024 + (h & 1023)), int((h >> 10) & 31) - 25) : 0.f;
}
void reseal(std::vector<uint8_t>& b) {
    patch<uint64_t>(b, offsetof(Header, checksum), hash(std::span<const uint8_t>(b).subspan(sizeof(Header))));
}
bool near(float a, float b, float tol = 1e-6f) { return std::abs(a - b) <= tol; }
bool same(const Sample& s, const std::vector<uint8_t>& d, size_t i) {
    return near(s.r, decode(d, i, 0)) && near(s.g, decode(d, i, 1)) && near(s.b, decode(d, i, 2)) && near(s.sky, decode(d, i, 3));
}
} // namespace

TEST_CASE("terrain GI sampler: texel centres equal decoded texels in world orientation") {
    const Bumpy b; const auto src = b.src();
    const auto d = bake(src, kSide, 16);
    REQUIRE(validatedSide(d, src) == kSide);
    // Distinct corners so an x/y swap or a row flip cannot pass.
    const auto differs = [&](size_t i, size_t j) {
        for (size_t c = 0; c < 4; ++c) if (texel(d, i, c) != texel(d, j, c)) return true;
        return false;
    };
    REQUIRE(differs(0, kSide - 1));
    REQUIRE(differs(0, kSide*(kSide - 1)));
    REQUIRE(differs(kSide - 1, kSide*(kSide - 1)));
    for (uint32_t row = 0; row < kSide; ++row)
        for (uint32_t col = 0; col < kSide; ++col) {
            const auto s = sampleBake(d, src, centreX(col), centreY(row));
            REQUIRE(s);
            CHECK(same(*s, d, row*kSide + col));
        }
}

TEST_CASE("terrain GI sampler: midpoints are means and the field is continuous across texel boundaries") {
    const Bumpy b; const auto src = b.src();
    const auto d = bake(src, kSide, 16);
    float spread = 0;
    for (size_t i = 0; i < kSide*kSide; ++i) for (size_t c = 0; c < 4; ++c) spread = std::max(spread, decode(d, i, c));
    for (uint32_t row = 0; row < kSide; ++row)
        for (uint32_t col = 0; col + 1 < kSide; ++col) {
            const auto m = sampleBake(d, src, centreX(col) + 64, centreY(row));
            REQUIRE(m);
            const size_t i = row*kSide + col;
            CHECK(near(m->r, .5f*(decode(d, i, 0) + decode(d, i + 1, 0))));
            CHECK(near(m->sky, .5f*(decode(d, i, 3) + decode(d, i + 1, 3))));
        }
    for (uint32_t row = 0; row + 1 < kSide; ++row) {   // vertical midpoint
        const auto m = sampleBake(d, src, centreX(2), centreY(row) - 64);
        REQUIRE(m);
        CHECK(near(m->sky, .5f*(decode(d, row*kSide + 2, 3) + decode(d, (row + 1)*kSide + 2, 3))));
    }
    // Along one axis a bilinear field moves at most spread per 128-unit texel pitch, so taps 2e apart differ by at
    // most 2e*spread/128; 1e-5 absorbs float rounding of the coordinates. Probe every centre line and edge line.
    const float e = 0.01f, tol = 2*e*spread/128.f + 1e-5f;
    for (int k = 0; k <= int(kSide)*2; ++k) {
        const float line = -448.f + 64.f*k;   // centres on odd k, edges on even k
        for (float other : {-300.f, -17.f, 211.f}) {
            const auto ax = sampleBake(d, src, line - e, other), bx = sampleBake(d, src, line + e, other);
            const auto ay = sampleBake(d, src, other, line - e), by = sampleBake(d, src, other, line + e);
            REQUIRE((ax && bx && ay && by));
            for (auto [p, q] : {std::pair{*ax, *bx}, std::pair{*ay, *by}}) {
                CHECK(std::abs(p.r - q.r) <= tol); CHECK(std::abs(p.g - q.g) <= tol);
                CHECK(std::abs(p.b - q.b) <= tol); CHECK(std::abs(p.sky - q.sky) <= tol);
            }
        }
    }
}

TEST_CASE("terrain GI sampler: outside the atlas span clamps to the edge texel") {
    const Bumpy b; const auto src = b.src();
    const auto d = bake(src, kSide, 16);
    const auto at = [&](float x, float y) { auto s = sampleBake(d, src, x, y); REQUIRE(s); return *s; };
    CHECK(same(at(-1e6f, 1e6f), d, 0));                              // north-west corner
    CHECK(same(at(1e6f, 1e6f), d, kSide - 1));                       // north-east
    CHECK(same(at(-1e6f, -1e6f), d, kSide*(kSide - 1)));             // south-west
    CHECK(same(at(1e6f, -1e6f), d, kSide*kSide - 1));                // south-east
    CHECK(same(at(-448.f, centreY(3)), d, 3*kSide));                 // west boundary, mid row: half texel out
    CHECK(same(at(-1e6f, centreY(3)), d, 3*kSide));
    CHECK(same(at(centreX(2), -1e6f), d, kSide*(kSide - 1) + 2));
}

TEST_CASE("terrain GI sampler: non-uniform atlas keeps x east and y north") {
    const std::vector<uint8_t> row{255, 0, 0, 255, 255, 0, 0, 255};
    // Wall on the east: receivers west of it see it (bounce); the plateau on top of it sees only sky.
    std::vector<float> east(kV*kV, 0.f);
    for (uint32_t y = 0; y < kV; ++y) for (uint32_t x = 5; x < kV; ++x) east[y*kV+x] = 384;
    const auto src = makeSource(east, row, 2, 1);
    const auto d = bake(src, 5, 128);
    const auto w = sampleBake(d, src, -360.f, 0), e = sampleBake(d, src, 360.f, 0);
    REQUIRE((w && e));
    CHECK(w->r > e->r);
    // Wall on the south (rows are stored north to south, so south is negative world y): the north side sees it.
    std::vector<float> south(kV*kV, 0.f);
    for (uint32_t y = 5; y < kV; ++y) for (uint32_t x = 0; x < kV; ++x) south[y*kV+x] = 384;
    const auto src2 = makeSource(south, row, 2, 1);
    const auto d2 = bake(src2, 5, 128);
    const auto n = sampleBake(d2, src2, 0, 360.f), s = sampleBake(d2, src2, 0, -360.f);
    REQUIRE((n && s));
    CHECK(n->r > s->r);
}

TEST_CASE("terrain GI sampler: non-finite and signed-zero coordinates") {
    const Bumpy b; const auto src = b.src();
    const auto d = bake(src, kSide, 16);
    for (float bad : {NAN, INFINITY, -INFINITY}) {
        CHECK_FALSE(sampleBake(d, src, bad, 0));
        CHECK_FALSE(sampleBake(d, src, 0, bad));
    }
    const auto pz = sampleBake(d, src, 0.f, 0.f), nz = sampleBake(d, src, -0.f, -0.f);
    REQUIRE((pz && nz));
    CHECK(pz->r == nz->r); CHECK(pz->g == nz->g); CHECK(pz->b == nz->b); CHECK(pz->sky == nz->sky);
}

TEST_CASE("terrain GI sampler: corrupt, truncated and mismatched bytes fail") {
    const Bumpy b; const auto src = b.src();
    const auto d = bake(src, kSide, 16);
    REQUIRE(sampleBake(d, src, 0, 0));
    CHECK_FALSE(sampleBake(std::span<const uint8_t>{}, src, 0, 0));
    for (size_t n : {size_t(0), sizeof(Header) - 1, sizeof(Header), d.size() - 1})
        CHECK_FALSE(sampleBake(std::span<const uint8_t>(d).first(n), src, 0, 0));
    auto flip = d; flip[sizeof(Header) + 3] ^= 1;
    CHECK_FALSE(sampleBake(flip, src, 0, 0));                          // payload checksum
    auto grid2 = b.grid; grid2[5] += 1;
    CHECK_FALSE(sampleBake(d, makeSource(grid2, b.rgba, 2, 1), 0, 0)); // other geometry
    auto longer = d; longer.push_back(0);
    CHECK_FALSE(sampleBake(longer, src, 0, 0));
    const std::vector<float> none;
    CHECK_FALSE(sampleBake(d, Source{none, kV, 448, b.rgba, 2, 1, -448, 448, 768}, 0, 0));
}

TEST_CASE("terrain GI sampler: half decode special values (non-finite payload is rejected)") {
    const Bumpy b; const auto src = b.src();
    const auto base = bake(src, kSide, 16);
    const auto centre0 = [&](uint16_t h) {
        auto d = base;
        for (size_t c = 0; c < 4; ++c) patch<uint16_t>(d, sizeof(Header) + c*2, h);
        reseal(d);
        return sampleBake(d, src, centreX(0), centreY(0));   // all weight on texel 0
    };
    struct Case { uint16_t h; float v; };
    for (auto c : {Case{0x0000, 0.f}, Case{0x0001, 0x1p-24f}, Case{0x03ff, 1023 * 0x1p-24f}, Case{0x0400, 0x1p-14f},
                   Case{0x3c00, 1.f}, Case{0x7bff, 65504.f}, Case{0x8000, 0.f}, Case{0xbc00, -1.f}}) {
        const auto s = centre0(c.h);
        REQUIRE(s);
        CHECK(s->r == c.v); CHECK(s->g == c.v); CHECK(s->b == c.v); CHECK(s->sky == c.v);
    }
    // Rule: inf and NaN payloads (exponent 31) in any texel of the 2x2 footprint make the sample fail.
    for (uint16_t h : {0x7c00, 0xfc00, 0x7e00, 0x7c01}) CHECK_FALSE(centre0(h));
    auto d = base;
    patch<uint16_t>(d, sizeof(Header) + (kSide*kSide - 1)*8 + 6, 0x7c00);
    reseal(d);
    CHECK(sampleBake(d, src, centreX(0), centreY(0)));                 // far texel is outside the footprint
    CHECK_FALSE(sampleBake(d, src, 1e6f, -1e6f));                      // clamped onto the bad corner
}

// ---- slice 2b: elevated probe bake (bakeProbes) ----
// Probe frame: x east / y north from the map centre; domain x in [-448, 320], y in [-320, 448] for kV == 7.
namespace {
std::vector<float> saddle() {           // cell (3,3): a=0 b=1280 / c=1280 d=0, flat elsewhere; not coplanar
    std::vector<float> g(kV*kV, 0.f);
    g[3*kV+4] = 1280; g[4*kV+3] = 1280;
    return g;
}
const std::vector<uint8_t> kRed{255, 0, 0, 255};
}

TEST_CASE("terrain GI probes: flat plane sky and ground transfer per hemisphere") {
    const std::vector<float> grid(kV*kV, 0.f);
    const auto src = makeSource(grid, kRed, 1, 1);
    const ProbePos low{0, 0, 64}, high{0, 0, 4096};
    const auto r = bakeProbes(src, std::span<const ProbePos>(&low, 1), 128);
    REQUIRE(r.size() == 1);
    CHECK(r[0].skyUp == 1.f);
    // Only grazing rays (about 3%) leave the 6-cell map before reaching the plane 0.5 cell below.
    CHECK(r[0].skyDown >= 0.f);
    CHECK(r[0].skyDown < 0.06f);
    for (int c = 0; c < 3; ++c) CHECK(r[0].upper[c] == 0.f);              // nothing above to bounce from
    CHECK(r[0].lower[0] > 0.3f); CHECK(r[0].lower[0] <= 0.4f);            // red ground, bounded gain 0.4
    CHECK(r[0].lower[1] == 0.f); CHECK(r[0].lower[2] == 0.f);
    // 32 cells above a 6-cell map almost every downward ray misses the finite plane.
    const auto h = bakeProbes(src, std::span<const ProbePos>(&high, 1), 128);
    CHECK(h[0].skyUp == 1.f);
    CHECK(h[0].skyDown > 0.9f);
    CHECK(h[0].skyDown < 1.f);           // the few steep rays still land inside the map
}

TEST_CASE("terrain GI probes: reflectance black, grey and coloured walls") {
    const auto wall = [] { std::vector<float> g(kV*kV, 0.f);
        for (uint32_t y = 0; y < kV; ++y) for (uint32_t x = 5; x < kV; ++x) g[y*kV+x] = 384; return g; }();
    const ProbePos p{0, 0, 64};
    const auto run = [&](const std::vector<uint8_t>& rgba, uint32_t w) {
        return bakeProbes(makeSource(wall, rgba, w, 1), std::span<const ProbePos>(&p, 1), 128)[0];
    };
    const auto black = run({0, 0, 0, 255}, 1);
    for (int c = 0; c < 3; ++c) { CHECK(black.upper[c] == 0.f); CHECK(black.lower[c] == 0.f); }
    const auto grey = run({200, 200, 200, 255}, 1);
    CHECK(grey.upper[0] > 0.f); CHECK(grey.lower[0] > 0.f);
    CHECK(grey.upper[0] == grey.upper[1]); CHECK(grey.upper[0] == grey.upper[2]);
    CHECK(grey.lower[0] == grey.lower[1]); CHECK(grey.lower[0] == grey.lower[2]);
    // East wall lies in the right atlas pixel; the upper hemisphere sees only the wall.
    const auto greenWall = run({255, 0, 0, 255, 0, 255, 0, 255}, 2);
    CHECK(greenWall.upper[1] > 0.f); CHECK(greenWall.upper[0] == 0.f); CHECK(greenWall.upper[2] == 0.f);
    const auto redWall = run({0, 255, 0, 255, 255, 0, 0, 255}, 2);
    CHECK(redWall.upper[0] > 0.f); CHECK(redWall.upper[1] == 0.f); CHECK(redWall.upper[2] == 0.f);
    CHECK(redWall.skyUp < 1.f);
}

TEST_CASE("terrain GI probes: enclosed valley sees less sky than the rim") {
    const auto grid = valley(0);
    const auto src = makeSource(grid, kRed, 1, 1);
    const ProbePos probes[]{{0, 0, 64}, {-384, 384, 64}};   // valley floor, NW rim plateau
    const auto r = bakeProbes(src, probes, 128);
    CHECK(r[1].skyUp == 1.f);
    CHECK(r[0].skyUp < r[1].skyUp - 0.1f);
    CHECK(r[0].upper[0] > 0.f);          // red walls bounce into the valley
}

TEST_CASE("terrain GI probes: origin lies on the tracer's triangle surface, not the bilinear one") {
    const auto grid = saddle();
    const auto src = makeSource(grid, kRed, 1, 1);
    // Cell (3,3): world x = -448 + 128*(3+fx), y = 448 - 128*(3+fy). Mirrored points on both triangles:
    // upper (fx .75, fy .25) and lower (fx .25, fy .75). Both have triangle z = 640 vs bilinear z = 800.
    const ProbePos up{-448.f + 128.f*3.75f, 448.f - 128.f*3.25f, 0.5f};
    const ProbePos lo{-448.f + 128.f*3.25f, 448.f - 128.f*3.75f, 0.5f};
    const ProbePos ps[]{up, lo};
    const auto r = bakeProbes(src, ps, 128);
    for (const auto& s : r) {
        CHECK(s.skyUp > 0.3f); CHECK(s.skyUp < 0.5f);   // measured 0.40 / 0.41; bilinear origin gives 0.55
        CHECK(s.skyDown < 0.25f);                       // measured 0.19 / 0.17; bilinear origin gives 0.30
    }
}

TEST_CASE("terrain GI probes: validation, domain edges, height contract and determinism") {
    const std::vector<float> flat(kV*kV, 0.f);
    const auto src = makeSource(flat, kRed, 1, 1);
    const auto one = [&](ProbePos p, uint32_t rays = 16) { return bakeProbes(src, std::span<const ProbePos>(&p, 1), rays); };
    CHECK_NOTHROW(one({0, 0, 0.5f}));
    CHECK_NOTHROW(one({0, 0, 4096.f}));
    for (float h : {0.f, -1.f, 0.49f, 4097.f, NAN, INFINITY, -INFINITY}) CHECK_THROWS_AS(one({0, 0, h}), std::invalid_argument);
    for (float bad : {NAN, INFINITY, -INFINITY}) {
        CHECK_THROWS_AS(one({bad, 0, 64}), std::invalid_argument);
        CHECK_THROWS_AS(one({0, bad, 64}), std::invalid_argument);
    }
    // Each boundary independently: inclusive edges, just-outside rejected.
    CHECK_NOTHROW(one({-448, 0, 64})); CHECK_NOTHROW(one({320, 0, 64}));
    CHECK_NOTHROW(one({0, 448, 64}));  CHECK_NOTHROW(one({0, -320, 64}));
    CHECK_THROWS_AS(one({-448.01f, 0, 64}), std::invalid_argument);
    CHECK_THROWS_AS(one({320.01f, 0, 64}), std::invalid_argument);
    CHECK_THROWS_AS(one({0, 448.01f, 64}), std::invalid_argument);
    CHECK_THROWS_AS(one({0, -320.01f, 64}), std::invalid_argument);
    CHECK_THROWS_AS(one({448, 0, 64}), std::invalid_argument);    // an |x| <= halfMap bound would pass this
    CHECK_THROWS_AS(one({0, -448, 64}), std::invalid_argument);
    // Outer edges and corners index the last cell and still trace (flat map: about half / three quarters escape).
    for (ProbePos e : {ProbePos{-448, 0, 64}, {320, 0, 64}, {0, 448, 64}, {0, -320, 64}}) {
        const auto s = one(e, 128)[0];
        CHECK(s.skyUp == 1.f);
        CHECK(s.skyDown > 0.3f); CHECK(s.skyDown < 0.7f);
        CHECK(s.lower[0] > 0.f);
    }
    for (ProbePos c : {ProbePos{-448, 448, 64}, {320, 448, 64}, {-448, -320, 64}, {320, -320, 64}}) {
        const auto s = one(c, 128)[0];
        CHECK(s.skyDown > 0.5f); CHECK(s.skyDown < 0.9f);
        CHECK(s.lower[0] > 0.f);
    }
    // Rays, probe count, source.
    for (uint32_t rays : {0u, 129u}) CHECK_THROWS_AS(one({0, 0, 64}, rays), std::invalid_argument);
    CHECK(bakeProbes(src, {}, 8).empty());
    const std::vector<ProbePos> many(kMaxProbes + 1, ProbePos{0, 0, 64});
    CHECK_THROWS_AS(bakeProbes(src, many, 1), std::invalid_argument);
    CHECK_THROWS_AS(bakeProbes(Source{flat, kV, 100, kRed, 1, 1, -448, 448, 768}, std::span<const ProbePos>(many).first(1), 4), std::invalid_argument);
    // A bad probe anywhere rejects the whole batch.
    const ProbePos mixed[]{{0, 0, 64}, {0, 0, 64}, {999, 0, 64}};
    CHECK_THROWS_AS(bakeProbes(src, mixed, 4), std::invalid_argument);
    // High base elevation: the ulp-scaled lift keeps a 0.5-unit probe above the plane.
    const std::vector<float> high(kV*kV, 262144.f);
    const auto hs = makeSource(high, kRed, 1, 1);
    const ProbePos tiny{0, 0, 0.5f};
    const auto t = bakeProbes(hs, std::span<const ProbePos>(&tiny, 1), 128)[0];
    CHECK(t.skyUp == 1.f); CHECK(t.skyDown < 0.1f); CHECK(t.lower[0] > 0.f);
    // Determinism: same inputs, same float components.
    const ProbePos ps[]{{0, 0, 64}, {-100, 50, 200}, {200, -200, 1}};
    const auto bump = valley(40);
    const auto bs = makeSource(bump, kRed, 1, 1);
    const auto a = bakeProbes(bs, ps, 64), b = bakeProbes(bs, ps, 64);
    REQUIRE(a.size() == b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        for (int c = 0; c < 3; ++c) { CHECK(a[i].upper[c] == b[i].upper[c]); CHECK(a[i].lower[c] == b[i].lower[c]); }
        CHECK(a[i].skyUp == b[i].skyUp); CHECK(a[i].skyDown == b[i].skyDown);
    }
}

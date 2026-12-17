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

TEST_CASE("terrain GI probes: flat hemispheres and finite extent") {
    std::vector<float> grid(49);
    const std::vector<uint8_t> black{0,0,0,255};
    const std::array probes{ProbePos{-64,64,.5f}, ProbePos{-64,64,4096}};
    for (float base : {0.f, 262144.f, 9999000.f}) {
        std::fill(grid.begin(), grid.end(), base);
        const auto out = bakeProbes(makeSource(grid, black, 1, 1), probes, 128);
        REQUIRE(out.size() == 2);
        CHECK(out[0].skyUp == 1);
        // All sampled rays land within the finite plane at this small height,
        // including the ulp-scaled lift at high base elevation.
        CHECK(out[0].skyDown == 0);
        CHECK(out[1].skyUp == 1);
        CHECK(out[1].skyDown > 0);
        for (const auto& p : out) for (int c = 0; c < 3; ++c) {
            CHECK(p.upper[c] == 0); CHECK(p.lower[c] == 0);
        }
    }
}

TEST_CASE("terrain GI probes: valley and reflectance") {
    const auto grid = valley(0);
    std::vector<uint8_t> rgba{0,0,0,255};
    const std::array probes{ProbePos{-64,64,.5f}, ProbePos{-384,384,.5f}};
    const auto cook = [&] { return bakeProbes(makeSource(grid, rgba, 1, 1), probes, 128); };
    const auto black = cook();
    CHECK(black[0].skyUp < black[1].skyUp);
    for (const auto& p : black) for (int c = 0; c < 3; ++c) {
        CHECK(p.upper[c] == 0); CHECK(p.lower[c] == 0);
    }
    rgba = {128,128,128,255};
    const auto grey = cook();
    CHECK(grey[0].upper[0] > 0); CHECK(grey[0].lower[0] > 0);
    for (const auto& p : grey) for (int c = 1; c < 3; ++c) {
        CHECK(p.upper[c] == p.upper[0]); CHECK(p.lower[c] == p.lower[0]);
    }
    rgba = {255,0,0,255};
    const auto red = cook();
    CHECK(red[0].upper[0] > 0); CHECK(red[0].lower[0] > 0);
    CHECK(red[0].upper[1] == 0); CHECK(red[0].lower[2] == 0);
}

TEST_CASE("terrain GI probes: triangle origin rejects bilinear mutation") {
    // a=d=0, b=c=-1024: triangle planes z=-8*(fx-fy) and
    // z=-8*(fy-fx). At (.75,.5) and (.5,.75), z=-2 cells;
    // bilinear z=-4 cells puts the probe deep below both triangles.
    const std::vector<float> grid{0,-1024,-1024,0};
    const std::vector<uint8_t> rgba{255,0,0,255};
    const Source src{grid,2,128,rgba,1,1,-128,128,128};
    for (const auto pos : {ProbePos{-32,64,.5f}, ProbePos{-64,32,.5f}}) {
        const std::array probes{pos};
        const auto p = bakeProbes(src, probes, 128)[0];
        // DRAFT: verify tolerance and record production bilinear-origin mutation
        // RED, then restored GREEN in the lane; drafting environment cannot build.
        CHECK(p.skyDown < .9f);
        CHECK(p.lower[0] > 0);
        CHECK(p.lower[1] == 0);
    }
}

TEST_CASE("terrain GI probes: validation edges and component determinism") {
    const auto grid = valley(0);
    const std::vector<uint8_t> rgba{255,80,20,255};
    const auto src = makeSource(grid, rgba, 1, 1);
    std::vector<ProbePos> probes;
    // Traced span is x [-448,320], y [-320,448], not +/-halfMap.
    for (float x : {-448.f,-64.f,320.f}) for (float y : {-320.f,64.f,448.f})
        probes.push_back({x,y,.5f});
    probes.push_back({-64,64,4096});
    const auto a = bakeProbes(src, probes, 128), b = bakeProbes(src, probes, 128);
    REQUIRE(a.size() == probes.size()); REQUIRE(b.size() == a.size());
    for (size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].skyUp == b[i].skyUp); CHECK(a[i].skyDown == b[i].skyDown);
        for (int c = 0; c < 3; ++c) {
            CHECK(a[i].upper[c] == b[i].upper[c]); CHECK(a[i].lower[c] == b[i].lower[c]);
        }
    }
    for (float bad : {NAN, INFINITY, -INFINITY}) for (int field = 0; field < 3; ++field) {
        ProbePos p{-64,64,1};
        if (field == 0) p.x = bad; else if (field == 1) p.y = bad; else p.height = bad;
        const std::array input{ProbePos{-64,64,1},p};
        CHECK_THROWS_AS(bakeProbes(src,input,128), std::invalid_argument);
    }
    for (const auto p : {ProbePos{std::nextafter(-448.f,-INFINITY),64,1},
                         ProbePos{std::nextafter(320.f,INFINITY),64,1},
                         ProbePos{-64,std::nextafter(-320.f,-INFINITY),1},
                         ProbePos{-64,std::nextafter(448.f,INFINITY),1}}) {
        const std::array input{p};
        CHECK_THROWS_AS(bakeProbes(src,input,128), std::invalid_argument);
    }
    for (float h : {-1.f,0.f,.0001f,std::nextafter(.5f,0.f),std::nextafter(4096.f,INFINITY)}) {
        const std::array input{ProbePos{-64,64,h}};
        CHECK_THROWS_AS(bakeProbes(src,input,128), std::invalid_argument);
    }
    for (uint32_t rays : {0u,129u}) CHECK_THROWS_AS(bakeProbes(src,probes,rays), std::invalid_argument);
    auto invalid = src; invalid.vertices = 1;
    CHECK_THROWS_AS(bakeProbes(invalid,probes,128), std::invalid_argument);
    probes.resize((1u<<20)+1, ProbePos{-64,64,1});
    CHECK_THROWS_AS(bakeProbes(src,probes,128), std::invalid_argument);
    CHECK(bakeProbes(src,{},1).empty());
}

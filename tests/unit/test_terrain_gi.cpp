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

#include "doctest.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <random>
#include <limits>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace {
constexpr uint32_t kMaxShaftLights = 32;
#include "froxel_shaft_cone.inc"
#include "froxel_tile_mask.inc"

// Mirror of volumetric_fog.frag: ndc = TexCoord * 2 - 1 with TexCoord = (px + .5) / size, then the :164 rect test.
bool shaderPasses(const ShaftCone& c, int px, int py, int w, int h) {
    const float nx = (static_cast<float>(px) + 0.5f) / static_cast<float>(w) * 2.0f - 1.0f;
    const float ny = (static_cast<float>(py) + 0.5f) / static_cast<float>(h) * 2.0f - 1.0f;
    return !(nx < c.rect[0] || ny < c.rect[1] || nx > c.rect[2] || ny > c.rect[3]);
}
float ndcX(int px, int w) { return (static_cast<float>(px) + 0.5f) / static_cast<float>(w) * 2.0f - 1.0f; }
float ndcY(int py, int h) { return (static_cast<float>(py) + 0.5f) / static_cast<float>(h) * 2.0f - 1.0f; }

// Every pixel the shader's rect test passes must see its lamp bit; returns the number of missing (pixel, lamp) pairs.
size_t missingBits(const std::vector<ShaftCone>& cones, int w, int h) {
    std::vector<uint32_t> mask(shaftTileCount(w, h));
    buildShaftTileMasks(cones, w, h, mask);
    size_t missing = 0;
    for (int py = 0; py < h; ++py)
        for (int px = 0; px < w; ++px) {
            const uint32_t bits = mask[(py >> 4) * shaftTilesX(w) + (px >> 4)];
            for (size_t k = 0; k < cones.size(); ++k)
                if (shaderPasses(cones[k], px, py, w, h) && !(bits & (1u << k))) ++missing;
        }
    return missing;
}
ShaftCone coneRect(float x0, float y0, float x1, float y1) {
    ShaftCone c{};
    c.rect[0] = x0; c.rect[1] = y0; c.rect[2] = x1; c.rect[3] = y1;
    return c;
}
std::string readShader() {
    std::ifstream in(std::filesystem::path(MC2_FROXEL_SOURCE_ROOT) / "shaders/vulkan/volumetric_fog.frag.slang", std::ios::binary);
    std::stringstream ss; ss << in.rdbuf();
    return ss.str();
}
}

TEST_CASE("FroxelTileMask/random and edge rects: the mask is a superset of the shader rect test") {
    std::mt19937 rng(0x5eed);
    const int sizes[][2] = {{64, 48}, {75, 41}, {33, 17}, {128, 80}};
    for (const auto& s : sizes) {
        const int w = s[0], h = s[1];
        std::uniform_real_distribution<float> u(-1.3f, 1.3f);
        std::uniform_int_distribution<int> pxd(0, w - 1), pyd(0, h - 1);
        std::vector<ShaftCone> cones;
        for (int k = 0; k < 24; ++k) {
            const float a = u(rng), b = u(rng), c = u(rng), d = u(rng);
            cones.push_back(coneRect(std::min(a, c), std::min(b, d), std::max(a, c), std::max(b, d)));
        }
        // Boundary exactly on a pixel centre (min and max side) and on a tile edge (+-1 ulp-ish), degenerate point/line rects.
        for (int k = 0; k < 8; ++k) {
            const int px = pxd(rng), py = pyd(rng);
            cones.push_back(coneRect(ndcX(px, w), ndcY(py, h), ndcX(px + 40, w), ndcY(py + 40, h)));
        }
        const int tx = (pxd(rng) >> 4) << 4, ty = (pyd(rng) >> 4) << 4;
        const float ex = static_cast<float>(tx) / static_cast<float>(w) * 2.0f - 1.0f, ey = static_cast<float>(ty) / static_cast<float>(h) * 2.0f - 1.0f;
        cones[24] = coneRect(-2.0f, -2.0f, ex, ey);        // max edge on a tile edge
        cones[25] = coneRect(ex, ey, 2.0f, 2.0f);          // min edge on a tile edge
        cones[26] = coneRect(ndcX(tx, w), ndcY(ty, h), ndcX(tx, w), ndcY(ty, h));   // one pixel centre
        cones[27] = coneRect(-2.0f, ndcY(h - 1, h), 2.0f, ndcY(h - 1, h));          // last row, ragged tile
        cones[28] = coneRect(ndcX(w - 1, w), -2.0f, ndcX(w - 1, w), 2.0f);          // last column, ragged tile
        cones[29] = coneRect(-1.0f, -1.0f, 1.0f, 1.0f);                             // whole screen
        CHECK(missingBits(cones, w, h) == 0);
    }
}

TEST_CASE("FroxelTileMask/the findLSB loop visits the set bits in ascending order") {
    // Mirror of volumetric_fog.frag :157-159 (k = findLSB(bits); bits &= bits - 1): the summation order is the old 0..n-1 loop's.
    std::mt19937 rng(7);
    for (int n = 0; n < 1000; ++n) {
        uint32_t bits = static_cast<uint32_t>(rng()), rest = bits;
        int last = -1;
        while (rest != 0u) {
            const int k = std::countr_zero(rest);
            rest &= rest - 1u;
            CHECK(k > last);
            CHECK((bits >> k & 1u) == 1u);
            last = k;
        }
    }
}

TEST_CASE("FroxelTileMask/the shader keeps the loop and rect test the mask is proven against") {
    const std::string s = readShader();
    REQUIRE(!s.empty());
    CHECK(s.find("float2 ndc = TexCoord * 2.0 - 1.0;") != std::string::npos);
    CHECK(s.find("uint2 tile = uint2(fragCoord.xy) >> 4;") != std::string::npos);
    CHECK(s.find("uint tileBits = tileMask[tile.y * uint(volume.shaft.y) + tile.x];") != std::string::npos);
    CHECK(s.find("int k = firstbitlow(tileBits);") !=std::string::npos);
    CHECK(s.find("tileBits &= tileBits - 1u;") != std::string::npos);
    CHECK(s.find("if (ndc.x < r.x || ndc.y < r.y || ndc.x > r.z || ndc.y > r.w) continue;") != std::string::npos);
}

namespace {
void oldTileMasks(std::span<const ShaftCone> cones, int w, int h, std::span<uint32_t> out) {
    const uint32_t tx = shaftTilesX(w), ty = static_cast<uint32_t>((h + kShaftTilePx - 1) / kShaftTilePx);
    size_t word = 0;
    for (uint32_t y = 0; y < ty; ++y) {
        const float y0 = (static_cast<float>(y * kShaftTilePx) - 2.0f) / static_cast<float>(h) * 2.0f - 1.0f;
        const float y1 = (static_cast<float>((y + 1) * kShaftTilePx) + 2.0f) / static_cast<float>(h) * 2.0f - 1.0f;
        for (uint32_t x = 0; x < tx; ++x) {
            const float x0 = (static_cast<float>(x * kShaftTilePx) - 2.0f) / static_cast<float>(w) * 2.0f - 1.0f;
            const float x1 = (static_cast<float>((x + 1) * kShaftTilePx) + 2.0f) / static_cast<float>(w) * 2.0f - 1.0f;
            uint32_t bits = 0;
            for (size_t k = 0; k < cones.size(); ++k) {
                const float* r = cones[k].rect;
                const bool outside = r[2] < x0 || r[0] > x1 || r[3] < y0 || r[1] > y1;
                if (!outside) bits |= 1u << k;
            }
            out[word++] = bits;
        }
    }
}
}

TEST_CASE("FroxelTileMask/row and column masks equal the old loop word for word") {
    std::mt19937 rng(984);
    std::uniform_real_distribution<float> u(-2.0f, 2.0f);
    const int sizes[][2] = {{1, 1}, {17, 33}, {75, 41}, {1920, 1080}, {4096, 2160}, {4097, 2161}, {65537, 1}};
    for (const auto& size : sizes) {
        const int w = size[0], h = size[1];
        std::vector<uint32_t> expected(shaftTileCount(w, h)), actual(expected.size());
        for (int sample = 0; sample < 1000; ++sample) {
            std::vector<ShaftCone> cones(sample % 33);
            for (auto& c : cones) {
                const float a = u(rng), b = u(rng), d = u(rng), e = u(rng);
                c = coneRect(std::min(a, d), std::min(b, e), std::max(a, d), std::max(b, e));
            }
            // Each NaN bound independently, including the high lamp bit.
            if (cones.size() == 32) {
                for (int bound = 0; bound < 4; ++bound) {
                    cones[28 + bound] = coneRect(-2, -2, 2, 2);
                    cones[28 + bound].rect[bound] = std::numeric_limits<float>::quiet_NaN();
                }
            }
            oldTileMasks(cones, w, h, expected);
            buildShaftTileMasks(cones, w, h, actual);
            REQUIRE(actual == expected);
        }
    }
}

TEST_CASE("FroxelTileMask/no lamp scan inside the tile output loop") {
    std::ifstream in(std::filesystem::path(MC2_FROXEL_SOURCE_ROOT) / "GameOS/gameos/vulkan_post_fog_native.cpp");
    std::stringstream stream; stream << in.rdbuf();
    const std::string source = stream.str();
    const auto begin = source.find("void buildShaftTileMasks(");
    REQUIRE(begin != std::string::npos);
    const auto end = source.find("\n}\n", begin);
    REQUIRE(end != std::string::npos);
    const auto body = source.substr(begin, end - begin);
    // Structural performance regression: the base implementation scans lamps here.
    const auto loop = body.rfind("for (uint32_t x = 0; x < tx; ++x)");
    REQUIRE(loop != std::string::npos);
    CHECK(body.substr(loop).find("cones.size()") == std::string::npos);
}

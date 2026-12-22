// gameos safety batch: indexed-tri validation, gos_load_glyphs rejects a bad header instead of handing back a
// zero-length table, and the asset metadata provider can be called without checking for null.
#include "3rdparty/ARM/Microsoft.Xna.Arm.h"
#include "gos_font.h"
#include "platform_stdlib.h" // _splitpath
#include "utils/indexed_tris_check.h"

#include "doctest.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>

namespace {
std::string writeTemp(const char* name, const void* data, size_t size)
{
    const auto p = std::filesystem::temp_directory_path() / name;
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    return p.string();
}
} // namespace

TEST_CASE("indexedTrisValid: null vertices, partial triangle and out-of-range index are rejected")
{
    float verts[3] = {};
    const uint16_t good[3] = {0, 1, 2};
    const uint16_t bad[3] = {0, 1, 3};
    CHECK(indexedTrisValid(verts, 3, std::span<const uint16_t>(good, 3)));
    CHECK(indexedTrisValid(verts, 3, std::span<const uint16_t>(good, 0)));
    CHECK_FALSE(indexedTrisValid(verts, 3, std::span<const uint16_t>(bad, 3)));
    CHECK_FALSE(indexedTrisValid(verts, 3, std::span<const uint16_t>(good, 2)));
    CHECK_FALSE(indexedTrisValid(nullptr, 3, std::span<const uint16_t>(good, 3)));
}

TEST_CASE("gos_load_glyphs: short header, zero count and an oversized count fail the load")
{
    gosGlyphInfo gi;
    const uint32_t shortHdr[2] = {4, 0};
    CHECK_FALSE(gos_load_glyphs(writeTemp("mc2-glyph-short.bin", shortHdr, sizeof(shortHdr)).c_str(), gi));

    const uint32_t zero[5] = {0, 0, 0, 0, 0};
    CHECK_FALSE(gos_load_glyphs(writeTemp("mc2-glyph-zero.bin", zero, sizeof(zero)).c_str(), gi));

    const uint32_t huge[5] = {0x7fffffffu, 0, 0, 0, 0};
    CHECK_FALSE(gos_load_glyphs(writeTemp("mc2-glyph-huge.bin", huge, sizeof(huge)).c_str(), gi));
    CHECK(gi.num_glyphs_ == 0);

    // one glyph record present: header + 32 bytes loads
    uint32_t one[5 + 8] = {1, 0, 0, 0, 0};
    CHECK(gos_load_glyphs(writeTemp("mc2-glyph-one.bin", one, sizeof(one)).c_str(), gi));
    CHECK(gi.num_glyphs_ == 1);
}

// gosFont::load splits the request with _splitpath and joins the .d3f/.bmp/.glyph siblings from the parts. A request
// with no directory has an empty dir part (MSVC and the POSIX shim agree), so it must stay relative, not become "/name".
TEST_CASE("gos_font_sibling_path keeps a bare font name relative and does not double the separator")
{
    const auto sibling = [](const char* request, const char* ext) {
        char dir[256] = {};
        char fname[256] = {};
        _splitpath(request, nullptr, dir, fname, nullptr);
        return gos_font_sibling_path(dir, fname, ext);
    };
    CHECK(sibling("font.d3f", ".glyph") == "font.glyph");
    CHECK(sibling("font", ".bmp") == "font.bmp");
    CHECK(sibling("data/art/arial8.d3f", ".glyph") == "data/art/arial8.glyph");
    CHECK(sibling("data/art/arial8", ".bmp") == "data/art/arial8.bmp");
}

// mclib/msl_load.cpp and the editor use every pointer the provider hands out without a check.
TEST_CASE("asset metadata provider: every call returns something usable")
{
    using namespace Microsoft::Xna::Arm;
    IProviderEngine* const provider = CreateProviderEngine("mc2_tests", "1.0");
    REQUIRE(provider != nullptr);
    CHECK(CreateProviderEngine("other", "2.0") == provider);

    IProviderAsset* const asset = provider->OpenAsset("", AssetType_Physical, ProviderType_Primary);
    REQUIRE(asset != nullptr);
    asset->AddProperty("Type", "Shape");
    const IProviderRelationshipPtr relation = asset->AddRelationship("Texture", "a.tga");
    REQUIRE(relation != nullptr);
    relation->AddProperty("LOD", "00");
    asset->Close();

    CHECK(static_cast<int>(AssetType_Physical) == 1); // EditorObjectMgr_io.cpp casts the literal 1
}

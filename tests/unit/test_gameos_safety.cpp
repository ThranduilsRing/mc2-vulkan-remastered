// gameos safety batch: a failed gos_OpenFile stream is inert, indexed-tri validation,
// and gos_load_glyphs rejects a bad header instead of handing back a zero-length table.
#include "gameos.hpp"
#include "toolos.hpp"
#include "fileio.hpp"
#include "gos_font.h"
#include "utils/indexed_tris_check.h"

#include "doctest.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

extern bool g_mc2TestStopFatal; // heap_shim.cpp: the engine only logs STOP, the test shim aborts unless cleared

namespace {
std::string writeTemp(const char* name, const void* data, size_t size)
{
    const auto p = std::filesystem::temp_directory_path() / name;
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    return p.string();
}
} // namespace

TEST_CASE("gosFileStream: a stream whose open failed is inert, not a null FILE crash")
{
    g_mc2TestStopFatal = false;
    gosFileStream* s = nullptr;
    gos_OpenFile(&s, "mc2-gameos-safety-does-not-exist.bin", READONLY);
    REQUIRE(s != nullptr);
    char buf[4] = {};
    CHECK(gos_ReadFile(s, buf, 4) == 0);
    CHECK(gos_WriteFile(s, buf, 4) == 0);
    CHECK(s->Seek(0, FROMSTART) != 0);
    gos_CloseFile(s);
    g_mc2TestStopFatal = true;
}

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

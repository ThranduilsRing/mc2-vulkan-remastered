// gosFont pinned from its public interface: metrics, characters the font lacks, the reference count and failed loads.
// The real loader (gameos_graphics_font.cpp) reads a small .bmp + .glyph font; its texture calls end in the stand-ins below.
#include "gameos.hpp"
#include "gameos_graphics_internal.h"

#include "doctest.h"

#include <cstdint>
#include <cstdio>
#include <fstream>

extern bool g_mc2TestStopFatal;   // heap_shim.cpp: cleared, a STOP returns to the caller as it does in the engine

namespace {
constexpr DWORD kAtlas = 7;
int g_atlasReleases = 0;

// 'A' and 'B' only. In the working directory, because gosFont::load drops the drive letter of a path.
struct FontOnDisk {
    static constexpr const char* kName = "mc2-gos-font-test";
    static constexpr const char* kFile = "mc2-gos-font-test.glyph";
    FontOnDisk()
    {
        const uint32_t words[] = {
            2, 'A', 12, 8, 9,           // glyph count, first character, max advance, ascent, line pitch
            0, 4, 0, 8, 5, 1, 3, 0,     // A: minx maxx miny maxy advance valid u v
            0, 6, 0, 8, 7, 1, 10, 0,    // B
        };
        std::ofstream(kFile, std::ios::binary).write(reinterpret_cast<const char*>(words), sizeof(words));
    }
    ~FontOnDisk() { std::remove(kFile); }
};
} // namespace

DWORD __stdcall gos_NewEmptyTexture(gos_TextureFormat, mc2::czstring, DWORD, DWORD, gos_RebuildFunction, void*) { return 0; }
DWORD gosRendererAddFontBmpTexture(const char*) { return kAtlas; }
gosTexture* gosRendererGetTexture(DWORD) { return nullptr; }
void gosRendererDeleteTexture(DWORD texId)
{
    if (texId == kAtlas)
        ++g_atlasReleases;
}

// A font can only be destroyed by the renderer.
class gosRenderer {
public:
    static uint32_t destroyFont(gosFont* font) { return gosFont::destroy(font); }
};

TEST_CASE("gosFont: metrics come from the font file, a character it lacks falls back")
{
    const FontOnDisk file;
    gosFont* font = gosFont::load(FontOnDisk::kName);
    REQUIRE(font != nullptr);
    CHECK(font->getMaxCharWidth() == 12);
    CHECK(font->getFontAscent() == 8);
    CHECK(font->getMaxCharHeight() == 9);

    CHECK(font->getCharAdvance('A') == 5);
    CHECK(font->getCharAdvance('B') == 7);
    CHECK(font->getGlyphMetrics('A').u == 3);
    CHECK(font->getGlyphMetrics('B').u == 10);
    for (int c : {-1, 0, 'A' - 1, 'B' + 1, 255}) {
        CAPTURE(c);
        CHECK(font->getCharAdvance(c) == font->getMaxCharWidth());
        CHECK(&font->getGlyphMetrics(c) == &font->getGlyphMetrics('A'));
    }
    gosRenderer::destroyFont(font);
}

TEST_CASE("gosFont: a loaded font has one reference and gives its atlas back with the last one")
{
    const FontOnDisk file;
    g_atlasReleases = 0;
    gosFont* font = gosFont::load(FontOnDisk::kName);
    REQUIRE(font != nullptr);
    CHECK(font->addRef() == 2);
    CHECK(font->decRef() == 1);
    CHECK(g_atlasReleases == 0);
    CHECK(gosRenderer::destroyFont(font) == 0);
    CHECK(g_atlasReleases == 1);
}

TEST_CASE("gosFont: no name or no files means no font")
{
    CHECK(gosFont::load(nullptr) == nullptr);
    CHECK(gosFont::load("") == nullptr);
    g_mc2TestStopFatal = false;
    CHECK(gosFont::load("mc2-gos-font-that-does-not-exist") == nullptr);
    g_mc2TestStopFatal = true;
}

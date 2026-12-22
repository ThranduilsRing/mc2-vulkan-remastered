#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include "mc2_czstring.h"

// Binary record used by the legacy .glyph loader.
struct gosGlyphMetrics
{
    std::int32_t minx, maxx;
    std::int32_t miny, maxy;
    std::int32_t advance;
    std::uint32_t valid;
    std::uint32_t u, v;
};
static_assert(sizeof(gosGlyphMetrics) == 8 * sizeof(std::uint32_t));
// Glyph metrics plus loader-owned buffers. Only gosGlyphMetrics is read from disk.
struct gosGlyphInfo
{
    std::uint32_t num_glyphs_ = 0;
    std::uint32_t start_glyph_ = 0;
    std::unique_ptr<gosGlyphMetrics[]> glyphs_;
    std::uint32_t max_advance_ = 0;
    std::uint32_t font_ascent_ = 0;
    std::uint32_t font_line_skip_ = 0;

    // D3F glyphs also carry signed ink offsets relative to the draw quad.
    // The validity array distinguishes a one-row glyph from an empty glyph.
    std::unique_ptr<std::int8_t[]> ink_top_;
    std::unique_ptr<std::int8_t[]> ink_bot_;
    std::unique_ptr<std::uint8_t[]> ink_valid_;
}; // gosGlyphInfo

// The D3F loader returns an 8-bit alpha image alongside the glyph metrics.
struct gosD3FAtlas {
    std::unique_ptr<uint8_t[]> pixels;
    int      width;
    int      height;
};

bool gos_load_glyphs(mc2::czstring glyphFile, gosGlyphInfo& gi);
bool gos_load_d3f(mc2::czstring d3fFile, gosGlyphInfo& gi, gosD3FAtlas& atlas);

// Sibling file (.d3f, .bmp, .glyph) of a font request split by _splitpath: dir is empty or ends in a separator.
std::string gos_font_sibling_path(mc2::czstring dir, mc2::czstring name, mc2::czstring ext);

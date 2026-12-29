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

}; // gosGlyphInfo

bool gos_load_glyphs(mc2::czstring glyphFile, gosGlyphInfo& gi);

// Sibling file (.bmp, .glyph) of a font request split by _splitpath: dir is empty or ends in a separator.
std::string gos_font_sibling_path(mc2::czstring dir, mc2::czstring name, mc2::czstring ext);

// gameos_graphics_font.cpp — gosFont implementation.
// GAMEOS-GRAPHICS-SPLIT-1 slice 1: moved verbatim from gameos_graphics.cpp
// (the ~9k-line monolith). Class definition lives in
// gameos_graphics_internal.h; renderer access goes through the shim
// functions defined in the main TU (gosRendererAddFontBmpTexture /
// gosRendererDeleteTexture) so the gosRenderer class stays private there.

#include <utility>
#include "gameos_graphics_internal.h"

#include "platform_str.h"
#include "utils/mc2log.h"
#include "mc2fmt.h"


#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static const DWORD INVALID_TEXTURE_ID = 0;   // matches the main TU's value

gosFont::~gosFont()
{
    if(tex_id_ != INVALID_TEXTURE_ID)
        gosRendererDeleteTexture(tex_id_);

}

// ui-phase1: "fontFile,pointSize" request-splitting helper so gosFont::load()
// can parse an appended ",<pointSize>" suffix off fontFile before calling
// _splitpath. requestedPointSize is parsed but not used by the .bmp + .glyph
// loader; reserved for future per-size atlas support.
namespace {

static bool mc2SplitFontRequest(const char* fontFile, std::string& path, int& pointSize)
{
    if (!fontFile || !fontFile[0])
        return false;

    path = fontFile;
    pointSize = 0;

    const std::size_t comma = path.find_last_of(',');
    if (comma != std::string::npos) {
        try {
            pointSize = std::abs(std::stoi(path.substr(comma + 1)));
        } catch (...) {
            pointSize = 0;
        }
        path = path.substr(0, comma);
    }

    return !path.empty();
}

} // namespace

gosFont* gosFont::load(const char* fontFile) {

    std::string requestedPath;
    int requestedPointSize = 0;
    if (!mc2SplitFontRequest(fontFile, requestedPath, requestedPointSize))
        return nullptr;

    // Folder (with its last separator) and name without extension; the other parts are not needed.
    char dir[256] = {};
    char fname[256] = {};
    _splitpath(requestedPath.c_str(), nullptr, dir, fname, nullptr);

    const std::string texturePath = gos_font_sibling_path(dir, fname, ".bmp");
    const std::string glyphPath = gos_font_sibling_path(dir, fname, ".glyph");
    const char* textureName = texturePath.c_str();
    const char* glyphName = glyphPath.c_str();

    DWORD tex_id = gosRendererAddFontBmpTexture(textureName);
    if (tex_id == INVALID_TEXTURE_ID)
        return nullptr;   // no bitmap: the caller's fallback font runs

    gosFont* font = new gosFont();   // ref-counted, private dtor: stays raw (destroy())
    const bool glyphsLoaded = gos_load_glyphs(glyphName, font->gi_);
    if (!glyphsLoaded) {
        if (tex_id != INVALID_TEXTURE_ID)
            gosRendererDeleteTexture(tex_id);   // font->tex_id_ is still 0: the destructor would not give it back
        delete std::exchange(font, nullptr);
        STOP(("Failed to load font glyphs: %s\n", glyphPath.c_str()));
        return nullptr;
    }

    font->font_name_ = fname;
    font->font_id_ = fontFile;

    font->tex_id_ = tex_id;

    return font;

}

// Gives up one use of the font; the last user deletes it. Returns the uses left.
uint32_t gosFont::destroy(gosFont* font)
{
    const uint32_t remaining = font->decRef();
    if (remaining == 0)
        delete font;
    return remaining;
}

int gosFont::getCharAdvance(int c) const
{
    // Widen before subtracting so negative codes (signed char callers) cannot wrap into the table.
    const int64_t index = static_cast<int64_t>(c) - static_cast<int64_t>(gi_.start_glyph_);
    if (index < 0 || index >= static_cast<int64_t>(gi_.num_glyphs_))
        return getMaxCharWidth();
    return gi_.glyphs_[static_cast<size_t>(index)].advance;
}

const gosGlyphMetrics& gosFont::getGlyphMetrics(int c) const
{
    const int64_t index = static_cast<int64_t>(c) - static_cast<int64_t>(gi_.start_glyph_);
    if (index < 0 || index >= static_cast<int64_t>(gi_.num_glyphs_))
        return gi_.glyphs_[0];
    return gi_.glyphs_[static_cast<size_t>(index)];
}
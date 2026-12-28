// gameos_graphics_font.cpp — gosFont implementation.
// GAMEOS-GRAPHICS-SPLIT-1 slice 1: moved verbatim from gameos_graphics.cpp
// (the ~9k-line monolith). Class definition lives in
// gameos_graphics_internal.h; renderer access goes through the shim
// functions defined in the main TU (gosRendererAddFontBmpTexture /
// gosRendererDeleteTexture) so the gosRenderer class stays private there.

#include <memory>
#include <utility>
#include "gameos_graphics_internal.h"

#include "platform_str.h"
#include "file.h"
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
// _splitpath. requestedPointSize is currently parsed but unused by the
// D3F-first loader below; reserved for future per-size atlas support.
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

    // Retail .d3f wins when present. .bmp + .glyph stays as the
    // permanent fallback for converted fonts and community content.
    {
        const std::string d3fPath = gos_font_sibling_path(dir, fname, ".d3f");
        const char* d3fName = d3fPath.c_str();

        gosGlyphInfo gi;
        gosD3FAtlas atlas;
        if(gos_load_d3f(d3fName, gi, atlas)) {
            // Legacy .glyph sidecar bridge — when a same-basename
            // .glyph exists alongside the .d3f, adopt its line spacing
            // and max-advance globals. UI widgets were authored against
            // those values; D3F's dwFontHeight em-box would pack lines
            // ~2x denser than retail. font_ascent_ is intentionally
            // left at the calibrated value (visible band height) so
            // the per-glyph maxy/miny set by calibrate_vertical stay
            // consistent with the renderer's char_off_y math.
            //
            // .glyph header layout (matches gos_load_glyphs):
            //   u32 num_glyphs, start_glyph, max_advance, ascent, line_skip
            {
                // _splitpath leaves the trailing separator on dir; "dir//name" would
                // miss FST/mod keys (the key fold does not collapse slashes).
                const std::string sidecarPath = gos_font_sibling_path(dir, fname, ".glyph");
                const char* sidecarName = sidecarPath.c_str();

                // Game file layer (mod overlay, loose file, FastFile), not raw fopen.
                File sidecar;
                if(sidecar.open(sidecarName) == NO_ERR) {
                    uint32_t legacy_globals[5] = {0};
                    if(sidecar.read(reinterpret_cast<MemoryPtr>(legacy_globals), sizeof(legacy_globals)) == static_cast<long>(sizeof(legacy_globals))) {
                        gi.max_advance_    = legacy_globals[2];
                        gi.font_line_skip_ = legacy_globals[4];
                    }
                    sidecar.close();
                }
            }

            DWORD tex_id = gos_NewEmptyTexture(gos_Texture_Alpha, d3fName,
                                               RECT_TEX(atlas.width, atlas.height), 0);
            if(tex_id != 0) {
                // Expand 8-bit alpha to RGBA8: fan alpha into R for the
                // gos_text shader's .xxxx sample. Other channels also
                // populated so any future shader change still gets sane data.
                const size_t pixel_count = static_cast<size_t>(atlas.width) * static_cast<size_t>(atlas.height);
                auto rgbaOwner = std::make_unique_for_overwrite<DWORD[]>(pixel_count);
                DWORD* rgba = rgbaOwner.get();
                for(size_t i = 0; i < pixel_count; ++i) {
                    uint32_t a = atlas.pixels[i];
                    rgba[i] = (a) | (a << 8) | (a << 16) | (a << 24);
                }
                atlas.pixels.reset();

                if(gosTexture* tex = gosRendererGetTexture(tex_id)) {
                    tex->setRgbaMirror(atlas.width, atlas.height, TF_RGBA8, rgba);
                    tex->markContentMutated();
                }
                rgbaOwner.reset();

                gosFont* font = new gosFont();   // ref-counted, private dtor: stays raw (destroy())
                font->gi_ = std::move(gi);
                font->font_name_ = fname;
                font->font_id_ = fontFile;
                font->tex_id_ = tex_id;

                return font;
            }
            // Texture allocation failed — release everything
            // calibrate_vertical allocated, including the per-glyph ink
            // bounds arrays, before falling through to the .bmp+.glyph
            // path.
        }
    }

    const std::string texturePath = gos_font_sibling_path(dir, fname, ".bmp");
    const std::string glyphPath = gos_font_sibling_path(dir, fname, ".glyph");
    const char* textureName = texturePath.c_str();
    const char* glyphName = glyphPath.c_str();

    DWORD tex_id = gosRendererAddFontBmpTexture(textureName);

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
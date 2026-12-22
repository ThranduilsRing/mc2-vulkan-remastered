#include <gos_font.h>

#include "Platform/DataPath.hpp"

#include "mc2fmt.h"
#include "utils/mc2log.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <cstdio>
// ----------------------------------------------------------------------------
// .d3f loader (retail FontEdit format)
//
// Two on-disk versions coexist:
//   v1 ("D3DF", 0x46443344) — D3DFontData with embedded RGBA-ish pixels
//   v4 ("D3F4", 0x34463344) — D3DFontData1 with iTextureCount inline
//                             D3DFontTexture blobs
// Both atlases are 8-bit alpha. v4 stores side length per blob (square);
// v1 stores rectangular dwWidth/dwHeight. See devlogs/fonts_d3f_loader_2026-04-25.md
// for the format details and the empirical sig values (the shipped header
// at GameOS/include/font3d.hpp only documents v1).
// ----------------------------------------------------------------------------

namespace {

const uint32_t D3F_SIG_V1 = 0x46443344u; // "D3DF"
const uint32_t D3F_SIG_V4 = 0x34463344u; // "D3F4"

const uint32_t D3F_MAX_ATLAS_DIM = 4096;

// Field-by-field readers. Avoid blob reads so #pragma pack(1) and bool
// width don't cause portability surprises across MSVC / g++.
bool read_u8 (FILE* f, uint8_t*  v) { return fread(v, 1, 1, f) == 1; }
bool read_u32(FILE* f, uint32_t* v) { return fread(v, 4, 1, f) == 1; }
bool read_i32(FILE* f, int32_t*  v) { return fread(v, 4, 1, f) == 1; }
bool read_bytes(FILE* f, void* dst, size_t n) {
    return fread(dst, 1, n, f) == n;
}

void zero_glyphs(gosGlyphInfo& gi) {
    for(uint32_t i = 0; i < gi.num_glyphs_; ++i) {
        gosGlyphMetrics& g = gi.glyphs_[i];
        g.minx = g.maxx = g.miny = g.maxy = 0;
        g.advance = 0;
        g.valid = 0;
        g.u = g.v = 0;
    }
}

// Scan a glyph rect for tightest non-zero alpha rows. Returns false if the
// rect contained no opaque pixels.
bool scan_glyph_v_extent(const uint8_t* atlas, int atlas_w, int atlas_h,
                         int x, int y, int w, int h,
                         int* out_top, int* out_bot)
{
    if(w <= 0 || h <= 0) return false;
    if(x < 0 || y < 0 || x + w > atlas_w || y + h > atlas_h) return false;
    int top = -1, bot = -1;
    for(int row = 0; row < h; ++row) {
        const uint8_t* line = atlas + (y + row) * atlas_w + x;
        for(int col = 0; col < w; ++col) {
            if(line[col]) {
                if(top < 0) top = row;
                bot = row;
                break;
            }
        }
    }
    if(top < 0) return false;
    *out_top = top;
    *out_bot = bot;
    return true;
}

// Derive ascent / line_skip / per-glyph maxy + atlas v-shift from the
// tightest opaque rows across all valid glyphs. D3F doesn't encode a
// baseline, so all glyphs share the same vertical extent in the rendered
// output — top_trim shifts the atlas sample origin so the trimmed band
// aligns with the glyph quad height.
//
// Scan restricted to printable ASCII (0x20-0x7E). Rare extended-ASCII
// slots (accented capitals like Ä Ö Ü at 0xC4/0xD6/0xDC) reach 3-5 px
// higher than ordinary caps in the AgencyFB atlases — letting them
// drive global_top adds permanent blank headroom to every line of UI
// text and visibly pushes ASCII content low. Trade-off: accents on
// extended chars may render slightly clipped, but those chars are
// vanishingly rare in MC2's UI strings.
void calibrate_vertical(gosGlyphInfo& gi, const gosD3FAtlas& atlas,
                        const uint8_t* bX, const uint8_t* bY,
                        const uint8_t* bW, uint32_t font_height)
{
    int global_top = static_cast<int>(font_height);
    int global_bot = -1;
    const uint32_t scan_lo = 0x20;
    const uint32_t scan_hi = 0x7E;
    for(uint32_t c = scan_lo; c <= scan_hi && c < gi.num_glyphs_; ++c) {
        if(!gi.glyphs_[c].valid) continue;
        int top, bot;
        if(!scan_glyph_v_extent(atlas.pixels.get(), atlas.width, atlas.height,
                                bX[c], bY[c], bW[c], static_cast<int>(font_height),
                                &top, &bot)) {
            continue;
        }
        global_top = std::min(global_top, top);
        global_bot = std::max(global_bot, bot);
    }

    int top_trim = (global_bot >= 0) ? global_top : 0;
    int visible_height = (global_bot >= 0)
        ? (global_bot - global_top + 1)
        : static_cast<int>(font_height);

    visible_height = std::clamp(visible_height, 1, static_cast<int>(font_height));

    for(uint32_t c = 0; c < gi.num_glyphs_; ++c) {
        gosGlyphMetrics& g = gi.glyphs_[c];
        if(!g.valid) continue;
        g.miny = 0;
        g.maxy = visible_height;
        g.v   += static_cast<uint32_t>(top_trim);
    }

    gi.font_ascent_    = static_cast<uint32_t>(visible_height);
    gi.font_line_skip_ = static_cast<uint32_t>(visible_height) + 1; // +1 leading

    // Second pass: populate per-glyph ink bounds for the visual-bounds
    // API (gos_TextVisualBounds). Scans ALL 256 slots, not just ASCII —
    // extended glyphs need bounds too, even though they don't drive
    // global_top/global_bot. Stored relative to the rendered quad top
    // (post-shift), so a glyph that sat at atlas band row top_trim has
    // ink_top=0; an extended glyph that reaches above the trim line has
    // a negative ink_top.
    gi.ink_top_   = std::make_unique<int8_t[]>(gi.num_glyphs_);
    gi.ink_bot_   = std::make_unique<int8_t[]>(gi.num_glyphs_);
    gi.ink_valid_ = std::make_unique<uint8_t[]>(gi.num_glyphs_);

    for(uint32_t c = 0; c < gi.num_glyphs_; ++c) {
        if(!gi.glyphs_[c].valid) continue;
        int top, bot;
        if(!scan_glyph_v_extent(atlas.pixels.get(), atlas.width, atlas.height,
                                bX[c], bY[c], bW[c], static_cast<int>(font_height),
                                &top, &bot)) {
            continue;
        }
        int rel_top = top - top_trim;
        int rel_bot = bot - top_trim;
        rel_top = std::clamp(rel_top, int{INT8_MIN}, int{INT8_MAX});
        rel_bot = std::clamp(rel_bot, int{INT8_MIN}, int{INT8_MAX});
        gi.ink_top_[c]   = static_cast<int8_t>(rel_top);
        gi.ink_bot_[c]   = static_cast<int8_t>(rel_bot);
        gi.ink_valid_[c] = 1;
    }
}

bool parse_v4(FILE* f, gosGlyphInfo& gi, gosD3FAtlas& atlas)
{
    // sig already consumed
    char    szFaceName[64];
    int32_t iSize, iWeight, iTextureCount;
    uint8_t bItalic;
    uint32_t dwFontHeight;
    uint8_t bTexture[256], bX[256], bY[256], bW[256];
    int8_t  cA[256], cC[256];

    if(!read_bytes(f, szFaceName, 64))   return false;
    if(!read_i32  (f, &iSize))           return false;
    if(!read_u8   (f, &bItalic))         return false;
    if(!read_i32  (f, &iWeight))         return false;
    if(!read_i32  (f, &iTextureCount))   return false;
    if(!read_u32  (f, &dwFontHeight))    return false;
    if(!read_bytes(f, bTexture, 256))    return false;
    if(!read_bytes(f, bX, 256))          return false;
    if(!read_bytes(f, bY, 256))          return false;
    if(!read_bytes(f, bW, 256))          return false;
    if(!read_bytes(f, cA, 256))          return false;
    if(!read_bytes(f, cC, 256))          return false;

    if(iTextureCount != 1) {
        MC2_LOG(Assets, Debug, "d3f v4 with iTextureCount={:d} not supported (need 1)",
              mc2::fmt::as_i32(iTextureCount));
        return false;
    }
    if(dwFontHeight == 0 || dwFontHeight > D3F_MAX_ATLAS_DIM) {
        MC2_LOG(Assets, Debug, "d3f v4 implausible dwFontHeight={:d}", mc2::fmt::as_u32(dwFontHeight));
        return false;
    }

    uint32_t dwSize = 0;
    if(!read_u32(f, &dwSize))                  return false;
    if(dwSize == 0 || dwSize > D3F_MAX_ATLAS_DIM) {
        MC2_LOG(Assets, Debug, "d3f v4 implausible atlas dim={:d}", mc2::fmt::as_u32(dwSize));
        return false;
    }

    size_t pixel_count = static_cast<size_t>(dwSize) * static_cast<size_t>(dwSize);
    auto pixels = std::make_unique_for_overwrite<uint8_t[]>(pixel_count);
    if(!read_bytes(f, pixels.get(), pixel_count)) {
        return false;
    }

    gi.num_glyphs_   = 256;
    gi.start_glyph_  = 0;
    gi.glyphs_       = std::make_unique_for_overwrite<gosGlyphMetrics[]>(256);
    gi.font_ascent_  = dwFontHeight;     // overwritten by calibrate_vertical
    gi.font_line_skip_ = dwFontHeight;   // overwritten by calibrate_vertical
    zero_glyphs(gi);

    uint32_t max_adv = 0;
    for(int c = 0; c < 256; ++c) {
        gosGlyphMetrics& g = gi.glyphs_[c];
        int w   = static_cast<int>(bW[c]);
        int pre = static_cast<int>(cA[c]);
        int post= static_cast<int>(cC[c]);
        int adv = pre + w + post;

        // Under the renderer's "u/v = actual sample origin" contract,
        // u/v point at the glyph's pixels in the atlas (bX/bY) and
        // minx/maxx are the signed screen bearing rect.
        g.minx    = pre;
        g.maxx    = pre + w;
        g.miny    = 0;
        g.maxy    = static_cast<int32_t>(dwFontHeight);
        g.advance = adv;
        g.u       = bX[c];
        g.v       = bY[c];
        g.valid   = (w > 0) ? 1 : 0;

        if(g.valid && static_cast<uint32_t>(adv) > max_adv) max_adv = static_cast<uint32_t>(adv);
    }
    gi.max_advance_ = max_adv ? max_adv : dwFontHeight;

    atlas.pixels = std::move(pixels);
    atlas.width  = static_cast<int>(dwSize);
    atlas.height = static_cast<int>(dwSize);

    calibrate_vertical(gi, atlas, bX, bY, bW, dwFontHeight);
    return true;
}

bool parse_v1(FILE* f, gosGlyphInfo& gi, gosD3FAtlas& atlas)
{
    // sig already consumed
    uint32_t dwWidth, dwFontHeight, dwHeight;
    if(!read_u32(f, &dwWidth))        return false;
    if(!read_u32(f, &dwFontHeight))   return false;
    if(!read_u32(f, &dwHeight))       return false;

    if(dwWidth  == 0 || dwWidth  > D3F_MAX_ATLAS_DIM ||
       dwHeight == 0 || dwHeight > D3F_MAX_ATLAS_DIM ||
       dwFontHeight == 0 || dwFontHeight > dwHeight)
    {
        MC2_LOG(Assets, Debug, "d3f v1 implausible header w={:d} h={:d} fh={:d}",
              mc2::fmt::as_u32(dwWidth), mc2::fmt::as_u32(dwHeight), mc2::fmt::as_u32(dwFontHeight));
        return false;
    }

    uint32_t dwX[256], dwY[256], dwWidths[256];
    int32_t  nA[256], nC[256];
    if(!read_bytes(f, dwX,      sizeof(dwX)))      return false;
    if(!read_bytes(f, dwY,      sizeof(dwY)))      return false;
    if(!read_bytes(f, dwWidths, sizeof(dwWidths))) return false;
    if(!read_bytes(f, nA,       sizeof(nA)))       return false;
    if(!read_bytes(f, nC,       sizeof(nC)))       return false;

    size_t pixel_count = static_cast<size_t>(dwWidth) * static_cast<size_t>(dwHeight);
    auto pixels = std::make_unique_for_overwrite<uint8_t[]>(pixel_count);
    if(!read_bytes(f, pixels.get(), pixel_count)) {
        return false;
    }

    gi.num_glyphs_   = 256;
    gi.start_glyph_  = 0;
    gi.glyphs_       = std::make_unique_for_overwrite<gosGlyphMetrics[]>(256);
    gi.font_ascent_  = dwFontHeight;
    gi.font_line_skip_ = dwFontHeight;
    zero_glyphs(gi);

    // Build a uint8 per-char width view for calibrate_vertical, which
    // expects the v4 layout. v1 widths are uint32 — clamp to byte range
    // since atlas dims are bounded to 4096 and per-char widths are far
    // smaller in practice.
    uint8_t bX[256], bY[256], bW[256];
    uint32_t max_adv = 0;
    for(int c = 0; c < 256; ++c) {
        uint32_t w   = dwWidths[c];
        int      pre = nA[c];
        int      post= nC[c];
        // int64 sums: a hostile record must not overflow int; anything the int32 metrics cannot hold rejects the font.
        const int64_t adv64 = static_cast<int64_t>(pre) + static_cast<int64_t>(w) + post;
        const int64_t maxx64 = static_cast<int64_t>(pre) + static_cast<int64_t>(w);
        if(adv64 > INT32_MAX || adv64 < INT32_MIN || maxx64 > INT32_MAX || maxx64 < INT32_MIN || w > static_cast<uint32_t>(INT32_MAX)) {
            MC2_LOG(Assets, Debug, "d3f v1 glyph {:d} metrics out of range", mc2::fmt::as_u32(static_cast<uint32_t>(c)));
            gi.glyphs_.reset();
            gi.num_glyphs_ = 0;
            return false;
        }
        int      adv = static_cast<int>(adv64);

        gosGlyphMetrics& g = gi.glyphs_[c];
        g.minx    = pre;
        g.maxx    = static_cast<int32_t>(maxx64);
        g.miny    = 0;
        g.maxy    = static_cast<int32_t>(dwFontHeight);
        g.advance = adv;
        g.u       = dwX[c];
        g.v       = dwY[c];
        g.valid   = (w > 0) ? 1 : 0;

        if(g.valid && static_cast<uint32_t>(adv) > max_adv) max_adv = static_cast<uint32_t>(adv);

        bX[c] = static_cast<uint8_t>((dwX[c] & 0xFF));
        bY[c] = static_cast<uint8_t>((dwY[c] & 0xFF));
        bW[c] = (w > 255) ? 255 : static_cast<uint8_t>(w);
    }
    gi.max_advance_ = max_adv ? max_adv : dwFontHeight;

    atlas.pixels = std::move(pixels);
    atlas.width  = static_cast<int>(dwWidth);
    atlas.height = static_cast<int>(dwHeight);

    // Calibrate using the truncated bX/bY view. Atlases over 256px on
    // either axis would mis-locate the scan rect — guard.
    if(dwWidth <= 256 && dwHeight <= 256) {
        calibrate_vertical(gi, atlas, bX, bY, bW, dwFontHeight);
    }
    return atlas.pixels != nullptr;
} // parse_v1
} // anonymous namespace

bool gos_load_d3f(mc2::czstring d3fFile, gosGlyphInfo& gi, gosD3FAtlas& atlas)
{
    atlas.pixels.reset();
    atlas.width = atlas.height = 0;

    FILE* f = mc2::platform::OpenData(d3fFile, "rb");
    if(!f) return false;

    uint32_t sig = 0;
    if(!read_u32(f, &sig)) {
        fclose(f);
        return false;
    }
    bool ok = false;
    if(sig == D3F_SIG_V4) {
        ok = parse_v4(f, gi, atlas);
    } else if(sig == D3F_SIG_V1) {
        ok = parse_v1(f, gi, atlas);
    } else {
        MC2_LOG(Assets, Debug, "d3f: unrecognized signature 0x{:08x} in {}", mc2::fmt::as_u32(sig), mc2::fmt::safe(d3fFile));
    }

    fclose(f);

    if(!ok) {
        gi.glyphs_.reset();
        gi.num_glyphs_ = 0;
        atlas.pixels.reset();
        atlas.width = atlas.height = 0;
    }
    return ok;
}

// The legacy file stores five 32-bit header fields followed by glyph records.
bool gos_load_glyphs(mc2::czstring glyphFile, gosGlyphInfo& gi) {
    using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;
    File file(mc2::platform::OpenData(glyphFile, "rb"), &std::fclose);
    if (!file) {
        MC2_LOG(Core, Debug, "Cannot open legacy glyph file {}", mc2::fmt::safe(glyphFile));
        return false;
    }

    std::array<uint32_t, 5> header{};
    if (std::fread(header.data(), sizeof(header[0]), header.size(), file.get()) != header.size()) {
        MC2_LOG(Core, Debug, "gos_load_glyphs: short header in {}", mc2::fmt::safe(glyphFile));
        return false;
    }

    const auto [count, first, advance, ascent, spacing] = header;

    // The record table must be non-empty and fit in the bytes that follow the header; a bogus count
    // would otherwise hand back a zero-length table or throw out of the allocation below.
    const long bodyPos = std::ftell(file.get());
    long endPos = -1;
    if (bodyPos >= 0 && std::fseek(file.get(), 0, SEEK_END) == 0)
        endPos = std::ftell(file.get());
    const bool countFits = count != 0 && endPos >= bodyPos &&
        static_cast<uint64_t>(count) * sizeof(gosGlyphMetrics) <= static_cast<uint64_t>(endPos - bodyPos) &&
        std::fseek(file.get(), bodyPos, SEEK_SET) == 0;
    if (!countFits) {
        MC2_LOG(Core, Debug, "gos_load_glyphs: bad header in {} (num_glyphs {:d})",
                mc2::fmt::safe(glyphFile), mc2::fmt::as_u32(count));
        gi.num_glyphs_ = 0;
        return false;
    }

    auto glyphs = std::make_unique_for_overwrite<gosGlyphMetrics[]>(count);
    const size_t read = std::fread(glyphs.get(), sizeof(gosGlyphMetrics), count, file.get());
    if (read != count) {
        MC2_LOG(Core, Debug, "gos_load_glyphs: short read on {}, expected {:d} glyphs, got {:d}",
                mc2::fmt::safe(glyphFile), mc2::fmt::as_u32(count),
                mc2::fmt::as_u32(static_cast<uint32_t>(read)));
        gi.glyphs_.reset();
        gi.num_glyphs_ = 0;
        return false;
    }

    gi.num_glyphs_ = count;
    gi.start_glyph_ = first;
    gi.max_advance_ = advance;
    gi.font_ascent_ = ascent;
    gi.font_line_skip_ = spacing;
    gi.glyphs_ = std::move(glyphs);
    // Pre-fold legacy metrics into the renderer's "u/v = actual sample
    // origin" contract. The on-disk .glyph format stores u/v as a cell
    // origin and minx / (font_ascent - maxy) as both screen offset and
    // atlas shift. The renderer no longer adds those into the UV; do
    // the shift here so the legacy path renders pixel-identical.
    //
    // Guards underflow into uint32 u/v with a SPEW so a malformed
    // community .glyph that violates the assumption is visible in the
    // log rather than silently sampling atlas col 0.
    for(uint32_t i = 0; i < gi.num_glyphs_; ++i) {
        gosGlyphMetrics& g = gi.glyphs_[i];
        // int64 so a hostile record cannot overflow; a result the int32 sample origin cannot hold rejects the file.
        int64_t shifted_u = static_cast<int64_t>(g.u) + g.minx;
        int64_t shifted_v = static_cast<int64_t>(g.v) + (static_cast<int64_t>(gi.font_ascent_) - g.maxy);
        if(shifted_u > INT32_MAX || shifted_v > INT32_MAX) {
            MC2_LOG(Core, Debug, "glyph pre-fold overflow in {} at idx {:d}; rejecting font", mc2::fmt::safe(glyphFile), mc2::fmt::as_u32(i));
            gi.glyphs_.reset();
            gi.num_glyphs_ = 0;
            return false;
        }
        if(shifted_u < 0 || shifted_v < 0) {
            MC2_LOG(Core, Debug, "glyph pre-fold underflow in {} at idx {:d} (u={:d} minx={:d} v={:d} maxy={:d} ascent={:d}); clamping to 0",
                  mc2::fmt::safe(glyphFile), mc2::fmt::as_u32(i), mc2::fmt::as_u32(g.u), mc2::fmt::as_i32(g.minx), mc2::fmt::as_u32(g.v), mc2::fmt::as_i32(g.maxy), mc2::fmt::as_u32(gi.font_ascent_));
            shifted_u = std::max<int64_t>(shifted_u, 0);
            shifted_v = std::max<int64_t>(shifted_v, 0);
        }
        g.u = static_cast<uint32_t>(shifted_u);
        g.v = static_cast<uint32_t>(shifted_v);
    }

    return true;
}

std::string gos_font_sibling_path(mc2::czstring dir, mc2::czstring name, mc2::czstring ext)
{
    // A non-empty dir already ends in a separator; an empty one means the working directory, so the result stays relative.
    return std::string(dir) + name + ext;
}

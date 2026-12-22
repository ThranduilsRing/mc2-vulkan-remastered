// text_tool: bake a TrueType font into a glyph atlas (<out>.bmp) and a metrics table (<out>.glyph).
//
//   text_tool <font.ttf> <pixel size 1..99> <output base name>
//
// The atlas is a grid of cells, 32 glyphs per row, one cell per code point in [32, 255). Every cell
// is as wide as the widest advance in the font and as tall as the font's line skip. The bitmap is
// padded up to power-of-two dimensions. The .glyph file is the layout gos_load_glyphs reads back.
#include "gos_font.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>

namespace {

constexpr int kFirstCode = 32;
constexpr int kCodeEnd = 255;
constexpr int kGlyphCount = kCodeEnd - kFirstCode;
constexpr int kCellsPerRow = 32;
constexpr int kMaxPixelSize = 99;

int next_pow2(int n)
{
    int p = 1;
    while (p < n)
        p *= 2;
    return p;
}

// Fixed field order of the .glyph header, followed by the raw metrics records.
void write_glyph_file(const std::string& path, const gosGlyphInfo& info) {
    std::FILE* out = std::fopen(path.c_str(), "wb");
    if (!out) {
        std::printf("fopen: %s\n", std::strerror(errno));
        return;
    }
    const std::uint32_t header[5] = {info.num_glyphs_, info.start_glyph_, info.max_advance_, info.font_ascent_,
                                     info.font_line_skip_};
    if (std::fwrite(header, sizeof header, 1, out) == 1) // records without a header are useless
        std::fwrite(info.glyphs_.get(), sizeof(gosGlyphMetrics), info.num_glyphs_, out);
    std::fclose(out);
}

struct Rendered {
    gosGlyphMetrics metrics{};
    SDL_Surface* image = nullptr; // stays null when the font cannot draw the code point
};

// Reports why the tool stops; the result is its exit status.
template <typename... Args>
int fail(const char* format, Args... args) {
    std::printf(format, args...);
    return EXIT_FAILURE;
}

// Exists while SDL and SDL_ttf are up. On destruction the font goes first, then SDL_ttf, then SDL.
struct FontSession {
    TTF_Font* font = nullptr;

    ~FontSession() {
        if (font)
            TTF_CloseFont(font);
        TTF_Quit();
        SDL_Quit();
    }
};

} // namespace

// SDL_main.h turns this into SDL_main on Windows, so every path returns its status explicitly.
int main(int argc, char* argv[]) {
    if (argc < 4)
        return fail("%s <font_name.ttf> <size> <out_font_name>\n", argv[0]);

    const char* fontPath = argv[1];
    const int pixelSize = std::atoi(argv[2]);
    const std::string base = argv[3];
    if (pixelSize <= 0 || pixelSize > kMaxPixelSize)
        return fail("Invalid font size: %d\n", pixelSize);
    const std::string bitmapPath = base + ".bmp";
    const std::string glyphPath = base + ".glyph";

    if (!SDL_Init(0))
        return fail("SDL_Init: %s\n", SDL_GetError());
    if (!TTF_Init())
        return fail("TTF_Init: %s\n", SDL_GetError());
    FontSession session;
    TTF_Font* const font = session.font = TTF_OpenFont(fontPath, static_cast<float>(pixelSize));
    if (!font)
        return fail("TTF_OpenFont: %s\n", SDL_GetError());
    TTF_SetFontOutline(font, 0);

    const int height = TTF_GetFontHeight(font);
    const int ascent = TTF_GetFontAscent(font);
    const int descent = TTF_GetFontDescent(font);
    const int lineSkip = TTF_GetFontLineSkip(font);

    std::printf("The font max height is: %d\n", height);
    std::printf("The font ascent is: %d\n", ascent);
    std::printf("The font descent is: %d\n", descent);
    std::printf("family: %s, style: %s, size:%d\n", TTF_GetFontFamilyName(font), TTF_GetFontStyleName(font), pixelSize);

    // Pass 1: rasterise every code point and find the widest advance.
    const SDL_Color white = {255, 255, 255, 255};
    std::vector<Rendered> glyphs(kGlyphCount);
    int widest = 0;
    for (int n = 0; n < kGlyphCount; ++n) {
        const int code = kFirstCode + n;
        Rendered& g = glyphs[n];
        g.image = TTF_RenderGlyph_Solid(font, code, white);
        if (g.image) {
            g.metrics.valid = 1;
            TTF_GetGlyphMetrics(font, code, &g.metrics.minx, &g.metrics.maxx, &g.metrics.miny, &g.metrics.maxy,
                                &g.metrics.advance);
            if (g.metrics.advance > widest)
                widest = g.metrics.advance;
        } else {
            std::printf("TTF_RenderGlyph+Blended: %d : %s\n", code, SDL_GetError());
        }
    }

    // Pass 2: lay the cells out on a grid and blit.
    const int rows = (kGlyphCount + kCellsPerRow - 1) / kCellsPerRow;
    SDL_Surface* atlas = SDL_CreateSurface(next_pow2(kCellsPerRow * widest), next_pow2(rows * lineSkip),
                                           SDL_PIXELFORMAT_ARGB8888);
    if (!atlas)
        return fail("SDL_CreateSurface: %s\n", SDL_GetError());
    SDL_FillSurfaceRect(atlas, nullptr, SDL_MapSurfaceRGBA(atlas, 0, 0, 0, 0));

    for (int n = 0; n < kGlyphCount; ++n) {
        Rendered& g = glyphs[n];
        if (g.image) {
            SDL_Rect cell = {(n % kCellsPerRow) * widest, (n / kCellsPerRow) * lineSkip, 0, 0};
            SDL_BlitSurface(g.image, nullptr, atlas, &cell);
            g.metrics.u = static_cast<std::uint32_t>(cell.x);
            g.metrics.v = static_cast<std::uint32_t>(cell.y);
        }
    }

    gosGlyphInfo info;
    info.num_glyphs_ = kGlyphCount;
    info.start_glyph_ = kFirstCode;
    info.max_advance_ = static_cast<std::uint32_t>(widest);
    info.font_ascent_ = static_cast<std::uint32_t>(ascent);
    info.font_line_skip_ = static_cast<std::uint32_t>(lineSkip);
    info.glyphs_ = std::make_unique<gosGlyphMetrics[]>(kGlyphCount);
    for (int n = 0; n < kGlyphCount; ++n)
        info.glyphs_[n] = glyphs[n].metrics;

    write_glyph_file(glyphPath, info);
    SDL_SaveBMP(atlas, bitmapPath.c_str());

    for (Rendered& g : glyphs)
        SDL_DestroySurface(g.image);
    SDL_DestroySurface(atlas);
    return EXIT_SUCCESS;
}

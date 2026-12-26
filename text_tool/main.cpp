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

void print_usage()
{
    std::printf("Usage: text_tool <font_name.ttf> <size> <out_font_name>\n");
    std::printf("  size: pixel size, 1..%d\n", kMaxPixelSize);
    std::printf("  writes <out_font_name>.glyph and <out_font_name>.bmp\n");
}

// Writes the .glyph file. A failure is reported but never changes the exit code.
void write_glyph_file(const std::string& path, const std::vector<gosGlyphMetrics>& records,
                      Uint32 cellWidth, Uint32 ascent, Uint32 lineSkip)
{
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        std::printf("Cannot open %s: %s\n", path.c_str(), std::strerror(errno));
        return;
    }
    const Uint32 header[5] = {static_cast<Uint32>(kGlyphCount), static_cast<Uint32>(kFirstCode),
                                     cellWidth, ascent, lineSkip};
    if (std::fwrite(header, sizeof(header), 1, file) != 1) {
        // Without a header the records would be unreadable, so they are not written.
        std::printf("Cannot write header of %s\n", path.c_str());
    } else if (std::fwrite(records.data(), sizeof(gosGlyphMetrics), records.size(), file) != records.size()) {
        std::printf("Cannot write glyph records of %s\n", path.c_str());
    }
    if (std::fclose(file) != 0)
        std::printf("Cannot finish writing %s\n", path.c_str());
}

} // namespace

int main(int argc, char** argv)
{
    if (argc <= 3) {
        print_usage();
        return 1;
    }
    const int pixelSize = std::atoi(argv[2]);   // text gives 0, which is rejected below
    if (pixelSize < 1 || pixelSize > kMaxPixelSize) {
        std::printf("Invalid font size '%s': it must be a number from 1 to %d\n", argv[2], kMaxPixelSize);
        return 1;
    }
    const std::string base = argv[3];

    if (!SDL_Init(0)) {
        std::printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    if (!TTF_Init()) {
        std::printf("TTF_Init failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    TTF_Font* font = TTF_OpenFont(argv[1], static_cast<float>(pixelSize));
    if (font == nullptr) {
        std::printf("Cannot open font %s: %s\n", argv[1], SDL_GetError());
        TTF_Quit();
        SDL_Quit();
        return 1;
    }

    const char* family = TTF_GetFontFamilyName(font);
    const char* style = TTF_GetFontStyleName(font);
    std::printf("Height: %d\nAscent: %d\nDescent: %d\nFamily: %s\nStyle: %s\nSize: %d\n", TTF_GetFontHeight(font),
                TTF_GetFontAscent(font), TTF_GetFontDescent(font), family ? family : "(none)", style ? style : "(none)",
                pixelSize);

    // Render every glyph first: the cell width depends on the widest advance.
    const SDL_Color white = {255, 255, 255, 255};
    std::vector<gosGlyphMetrics> records(kGlyphCount);
    std::vector<SDL_Surface*> images(kGlyphCount, nullptr);
    int cellWidth = 0;
    for (int n = 0; n < kGlyphCount; ++n) {
        const int code = kFirstCode + n;
        gosGlyphMetrics& rec = records[n];
        std::memset(&rec, 0, sizeof(rec));
        images[n] = TTF_RenderGlyph_Solid(font, static_cast<Uint32>(code), white);
        if (!images[n]) {
            std::printf("Cannot render glyph %d: %s\n", code, SDL_GetError());
            continue;
        }
        int minx = 0, maxx = 0, miny = 0, maxy = 0, advance = 0;
        if (!TTF_GetGlyphMetrics(font, static_cast<Uint32>(code), &minx, &maxx, &miny, &maxy, &advance))
            std::printf("No metrics for glyph %d: %s\n", code, SDL_GetError());
        rec.valid = 1;
        rec.minx = minx;
        rec.maxx = maxx;
        rec.miny = miny;
        rec.maxy = maxy;
        rec.advance = advance;
        if (advance > cellWidth)
            cellWidth = advance;
    }
    const int cellHeight = TTF_GetFontLineSkip(font);
    const int rows = (kGlyphCount + kCellsPerRow - 1) / kCellsPerRow;

    SDL_Surface* atlas = SDL_CreateSurface(next_pow2(kCellsPerRow * cellWidth), next_pow2(rows * cellHeight),
                                           SDL_PIXELFORMAT_ARGB8888);
    if (!atlas) {
        std::printf("Cannot create atlas: %s\n", SDL_GetError());
        for (SDL_Surface* image : images)
            SDL_DestroySurface(image);   // null-safe
        ::TTF_CloseFont(font);
        ::TTF_Quit();
        SDL_Quit();
        return 1;
    }
    SDL_FillSurfaceRect(atlas, nullptr, 0);   // fully transparent black

    for (int n = 0; n < kGlyphCount; ++n) {
        if (!images[n])
            continue;
        const int cellX = (n % kCellsPerRow) * cellWidth;
        const int cellY = (n / kCellsPerRow) * cellHeight;
        SDL_Rect cell = {cellX, cellY, 0, 0};
        if (!SDL_BlitSurface(images[n], nullptr, atlas, &cell))
            std::printf("Cannot blit glyph %d: %s\n", kFirstCode + n, SDL_GetError());
        records[n].u = static_cast<Uint32>(cellX);
        records[n].v = static_cast<Uint32>(cellY);
    }

    write_glyph_file(base + ".glyph", records, static_cast<Uint32>(cellWidth),
                     static_cast<Uint32>(TTF_GetFontAscent(font)), static_cast<Uint32>(cellHeight));
    if (!SDL_SaveBMP(atlas, (base + ".bmp").c_str()))
        std::printf("Cannot write %s.bmp: %s\n", base.c_str(), SDL_GetError());

    SDL_DestroySurface(atlas);
    for (SDL_Surface* image : images)
        SDL_DestroySurface(image);
    ::TTF_CloseFont(font);
    ::TTF_Quit();
    SDL_Quit();
    return 0;
}

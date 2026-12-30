// MC2_HUD_SKIP: the opaque parts of the in-game HUD, in scene pixels. The game publishes them before it draws the mission; the main ground
// pass takes them and marks stencil bit 0x04, which the ground's colour (it wants stencil 0) and the water keep off.
#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

extern uint32_t g_mc2RenderFrame;

namespace mc2::hud_mask {
constexpr uint32_t kStencil = 0x04;
struct Rect { int x, y, w, h; };

// Rectangles (on an 8 px grid) of the pixels that are solid and have only solid pixels within `inset` of them. Outside the picture counts as
// solid: a filter that reads past the border reads the border pixel again, which lies under the same panel. `solid` is used up.
inline std::vector<Rect> inner(std::vector<uint8_t>& solid, int w, int h, int inset) {
    std::vector<uint8_t> line;
    const auto erode = [&](int count, int length, int step, int next) {
        line.resize(length);
        for (int k = 0; k < count; ++k) {
            uint8_t* p = solid.data() + static_cast<size_t>(k) * next;
            for (int i = 0, run = inset; i < length; ++i) { run = p[static_cast<size_t>(i) * step] ? run + 1 : 0; line[i] = run > inset; }
            for (int i = length - 1, run = inset; i >= 0; --i) {
                run = p[static_cast<size_t>(i) * step] ? run + 1 : 0;
                line[i] &= static_cast<uint8_t>(run > inset);
            }
            for (int i = 0; i < length; ++i) p[static_cast<size_t>(i) * step] = line[i];
        }
    };
    erode(h, w, 1, w);
    erode(w, h, w, 1);
    constexpr int cell = 8;
    std::vector<Rect> out;
    std::vector<size_t> open, grown;   // the rectangles that end on the row of cells above
    for (int y = 0; y < h; y += cell) {
        const int tall = std::min(cell, h - y);
        const auto full = [&](int x) {
            for (int j = y; j < y + tall; ++j)
                for (int i = x; i < std::min(x + cell, w); ++i)
                    if (!solid[static_cast<size_t>(j) * w + i]) return false;
            return true;
        };
        grown.clear();
        for (int x = 0; x < w;) {
            if (!full(x)) { x += cell; continue; }
            int end = x + cell;
            while (end < w && full(end)) end += cell;
            const int wide = std::min(end, w) - x;
            const auto same = std::find_if(open.begin(), open.end(), [&](size_t i) { return out[i].x == x && out[i].w == wide; });
            if (same != open.end()) { out[*same].h += tall; grown.push_back(*same); }
            else { grown.push_back(out.size()); out.push_back({x, y, wide, tall}); }
            x = end;
        }
        open.swap(grown);
    }
    return out;
}

inline uint32_t g_frame = ~0u;
inline int g_width = 0, g_height = 0;
inline std::vector<Rect> g_rects;

inline void publish(int w, int h, const std::vector<Rect>& rects) {
    g_frame = g_mc2RenderFrame; g_width = w; g_height = h; g_rects = rects;
}
// This frame's rectangles for a scene of exactly the screen's size, once; otherwise none (a scaled scene marks nothing).
inline std::vector<Rect> take(int w, int h) {
    if (g_frame != g_mc2RenderFrame || w != g_width || h != g_height) return {};
    g_frame = ~0u;
    return std::move(g_rects);
}
}  // namespace mc2::hud_mask

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace mc2 {

// Clear RGB as well as alpha: filtered software fallback must not bleed pink.
inline void keyCursorPixels(std::span<uint8_t> rgba) {
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        if (rgba[i + 3] == 0 ||
            (rgba[i] == 255 && rgba[i + 1] == 0 && rgba[i + 2] == 255))
            rgba[i] = rgba[i + 1] = rgba[i + 2] = rgba[i + 3] = 0;
    }
}

// One native handle per shape/frame; failed creation leaves that slot empty.
template<class Handle> struct CursorShapes {
    std::vector<std::vector<Handle>> shapes;

    template<class Create> void create(std::span<const unsigned long> frames, Create make) {
        shapes.resize(frames.size());
        for (size_t shape = 0; shape < frames.size(); ++shape) {
            shapes[shape].resize(frames[shape] ? frames[shape] : 1);
            for (size_t frame = 0; frame < shapes[shape].size(); ++frame)
                shapes[shape][frame] = make(shape, frame);
        }
    }

    Handle get(long shape, long frame) const {
        if (shape < 0 || static_cast<size_t>(shape) >= shapes.size()) return {};
        const auto& frames = shapes[shape];
        if (frames.empty()) return {};
        return frames[frame < 0 ? 0 : static_cast<size_t>(frame) % frames.size()];
    }
};


// Player option CursorSize: 0 1x, 1 1.5x, 2 2x, 3 3x. Out-of-range values read as 1x.
inline float cursorScaleFactor(int option) {
    static constexpr float kScales[] = {1.0f, 1.5f, 2.0f, 3.0f};
    return option >= 0 && option < 4 ? kScales[option] : 1.0f;
}

// Hard-edged (nearest) enlarge of a w x h RGBA image to dw x dh: no blur on the pixel-art cursors.
inline std::vector<uint8_t> scaleCursorNearest(const std::vector<uint8_t>& rgba, int w, int h, int dw, int dh) {
    std::vector<uint8_t> out(static_cast<size_t>(dw) * dh * 4);
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x) {
            const size_t src = (static_cast<size_t>(y * h / dh) * w + static_cast<size_t>(x * w / dw)) * 4;
            const size_t dst = (static_cast<size_t>(y) * dw + x) * 4;
            for (int c = 0; c < 4; ++c) out[dst + c] = rgba[src + c];
        }
    return out;
}

// ACCESS-08 High-contrast cursor (option CursorOutline): a two-ring outline around the cursor, white next to it and black outside, `ring`
// pixels each, so the cursor reads on bright and dark ground alike. The image grows by 2*ring on every side (outW/outH); the caller moves the
// hotspot by cursorOutlinePad(ring). Pixels with any alpha are copied unchanged; a pixel counts as solid for the rings at alpha >= 128.
inline int cursorOutlineRing(float scale) { const int r = static_cast<int>(scale); return r < 1 ? 1 : r; }
inline int cursorOutlinePad(int ring) { return 2 * ring; }
inline std::vector<uint8_t> outlineCursor(const std::vector<uint8_t>& rgba, int w, int h, int ring, int& outW, int& outH) {
    const int pad = cursorOutlinePad(ring);
    outW = w + 2 * pad;
    outH = h + 2 * pad;
    std::vector<uint8_t> out(static_cast<size_t>(outW) * outH * 4, 0);
    const auto alphaAt = [&](int x, int y) -> int {
        return x >= 0 && y >= 0 && x < w && y < h ? rgba[(static_cast<size_t>(y) * w + x) * 4 + 3] : 0;
    };
    for (int y = 0; y < outH; ++y)
        for (int x = 0; x < outW; ++x) {
            const int sx = x - pad, sy = y - pad;
            uint8_t* d = &out[(static_cast<size_t>(y) * outW + x) * 4];
            if (alphaAt(sx, sy) != 0) {
                const uint8_t* s = &rgba[(static_cast<size_t>(sy) * w + sx) * 4];
                d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
                continue;
            }
            int dist = pad + 1;   // Chebyshev distance to the nearest solid pixel, up to pad
            for (int dy = -pad; dy <= pad && dist > 1; ++dy)
                for (int dx = -pad; dx <= pad; ++dx) {
                    if (alphaAt(sx + dx, sy + dy) < 128) continue;
                    const int c = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
                    dist = std::min(dist, c);
                }
            if (dist > pad) continue;
            const uint8_t v = dist <= ring ? 255 : 0;
            d[0] = d[1] = d[2] = v;
            d[3] = 255;
        }
    return out;
}

} // namespace mc2

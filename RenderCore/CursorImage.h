#pragma once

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

} // namespace mc2

#pragma once

#include <algorithm>
#include <cmath>

namespace gui_window_policy {
// Use the same IO flag selector in production and the capture regression rows.
template<class IO> inline bool capturesKeyboard(const IO& io) { return io.WantTextInput; }
inline float scaleForHeight(float height) {
    return std::clamp(height / 1080.0f, 1.0f, 4.0f);
}

// ACCESS-03: the TextScale option step (0..4) as a text multiplier, 100% to 200% in 25% steps; out of range reads the
// nearest end. Step 0 is exactly 1, so the default draws every glyph where it drew before.
inline float textScaleForOption(int step) {
    return 1.0f + 0.25f * static_cast<float>(std::clamp(step, 0, 4));
}

// Apply to every selected font through IO; retain the existing default-font height scale.
template<class IO> inline void applyTextScale(IO& io, float heightScale, int step) {
    io.FontDefault->Scale = heightScale;
    io.FontGlobalScale = textScaleForOption(step);
}

// Leave partially visible windows alone; recover windows wholly off the work area.
inline float clampPosition(float position, float size, float origin, float extent) {
    if (extent <= 0.0f) return position;
    if (!std::isfinite(position)) return origin;
    if (position + size > origin && position < origin + extent) return position;
    return std::clamp(position, origin, origin + std::max(0.0f, extent - size));
}
}

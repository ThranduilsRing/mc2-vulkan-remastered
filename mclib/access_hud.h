// mclib/access_hud.h -- ACCESS-08 low-vision HUD options: thicker selection brackets and larger unit health bars.
//
// WHAT: the pass count / arm length of Appearance::drawSelectBrackets and the size factor of Appearance::drawBars (mclib/appear.cpp), from
// RenderOptions thickSelection and healthBarSize. WHY: the stock 1-pixel brackets and 38x4 bars are hard to see at 4K and for low-vision
// players. Defaults (off, 100%) return exactly 1 pass / 1.0, so the stock HUD draws the same pixels. Presentation only. Header-only.
#pragma once

namespace mc2::access {

// Thick selection draws the bracket set three times, each one pixel further out, with arms 1.6x as long.
inline int selectionPasses(bool thick) { return thick ? 3 : 1; }
inline float selectionArmScale(bool thick) { return thick ? 1.6f : 1.0f; }

// HealthBarSize 0 100%, 1 150%, 2 200%; out of range reads as 100%.
inline float healthBarScale(int option) {
    static constexpr float kScales[] = {1.0f, 1.5f, 2.0f};
    return option >= 0 && option < 3 ? kScales[option] : 1.0f;
}

}  // namespace mc2::access

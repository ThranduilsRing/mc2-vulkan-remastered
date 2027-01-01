#pragma once

// Pure helpers behind the mission GUI input fixes (Astra HIGH 12-19, #104-#111). Header-only so the unit test pins each one.
#include <cstdint>
#include <span>
#include <vector>

#include "../mclib/math/glm_config.h"

namespace mc2::guiinput {

inline bool inCursorBank(long cursor, long base) { return cursor >= base && cursor < base + 64; }

// #104: Options > Controls > Rotate speed scales the continuous keyboard rotation rate (degrees per second), not just the snap size.
inline float scaledRotateRate(float degPerSec, float speedMult) { return degPerSec * speedMult; }

// #106: a drag has begun once the cursor's world position left the press point on either axis.
inline bool dragMoved(float startX, float startY, float x, float y) { return startX != x || startY != y; }

// #107: move arrow sector (0..31) from the screen-space offset of the goal from the mover. A vertical offset (dx == 0) is the
// steepest slope, not zero. slopeTest is the MC1 table of sector boundaries.
inline long moveArrowRotation(float dx, float dy) {
    static const float slopeTest[8] = {0.09849140f, 0.30334668f, 0.53451114f, 0.82067879f,
                                       1.21850353f, 1.87086841f, 3.29655821f, 10.15317039f};
    const float adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    float slope = 0.0f;
    if (adx > 1e-5f) slope = ady / adx;
    else if (ady > 1e-5f) slope = 1.0e9f;
    long counter = 0;
    while (counter < 8 && slope > slopeTest[counter]) counter++;
    if (dy < 0) return dx < 0 ? counter : 8 + (8 - counter);
    if (dx > 0) return 16 + counter;
    const long r = 24 + (8 - counter);
    return r == 32 ? 0 : r;
}

// #108: the move marker art (walk arrow vs run arrow with bar) is built once; rebuild it when the order kind changes.
inline bool markerNeedsRebuild(bool haveMarker, bool builtBarArt, bool wantBarArt) { return !haveMarker || builtBarArt != wantBarArt; }

// #109: a mover with no pilot has no executing queue and is skipped.
template <class Pilot>
inline bool pilotQueueIdle(Pilot* pilot) { return pilot && !pilot->getExecutingTacOrderQueue(); }

// #110: command-verb fixture state (select-object pins, walk-unit-offscreen leg) is mission-scoped.
struct WalkLeg {
    bool active = false;
    bool returning = false;
    long partId = -1;
    glm::vec3 origin{0.0f}, target{0.0f};
    uint32_t startFrame = 0;
};
struct VerbsState {
    std::vector<long> pinned;
    WalkLeg walk;
    void reset() { pinned.clear(); walk = WalkLeg{}; }
};

// #111: GameObject::getDamage() is always 0 for movers; read the armor locations instead.
inline bool belowFullArmor(std::span<const float> cur, std::span<const unsigned char> mx) {
    const size_t n = cur.size() < mx.size() ? cur.size() : mx.size();
    for (size_t i = 0; i < n; ++i) if (cur[i] < static_cast<float>(mx[i])) return true;
    return false;
}

// #1944: the mouse is on the HUD for the pick only when it is over a widget as DRAWN. The raw test (authored rects, full width)
// over-claims beside and above a shrunk bar and misses a bar drawn larger than authored (UI scale Large/Largest on ultrawide);
// the HUD-inverse test is the drawn place in both cases, so it alone decides.
inline bool overDrawnHud(bool inAuthoredHudInverse) { return inAuthoredHudInverse; }

// Pure model of one authored widget rect drawn at `scale` about the bottom-centre anchor, then placed in a canvas box
// (cx, cw = box left and width on a screen sw wide; the box is full height). True when (x, y) is inside the DRAWN rect.
inline bool overDrawnRect(float x, float y, float l, float t, float r, float b, float sw, float sh, float scale, float cx, float cw) {
    const float ax = sw * 0.5f;
    auto fx = [&](float v) { return cx + (ax + (v - ax) * scale) * (cw / sw); };
    auto fy = [&](float v) { return sh + (v - sh) * scale; };
    return x >= fx(l) && x <= fx(r) && y >= fy(t) && y <= fy(b);
}

}  // namespace mc2::guiinput

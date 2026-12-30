// EdgePanReach.h - how much of each window edge the OS cursor can never reach.
// A windowed 4096x2160 window on a narrower display hangs off the screen, so the
// cursor stops at the display edge before it touches the window edge and the
// camera edge-scroll zone (a few pixels wide) is never entered.
#pragma once
#include <algorithm>

namespace mc2 {

struct EdgeInsets { float left, right, top, bottom; };   // window points

// win/display rects are in desktop points. Insets are never negative; a window that does not
// touch the display at all (parked off-screen for unattended runs) has none, and no inset
// exceeds half the window so a bad rect cannot disable the opposite edge.
inline EdgeInsets edgePanInsets(float winX, float winY, float winW, float winH,
                                float dispX, float dispY, float dispW, float dispH, float maxFrac = 0.5f)
{
    EdgeInsets e{ 0.0f, 0.0f, 0.0f, 0.0f };
    if (winW <= 0.0f || winH <= 0.0f || dispW <= 0.0f || dispH <= 0.0f)
        return e;
    if (winX >= dispX + dispW || winX + winW <= dispX || winY >= dispY + dispH || winY + winH <= dispY)
        return e;
    e.left   = std::min(std::max(0.0f, dispX - winX), winW * maxFrac);
    e.top    = std::min(std::max(0.0f, dispY - winY), winH * maxFrac);
    e.right  = std::min(std::max(0.0f, (winX + winW) - (dispX + dispW)), winW * maxFrac);
    e.bottom = std::min(std::max(0.0f, (winY + winH) - (dispY + dispH)), winH * maxFrac);
    return e;
}

// The part of the window the player can see, as fractions of the window (0..1): the window rect clipped to the
// display it is on. Same math as the edge-pan insets (one source), so a window that fits the display is 0,0,1,1.
struct VisibleFractions { float left, top, right, bottom; };

inline VisibleFractions visibleWindowFractions(float winX, float winY, float winW, float winH,
                                               float dispX, float dispY, float dispW, float dispH)
{
    if (winW <= 0.0f || winH <= 0.0f)
        return { 0.0f, 0.0f, 1.0f, 1.0f };
    const EdgeInsets e = edgePanInsets(winX, winY, winW, winH, dispX, dispY, dispW, dispH, 1.0f);
    return { e.left / winW, e.top / winH, 1.0f - e.right / winW, 1.0f - e.bottom / winH };
}

// The display area a window spans, from its clipped part on each display (x, y, w, h in desktop points; empty parts
// skipped). Parts that tile their bounding box (side by side monitors) give that box; parts that leave a gap
// (staggered monitors) give the biggest part, so no area without a display counts as visible.
struct ReachRect { int x, y, w, h; };

inline ReachRect spannedDisplayRect(const ReachRect* parts, int count)
{
    ReachRect box{ 0, 0, 0, 0 }, biggest{ 0, 0, 0, 0 };
    long long sum = 0;
    for (int i = 0; i < count; ++i) {
        const ReachRect& p = parts[i];
        if (p.w <= 0 || p.h <= 0)
            continue;
        const long long area = static_cast<long long>(p.w) * p.h;
        sum += area;
        if (area > static_cast<long long>(biggest.w) * biggest.h)
            biggest = p;
        if (box.w <= 0) { box = p; continue; }
        const int x2 = std::max(box.x + box.w, p.x + p.w), y2 = std::max(box.y + box.h, p.y + p.h);
        box.x = std::min(box.x, p.x); box.y = std::min(box.y, p.y);
        box.w = x2 - box.x; box.h = y2 - box.y;
    }
    return sum == static_cast<long long>(box.w) * box.h ? box : biggest;
}

// The video panel's shift from its place in the HUD canvas to the top-right corner of the visible area, as
// fractions of the full surface (add fx * width, fy * height in whatever space the panel is drawn in). The panel
// keeps its authored margin from the canvas corner, so the canvas box (box* in surface pixels, surface surfW x
// surfH) is the reference. A 16:9 window that fits its display gives 0,0.
struct CornerShift { float fx, fy; };

inline CornerShift videoPanelCornerShift(const VisibleFractions& vis, float boxX, float boxY, float boxW, float boxH,
                                         float surfW, float surfH)
{
    if (surfW <= 0.0f || surfH <= 0.0f)
        return { 0.0f, 0.0f };
    return { vis.right - (boxX + boxW) / surfW, vis.top - boxY / surfH };
}

} // namespace mc2

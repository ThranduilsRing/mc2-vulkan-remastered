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
                                float dispX, float dispY, float dispW, float dispH)
{
    EdgeInsets e{ 0.0f, 0.0f, 0.0f, 0.0f };
    if (winW <= 0.0f || winH <= 0.0f || dispW <= 0.0f || dispH <= 0.0f)
        return e;
    if (winX >= dispX + dispW || winX + winW <= dispX || winY >= dispY + dispH || winY + winH <= dispY)
        return e;
    e.left   = std::min(std::max(0.0f, dispX - winX), winW * 0.5f);
    e.top    = std::min(std::max(0.0f, dispY - winY), winH * 0.5f);
    e.right  = std::min(std::max(0.0f, (winX + winW) - (dispX + dispW)), winW * 0.5f);
    e.bottom = std::min(std::max(0.0f, (winY + winH) - (dispY + dispH)), winH * 0.5f);
    return e;
}

} // namespace mc2

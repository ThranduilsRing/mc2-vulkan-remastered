// DisplayFit.h - which resolutions a display can actually show, and what to run when the saved one is not among them.
// A display can advertise modes beyond its desktop (a 3840x2160 monitor listing DCI 4096x2160); a window of that size hangs
// off the screen, so the options screen must not offer it and a saved one must fall back.
#pragma once
#include <vector>

namespace mc2::displayfit {

struct Mode { int w = 0, h = 0, bpp = 0; };

// desk* <= 0 means "unknown display" (headless, offscreen harness, failed query): nothing is filtered.
inline bool fits(int w, int h, int deskW, int deskH)
{
    return deskW <= 0 || deskH <= 0 || (w <= deskW && h <= deskH);
}

// Drops every mode wider or taller than the desktop. Never empties the list: when nothing fits it is left as it was.
inline void filterToDisplay(std::vector<Mode>& modes, int deskW, int deskH)
{
    std::vector<Mode> kept;
    for (const Mode& m : modes)
        if (fits(m.w, m.h, deskW, deskH))
            kept.push_back(m);
    if (!kept.empty())
        modes.swap(kept);
}

struct Startup { int w, h; bool fellBack; };

// The size to run: the saved one when the display shows it, else the largest offered mode that fits (by area), else the
// desktop size itself. A saved size that fits is kept even when the display does not list it as a mode.
inline Startup chooseStartup(int savedW, int savedH, const std::vector<Mode>& offered, int deskW, int deskH)
{
    if (fits(savedW, savedH, deskW, deskH))
        return { savedW, savedH, false };
    const Mode* best = nullptr;
    for (const Mode& m : offered)
        if (fits(m.w, m.h, deskW, deskH) && (!best || static_cast<long long>(m.w) * m.h > static_cast<long long>(best->w) * best->h))
            best = &m;
    if (best)
        return { best->w, best->h, true };
    return { deskW, deskH, true };
}

} // namespace mc2::displayfit

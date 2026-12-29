#pragma once
#include <algorithm>

namespace mc2::modsmenu {
// The main menu's MODS button opens a window listing the installed packs with their status, the texture pack pick, the add-on
// default and an Open mods folder button. Choices go to options.cfg and apply at the next start. Same shape as the career preview.
bool suppressMenuUpdate();   // top of MainMenu::update(): true = skip, the window owns this frame
bool isOpen();               // read only: the window is up (the update box stays away)
void openWindow();
void closeWindow();
void drawWindow();
// One pack's state word and colour: OFF is readable (opaque grey) and ON is amber, so the two differ at a glance.
struct PackStateLook { const char* word; float r, g, b, a; };
inline PackStateLook packStateLook(bool problem, bool pending, bool on) {
    if (problem) return {"problem", 0.95f, 0.25f, 0.18f, 1.f};
    if (pending) return {"needs a restart", 1.f, 0.7f, 0.2f, 1.f};
    if (on) return {"ON", 1.f, 0.54f, 0.f, 1.f};
    return {"OFF", 0.78f, 0.78f, 0.78f, 1.f};
}
// Whole rows only: the pack list shows as many complete rows as fit, the rest scrolls by whole rows.
inline int packRowsShown(float available, float rowHeight, int rowCount) {
    if (rowHeight <= 0.f || rowCount <= 0) return 0;
    const int fit = static_cast<int>(available / rowHeight);
    return std::max(1, std::min(rowCount, fit));
}
}

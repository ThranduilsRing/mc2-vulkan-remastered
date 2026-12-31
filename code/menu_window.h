#pragma once

namespace mcui {
// The title menu's ImGui windows share one frame and own input only while actually drawn.
struct MenuWindow {
    explicit MenuWindow(const char* title, float width = 0.f);   // width zero: the resizable Mods window sets its own bounds
    ~MenuWindow();
    MenuWindow(const MenuWindow&) = delete;
    MenuWindow& operator=(const MenuWindow&) = delete;
};
bool menuButton(const char* label);
}

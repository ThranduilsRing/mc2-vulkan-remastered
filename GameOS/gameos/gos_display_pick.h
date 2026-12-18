// gos_display_pick.h - which monitor the window opens on. Pure (no SDL types) so a unit test can drive it.
// options.cfg key Monitor holds a display name; empty or unknown means the primary display.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace mc2::displaypick {

struct Result { int index = -1; bool fellBack = false; };   // index -1: the primary display

// names[i] is the name of display i (the order SDL lists them). Empty `wanted`: primary, no fallback line. A name nothing matches: primary, fellBack.
inline Result pick(const std::vector<std::string>& names, std::string_view wanted)
{
    if (wanted.empty()) return {};
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == wanted) return { static_cast<int>(i), false };
    return { -1, true };
}

// The display the window opens on (an SDL_DisplayID; 0 = primary) and the names of every display, filled at startup in
// gameosmain_init.cpp. The options screen reads the names; gos_render.cpp reads the id when it makes the window.
inline unsigned g_chosenDisplayId = 0;
inline std::vector<std::string> g_displayNames;

}  // namespace mc2::displaypick

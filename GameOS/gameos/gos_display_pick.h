// gos_display_pick.h - which monitor the window opens on. Pure (no SDL types) so a unit test can drive it.
// options.cfg key Monitor holds a display name; empty or unknown means the primary display.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace mc2::displaypick {

struct Result { int index = -1; bool fellBack = false; };   // index -1: the primary display

// The saved identity of each display: its name, and for the second and later displays sharing a name "name #2", "name #3", so two
// identical monitors can be told apart. A name nobody repeats is unchanged (existing options.cfg files keep working).
inline std::vector<std::string> labels(const std::vector<std::string>& names)
{
    std::vector<std::string> out;
    for (size_t i = 0; i < names.size(); ++i) {
        int nth = 1;
        for (size_t j = 0; j < i; ++j) if (names[j] == names[i]) ++nth;
        out.push_back(nth == 1 ? names[i] : names[i] + " #" + std::to_string(nth));
    }
    return out;
}

// names[i] is the label (see labels()) of display i (the order SDL lists them). Empty `wanted`: primary, no fallback line. A name nothing matches: primary, fellBack.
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

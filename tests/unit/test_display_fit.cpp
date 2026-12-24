#include "doctest.h"
#include "RenderCore/DisplayFit.h"
#include <SDL3/SDL.h>
#include <cassert>
#include <vector>

using namespace mc2::displayfit;

namespace {
std::vector<Mode> advertised() {
    return { {4096, 2160, 32}, {3840, 2160, 32}, {2560, 1440, 32}, {1920, 1080, 32}, {1280, 720, 32}, {1024, 768, 32} };
}
}

TEST_CASE("display fit: a 4096x2160 mode is dropped on a 3840x2160 desktop") {
    auto modes = advertised();
    filterToDisplay(modes, 3840, 2160);
    REQUIRE(modes.size() == 5);
    CHECK(modes.front().w == 3840);
    for (const Mode& m : modes) CHECK((m.w <= 3840 && m.h <= 2160));
}
TEST_CASE("display fit: the native size and everything smaller stay, 4096 stays on a 4096 desktop") {
    auto modes = advertised();
    filterToDisplay(modes, 4096, 2160);
    CHECK(modes.size() == 6);
    auto small = advertised();
    filterToDisplay(small, 1920, 1080);
    REQUIRE(small.size() == 3);
    CHECK(small.front().w == 1920);
}
TEST_CASE("display fit: a taller-than-display mode is dropped too, an unknown display filters nothing") {
    std::vector<Mode> modes = { {1920, 1200, 32}, {1920, 1080, 32} };
    filterToDisplay(modes, 1920, 1080);
    CHECK(modes.size() == 1);
    auto all = advertised();
    filterToDisplay(all, 0, 0);
    CHECK(all.size() == 6);
    // Nothing fits (tiny desktop): the list is left as it was rather than emptied.
    auto none = advertised();
    filterToDisplay(none, 320, 200);
    CHECK(none.size() == 6);
}
TEST_CASE("display fit: startup keeps a saved size that fits, falls back to the largest offered otherwise") {
    const auto offered = advertised();
    auto s = chooseStartup(1920, 1080, offered, 3840, 2160);
    CHECK((s.w == 1920 && s.h == 1080 && !s.fellBack));
    s = chooseStartup(4096, 2160, offered, 3840, 2160);   // the owner's case
    CHECK((s.w == 3840 && s.h == 2160 && s.fellBack));
    s = chooseStartup(4096, 2160, offered, 4096, 2160);   // a real 4096 display keeps it
    CHECK((s.w == 4096 && s.h == 2160 && !s.fellBack));
    s = chooseStartup(4096, 2160, offered, 2560, 1440);
    CHECK((s.w == 2560 && s.h == 1440 && s.fellBack));
    s = chooseStartup(4096, 2160, {}, 3840, 2160);        // no mode list: the desktop size
    CHECK((s.w == 3840 && s.h == 2160 && s.fellBack));
    s = chooseStartup(4096, 2160, offered, 0, 0);         // unknown display (harness): untouched
    CHECK((s.w == 4096 && s.h == 2160 && !s.fellBack));
}

// The mode query of Platform/WindowInput.cpp, over a stand-in for SDL's display and mode lists.
namespace mode_query {
constexpr SDL_DisplayID kDisplay = 7;
std::vector<SDL_DisplayMode> offered;
std::vector<SDL_DisplayMode*> list;
int lent = 0;   // mode lists handed out and not freed yet

SDL_DisplayID* SDL_GetDisplays(int* count) {
    static SDL_DisplayID ids[] = {kDisplay};
    *count = 1;
    return ids;
}
SDL_DisplayMode** SDL_GetFullscreenDisplayModes(SDL_DisplayID display, int* count) {
    *count = 0;
    if (display != kDisplay) return nullptr;
    *count = static_cast<int>(offered.size());
    list.clear();
    for (SDL_DisplayMode& mode : offered) list.push_back(&mode);
    list.push_back(nullptr);
    ++lent;
    return list.data();
}
void SDL_free(SDL_DisplayID*) {}
void SDL_free(SDL_DisplayMode** given) { if (given) --lent; }
#include "window_display_mode.inc"

void offer(SDL_PixelFormat format, int w, int h, float density = 1.0f) {
    SDL_DisplayMode mode{};
    mode.displayID = kDisplay;
    mode.format = format;
    mode.w = w;
    mode.h = h;
    mode.pixel_density = density;
    offered.push_back(mode);
}
bool answers(int modeIndex, int wantW, int wantH, int wantBpp) {
    int w = -1, h = -1, bpp = -1;
    const bool ok = GetDisplayModeByIndex(0, modeIndex, &w, &h, &bpp);
    CHECK(lent == 0);
    return ok && w == wantW && h == wantH && bpp == wantBpp;
}
bool refuses(int displayIndex, int modeIndex) {
    int w = -1, h = -2, bpp = -3;
    const bool ok = GetDisplayModeByIndex(displayIndex, modeIndex, &w, &h, &bpp);
    CHECK(lent == 0);
    return !ok && w == -1 && h == -2 && bpp == -3;
}
}

TEST_CASE("display modes: size as listed and the depth of the pixel format, failures leave the outputs alone") {
    mode_query::offered.clear();
    mode_query::offer(SDL_PIXELFORMAT_XRGB8888, 1920, 1080);
    mode_query::offer(SDL_PIXELFORMAT_ARGB8888, 1280, 720, 2.0f);   // the pixel density does not scale the size
    mode_query::offer(SDL_PIXELFORMAT_RGB565, 640, 480);
    mode_query::offer(SDL_PIXELFORMAT_NV12, 1024, 768);             // a FourCC format has no depth
    CHECK(mode_query::answers(0, 1920, 1080, 24));
    CHECK(mode_query::answers(1, 1280, 720, 32));
    CHECK(mode_query::answers(2, 640, 480, 16));
    CHECK(mode_query::answers(3, 1024, 768, 0));
    CHECK(mode_query::refuses(0, -1));
    CHECK(mode_query::refuses(0, 4));
    CHECK(mode_query::refuses(1, 0));    // no such display
    CHECK(mode_query::refuses(-1, 0));
    mode_query::offered.clear();
    CHECK(mode_query::refuses(0, 0));    // the display lists no modes
}

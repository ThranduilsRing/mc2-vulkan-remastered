// RAlt debug-key cycles: the value each press moves to.
#include "doctest.h"
#include "gameos/gameos_debug_keys.h"

#include <cstring>

using namespace gosdebugkeys;

TEST_CASE("debug keys: surface mode walks 0..7 and wraps")
{
    CHECK(nextSurfaceMode(0.0f) == 1);
    CHECK(nextSurfaceMode(6.0f) == 7);
    CHECK(nextSurfaceMode(7.0f) == 0);
    CHECK(nextSurfaceMode(8.0f) == 1);   // coming out of the cement view
    CHECK(std::strcmp(surfaceModeLabel(0), "OFF") == 0);
    CHECK(std::strcmp(surfaceModeLabel(3), "BLURRED colormap") == 0);
    CHECK(std::strcmp(surfaceModeLabel(7), "CLOUD factor") == 0);
    CHECK(surfaceModeLabel(8) == nullptr);
}

TEST_CASE("debug keys: cement view toggles")
{
    CHECK(nextCementMode(0.0f) == 8.0f);
    CHECK(nextCementMode(3.0f) == 8.0f);
    CHECK(nextCementMode(8.0f) == 0.0f);
    CHECK(nextCementMode(7.5f) == 8.0f);
}

TEST_CASE("debug keys: prop mode labels")
{
    CHECK(std::strcmp(propModeLabel(0), "normal") == 0);
    CHECK(std::strcmp(propModeLabel(5), "TEX-only") == 0);
    CHECK(std::strcmp(propModeLabel(7), "TEX+HIGHLIGHT") == 0);
    CHECK(std::strcmp(propModeLabel(9), "?") == 0);
}

TEST_CASE("debug keys: HUD scale cycle")
{
    CHECK(nextHudScale(1.0f) == 0.90f);
    CHECK(nextHudScale(0.90f) == 0.85f);
    CHECK(nextHudScale(0.85f) == 0.80f);
    CHECK(nextHudScale(0.80f) == 1.00f);
    CHECK(nextHudScale(0.5f) == 1.00f);
}

TEST_CASE("debug keys: screen shadow cycle")
{
    auto s = nextScreenShadow({false, 0});
    CHECK(s.enabled); CHECK(s.debug == 0);
    s = nextScreenShadow(s);
    CHECK(s.enabled); CHECK(s.debug == 1);
    s = nextScreenShadow(s);
    CHECK(!s.enabled); CHECK(s.debug == 0);
    s = nextScreenShadow({false, 1});   // stale debug value while off still turns on cleanly
    CHECK(s.enabled); CHECK(s.debug == 0);
}

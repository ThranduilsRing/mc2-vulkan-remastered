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

TEST_CASE("debug keys: a match refuses the key that stops the steps and the crash test")
{
    CHECK_FALSE(altKeyAllowed('d', false, true));
    CHECK_FALSE(altKeyAllowed('d', true, true));
    CHECK_FALSE(altKeyAllowed('c', true, true));
    CHECK(altKeyAllowed('c', false, true));
    for (unsigned key : {'1', '4', '5', '7', '8', '9', 'p'}) {
        CAPTURE(key);
        CHECK(altKeyAllowed(key, false, true));
    }
    CHECK(altKeyAllowed('d', false, false));
    CHECK(altKeyAllowed('c', true, false));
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

TEST_CASE("debug keys: who may use them")
{
    CHECK_FALSE(hotkeyRowAllowed(isDeveloperRow(false, true, false), false));   // Alt rows of the mission table (damage, teleport, debug windows)
    CHECK_FALSE(hotkeyRowAllowed(isDeveloperRow(false, false, true), false));   // Ctrl+arrows turn the sun
    CHECK(hotkeyRowAllowed(isDeveloperRow(true, true, false), false));          // a player row rebound to Alt+S stays
    CHECK(hotkeyRowAllowed(isDeveloperRow(false, true, false, true), false));   // Ctrl+Alt+Z hides the interface for every player
    CHECK(hotkeyRowAllowed(isDeveloperRow(false, true, false), true));
	CHECK_FALSE(devKeysOn(false, false, false));
	CHECK(devKeysOn(true, false, false));
	CHECK(devKeysOn(false, true, false));
	CHECK(devKeysOn(false, false, true));
	CHECK_FALSE(devKeysOn(true, true, false, true));   // the Steam Deck: off with dev and debug keys on
	CHECK(devKeysOn(true, true, false, false));        // other machines: on
	CHECK(devKeysOn(true, true, true, true));          // the editor keeps its keys
}

TEST_CASE("debug keys: without the switch only Alt+5 acts; with it the match rule stays")
{
	for (unsigned key : {'1', '4', '7', '8', '9', 'p', 'd', 'c', 'f'}) {
		CAPTURE(key);
		CHECK_FALSE(altKeyAllowed(key, false, false, false));
		CHECK_FALSE(altKeyAllowed(key, true, false, false));
	}
	CHECK(altKeyAllowed('5', false, false, false));
	CHECK(altKeyAllowed('5', false, true, false));
	CHECK(altKeyAllowed('p', false, false, true));
	CHECK_FALSE(altKeyAllowed('d', false, true, true));
}

TEST_CASE("debug keys: the camera's Ctrl+Alt+[ and Ctrl+Alt+V act only with the switch")
{
	CHECK_FALSE(cameraDevKeyActs(true, true, false, false));
	CHECK(cameraDevKeyActs(true, true, false, true));
	CHECK_FALSE(cameraDevKeyActs(true, true, true, true));
	CHECK_FALSE(cameraDevKeyActs(true, false, false, true));
	CHECK_FALSE(cameraDevKeyActs(false, true, false, true));
}

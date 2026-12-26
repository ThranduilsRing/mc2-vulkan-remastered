// Pure decision logic for the data/defs/ui <-> exe
// lockstep contract (gui/UiDefsLockstep.h). Locks package version-compare,
// zero-element load decision, and the zero-draw fail-soft-to-legacy decision.

#include "doctest.h"

#include "../../gui/UiDefs.h"
#include "../../gui/UiDefsLockstep.h"

using namespace UiDefs;

TEST_CASE("parseUiPackageVersionText: canonical PACKAGE.fit") {
    const char* fit =
        "FITini\n"
        "\n"
        "[UiPackage]\n"
        "l Version = 1\n"
        "\n"
        "FITend\n";
    CHECK(parseUiPackageVersionText(fit) == 1);
}

TEST_CASE("parseUiPackageVersionText: case-insensitive key, flexible spacing") {
    CHECK(parseUiPackageVersionText("VERSION=7") == 7);
    CHECK(parseUiPackageVersionText("version   =   42") == 42);
    CHECK(parseUiPackageVersionText("ul VeRsIoN\t=\t3\n") == 3);
}

TEST_CASE("parseUiPackageVersionText: comments do not satisfy the key") {
    const char* fit =
        "FITini\n"
        "// version manifest, expected version = 99 (comment, must not parse)\n"
        "[UiPackage]\n"
        "l Version = 2\n"
        "FITend\n";
    CHECK(parseUiPackageVersionText(fit) == 2);
}

TEST_CASE("parseUiPackageVersionText: missing / malformed => -1") {
    CHECK(parseUiPackageVersionText(nullptr) == -1);
    CHECK(parseUiPackageVersionText("") == -1);
    CHECK(parseUiPackageVersionText("FITini\n[UiPackage]\nFITend\n") == -1);
    CHECK(parseUiPackageVersionText("Version = abc") == -1);   // non-numeric
    CHECK(parseUiPackageVersionText("Version 1") == -1);       // no '='
}

TEST_CASE("uiPackageVersionOk: exact match only") {
    CHECK(uiPackageVersionOk(1, 1));
    CHECK_FALSE(uiPackageVersionOk(2, 1));   // newer package, older exe
    CHECK_FALSE(uiPackageVersionOk(1, 2));   // older package, newer exe
    CHECK_FALSE(uiPackageVersionOk(-1, 1));  // manifest missing/unparseable
    CHECK_FALSE(uiPackageVersionOk(-1, -1)); // both invalid is still not ok
}

TEST_CASE("uiPackageVersionOk: current expected version accepts shipped manifest") {
    // Lock: the constant and the shipped data/defs/ui/PACKAGE.fit move together.
    CHECK(uiPackageVersionOk(kExpectedUiPackageVersion, kExpectedUiPackageVersion));
}

TEST_CASE("pageElementCountAcceptable: zero-element page is a load failure") {
    CHECK_FALSE(pageElementCountAcceptable(0));
    CHECK(pageElementCountAcceptable(1));
    CHECK(pageElementCountAcceptable(250));
}

TEST_CASE("pageShouldFailSoftToLegacy: zero-draw decision") {
    // loaded, non-passthrough, rendered once, zero draws => fail-soft
    CHECK(pageShouldFailSoftToLegacy(true, false, true, 0));
    // produced output => page owns the screen
    CHECK_FALSE(pageShouldFailSoftToLegacy(true, false, true, 12));
    // not yet rendered => give the page its first measured frame
    CHECK_FALSE(pageShouldFailSoftToLegacy(true, false, false, 0));
    // legacy passthrough pages never black-clear; no fail-soft needed
    CHECK_FALSE(pageShouldFailSoftToLegacy(true, true, true, 0));
    // unloaded page is handled by the load-failure path, not fail-soft
    CHECK_FALSE(pageShouldFailSoftToLegacy(false, false, true, 0));
}

TEST_CASE("wheel rows: ten movements of 0.1 move one row") {
    UiDefs::WheelRows wheel;
    for (int i = 0; i < 9; ++i) CHECK(wheel.add(0.1f) == 0);
    CHECK(wheel.add(0.1f) == 1);
    CHECK(wheel.add(0.1f) == 0);
}

TEST_CASE("wheel rows: three notches in one frame move three rows") {
    UiDefs::WheelRows wheel;
    CHECK(wheel.add(3.0f) == 3);
    CHECK(wheel.add(1.0f) == 1);
}

TEST_CASE("wheel rows: turning round drops the old fraction") {
    UiDefs::WheelRows wheel;
    CHECK(wheel.add(0.6f) == 0);
    CHECK(wheel.add(-0.5f) == 0);
    CHECK(wheel.add(-0.5f) == -1);
}

TEST_CASE("wheel rows: one source is used per frame") {
    CHECK(UiDefs::wheelNotches(100, -1.0f) == doctest::Approx(1.0f));
    CHECK(UiDefs::wheelNotches(0, -0.25f) == doctest::Approx(0.25f));
    CHECK(UiDefs::wheelNotches(0, 0.5f) == doctest::Approx(-0.5f));
}

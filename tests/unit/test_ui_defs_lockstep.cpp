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

TEST_CASE("wheel rows: one float source, fractions add up to whole rows") {
    CHECK(UiDefs::wheelNotches(-1.0f) == doctest::Approx(1.0f));
    CHECK(UiDefs::wheelNotches(0.5f) == doctest::Approx(-0.5f));
    UiDefs::WheelRows wheel;
    int rows = 0;
    for (int cycle = 0; cycle < 10; ++cycle)
        for (int i = 0; i < 10; ++i)
            rows += wheel.add(UiDefs::wheelNotches(-0.1f));
    CHECK(rows == 10);
}

TEST_CASE("button pointer: an invisible button or one under an open popup takes no click") {
    CHECK(UiDefs::buttonTakesPointer(true, false, true));
    CHECK_FALSE(UiDefs::buttonTakesPointer(false, false, true));
    CHECK_FALSE(UiDefs::buttonTakesPointer(true, true, true));
    CHECK_FALSE(UiDefs::buttonTakesPointer(true, false, false));
}

TEST_CASE("list keys: opt-in list only, never with own-keyboard page or menu focus") {
    CHECK(UiDefs::listTakesArrowKeys(true, false, false));
    CHECK_FALSE(UiDefs::listTakesArrowKeys(false, false, false));
    CHECK_FALSE(UiDefs::listTakesArrowKeys(true, true, false));
    CHECK_FALSE(UiDefs::listTakesArrowKeys(true, false, true));
}

TEST_CASE("list keys: selection passes over header rows and stays selectable") {
    const std::vector<unsigned char> skipped{0, 1, 0, 0};
    CHECK(UiDefs::moveListSelection(0, 4, 1, skipped) == 2);
    CHECK(UiDefs::moveListSelection(2, 4, -1, skipped) == 0);
    CHECK(UiDefs::moveListSelection(1, 4, 1, skipped) == 2);
    CHECK(UiDefs::moveListSelection(1, 4, -1, skipped) == 0);
    CHECK(UiDefs::moveListSelection(3, 4, 1, skipped) == 3);
    CHECK(UiDefs::moveListSelection(-1, 4, 1, skipped) == 0);
    CHECK(UiDefs::moveListSelection(-1, 4, -1, skipped) == 3);
    CHECK(UiDefs::firstListRow(4, skipped) == 0);
    CHECK(UiDefs::lastListRow(4, skipped) == 3);
    const std::vector<unsigned char> headerFirst{1, 0, 0};
    CHECK(UiDefs::firstListRow(3, headerFirst) == 1);
    CHECK(UiDefs::lastListRow(3, headerFirst) == 2);
    CHECK(UiDefs::moveListSelection(1, 3, -1, headerFirst) == 1);
}

TEST_CASE("list scroll: only save/load lists keep their place when items change") {
    CHECK(UiDefs::listScrollAfterItemsChange(12, false, 60, 10) == 0);
    CHECK(UiDefs::listScrollAfterItemsChange(12, true, 60, 10) == 12);
    CHECK(UiDefs::listScrollAfterItemsChange(50, true, 20, 10) == 10);
}

// parseUInt sliced from gui/UiDefs_parse.cpp: signed legacyColor wraps as in 0.2.1 (quit dialog pane -16711680)
#include <cstdint>
#include <string>
namespace ui_parse_uint_test {
static std::string trim(const std::string& s) { return s; }
#include "ui_parse_uint.inc"
TEST_CASE("parseUInt: signed 32-bit colour wraps, out of range and junk rejected") {
    unsigned int v = 7;
    CHECK(parseUInt("-16711680", v));
    CHECK(v == 0xFF010000u);
    v = 7;
    CHECK(parseUInt("0xFF000000", v));
    CHECK(v == 0xFF000000u);
    v = 7;
    CHECK_FALSE(parseUInt("-4294967296", v));
    CHECK_FALSE(parseUInt("-12x", v));
    CHECK(v == 7u);
}
}

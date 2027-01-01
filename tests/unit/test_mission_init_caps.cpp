// Ember hunt-030 H05/H08, hunt-031 H08/H09: capacity guards for mission init and briefing arrays.
#include "doctest.h"
#include "../../code/mission_init_caps.h"
#include "../../code/mod_limits.h"
#include <cstring>
#include <string>

TEST_CASE("hasRoom: appends stop at the capacity, never past it") {
    CHECK(mc2::caps::hasRoom(0, 255));
    CHECK(mc2::caps::hasRoom(254, 255));
    CHECK_FALSE(mc2::caps::hasRoom(255, 255));
    CHECK_FALSE(mc2::caps::hasRoom(1000, 256));
    CHECK_FALSE(mc2::caps::hasRoom(-1, 50));
}

TEST_CASE("pixelsFit: a thumbnail header larger than its payload is rejected") {
    CHECK(mc2::caps::pixelsFit(64 * 64 * 4, 64, 64, 32));
    CHECK_FALSE(mc2::caps::pixelsFit(64 * 64 * 4 - 1, 64, 64, 32));
    CHECK_FALSE(mc2::caps::pixelsFit(100, 30000, 30000, 32));
    CHECK_FALSE(mc2::caps::pixelsFit(100, 0, 8, 32));
    CHECK_FALSE(mc2::caps::pixelsFit(100, 8, 8, 0));
}

// ---- Astra HIGH 12-19 (758): mission init bounds ----
TEST_CASE("94 thumbnailFits: a 24-bit payload that the 4-byte consumer would overread is rejected") {
    CHECK_FALSE(mc2::caps::thumbnailFits(64 * 64 * 3, 64, 64, 24));
    CHECK(mc2::caps::thumbnailFits(64 * 64 * 4, 64, 64, 24));
    CHECK(mc2::caps::thumbnailFits(64 * 64 * 4, 64, 64, 32));
    CHECK_FALSE(mc2::caps::thumbnailFits(64 * 64 * 4, 64, 64, 0));
    // The reader copies width x width x 4: a 128x64 picture is short of 65536 bytes, a 64x128 one is not.
    CHECK_FALSE(mc2::caps::thumbnailFits(128 * 64 * 4, 128, 64, 32));
    CHECK(mc2::caps::thumbnailFits(64 * 128 * 4, 64, 128, 32));
}

TEST_CASE("92 weaponSpanLoaded: a short one-element array leaves the second element unset and is rejected") {
    float span[2] = {mc2::caps::kUnsetSpan, mc2::caps::kUnsetSpan};
    CHECK_FALSE(mc2::caps::weaponSpanLoaded(true, span));
    span[0] = 100.0f;
    CHECK_FALSE(mc2::caps::weaponSpanLoaded(true, span));
    span[1] = 200.0f;
    CHECK(mc2::caps::weaponSpanLoaded(true, span));
    CHECK_FALSE(mc2::caps::weaponSpanLoaded(false, span));
}

TEST_CASE("95 squadOverrideUsable: Squad0 16 would index alternatives 15 of 15") {
    CHECK(mc2::caps::squadOverrideUsable(0, 15));
    CHECK(mc2::caps::squadOverrideUsable(15, 15));
    CHECK_FALSE(mc2::caps::squadOverrideUsable(16, 15));
    CHECK_FALSE(mc2::caps::squadOverrideUsable(4294967295ul, 15));
}

TEST_CASE("97 warriorSlotInUse: an allocated-but-unreserved warrior slot is not a pilot") {
    struct W { bool used; bool isUsed() const { return used; } };
    W idle{false}, taken{true};
    CHECK_FALSE(mc2::caps::warriorSlotInUse(&idle));
    CHECK(mc2::caps::warriorSlotInUse(&taken));
    CHECK_FALSE(mc2::caps::warriorSlotInUse<W>(nullptr));
}

TEST_CASE("99 SlotLease: a reserved pilot slot is released unless committed") {
    int freed = 0, slot = 0;
    { mc2::caps::SlotLease lease(&slot, [&](int*) { ++freed; }); }
    CHECK(freed == 1);
    { mc2::caps::SlotLease lease(&slot, [&](int*) { ++freed; }); lease.commit(); }
    CHECK(freed == 1);
}

TEST_CASE("92 applyWeaponSpan: a short band after a good load falls back to the built-in values") {
    const float builtIn[2] = {0.f, 100.f};
    float band[2] = {0.f, 0.f};
    float span[2] = {10.f, 20.f};
    CHECK(mc2::caps::applyWeaponSpan(band, builtIn, true, span));
    CHECK(band[0] == 10.f);
    CHECK(band[1] == 20.f);
    span[0] = 30.f;
    span[1] = mc2::caps::kUnsetSpan;
    CHECK_FALSE(mc2::caps::applyWeaponSpan(band, builtIn, true, span));
    CHECK(band[0] == 0.f);
    CHECK(band[1] == 100.f);
}

TEST_CASE("orderDistance: half the band without the key, the content's distance with it, never past the unit's own reach") {
    const float medium[2] = {30.f, 120.f};
    CHECK(mc2::caps::orderDistance(0.f, medium, 180.f) == 45.f);
    CHECK(mc2::caps::orderDistance(0.f, medium, 10.f) == 45.f);   // MC2's rule does not look at the unit
    CHECK(mc2::caps::orderDistance(140.f, medium, 216.f) == 140.f);
    CHECK(mc2::caps::orderDistance(140.f, medium, 66.f) == 66.f);
    CHECK(mc2::caps::orderDistance(140.f, medium, -8.f) == 140.f);   // no weapons
}

TEST_CASE("group mates: a zero hole does not hide later slots") {
    const long mates[12] = {1, 0, 2, 0};
    long seen[2][2] = {};
    int n = 0;
    mc2::caps::forEachGroupMate(mates, 12, 2, [](long) { return true; }, [&](long slot, long mate) {
        seen[n][0] = slot; seen[n][1] = mate; ++n;
    });
    REQUIRE(n == 2);
    CHECK(seen[0][0] == 0); CHECK(seen[0][1] == 1);
    CHECK(seen[1][0] == 2); CHECK(seen[1][1] == 2);
}

TEST_CASE("48b canvasMouseToScreen: the same scaled mouse for tabs and objective buttons, scale not 1") {
    const auto p = mc2::caps::canvasMouseToScreen(400, 300, 2.4f, 1.8f, 0.f, 0.f);
    CHECK(p.x == doctest::Approx(960.f));
    CHECK(p.y == doctest::Approx(540.f));
    const auto q = mc2::caps::canvasMouseToScreen(100, 50, 1.f, 1.f, 10.f, 20.f);
    CHECK(q.x == doctest::Approx(110.f));
    CHECK(q.y == doctest::Approx(70.f));
}

TEST_CASE("HUD layout count: missing, below the fixed buttons and above 4096 fall back") {
    using mc2::limits::layoutCountValid;
    constexpr long fixedButtons = 21;
    constexpr long top = 4096;
    CHECK_FALSE(layoutCountValid(false, fixedButtons, fixedButtons));
    CHECK_FALSE(layoutCountValid(true, fixedButtons - 1, fixedButtons));
    CHECK_FALSE(layoutCountValid(true, -1, 0));
    CHECK(layoutCountValid(true, 0, 0));
    CHECK(layoutCountValid(true, 1, 0));
    CHECK(layoutCountValid(true, fixedButtons, fixedButtons));
    CHECK(layoutCountValid(true, top, fixedButtons));
    CHECK_FALSE(layoutCountValid(true, top + 1, fixedButtons));
    CHECK_FALSE(layoutCountValid(true, 0x7fffffffL, fixedButtons));
}

TEST_CASE("layoutCount validates the parsed FIT value: valid kept, bad or missing replaced by the minimum") {
    using mc2::limits::readLayoutCount;
    constexpr long required = 21;
    struct Case { bool present; long parsed; long want; bool bad; };
    const Case cases[] = {
        {true, required + 6, required + 6, false},   // stock staticCount above the minimum is kept
        {true, required, required, false},
        {true, required - 1, required, true},
        {true, 4096, 4096, false},
        {true, 4097, required, true},
        {true, -1, required, true},
        {true, 0x7fffffffL, required, true},
        {false, 99, required, true},                 // key missing: the reader leaves a value behind, it is ignored
    };
    for (const Case& c : cases) {
        bool bad = !c.bad;
        const long got = readLayoutCount([&](long& v) { v = c.parsed; return c.present; }, required, bad);
        CHECK(got == c.want);
        CHECK(bad == c.bad);
    }
    bool bad = true;
    CHECK(readLayoutCount([](long& v) { v = 0; return true; }, 0, bad) == 0);
    CHECK_FALSE(bad);
}

TEST_CASE("difficulty from options.cfg is held to 0 through 3") {
    using mc2::limits::clampDifficulty;
    CHECK(clampDifficulty(0) == 0);
    CHECK(clampDifficulty(1) == 1);
    CHECK(clampDifficulty(3) == 3);
    CHECK(clampDifficulty(4) == 3);
    CHECK(clampDifficulty(-1) == 0);
    CHECK(clampDifficulty(0x7fffffffL) == 3);
    CHECK(clampDifficulty(-0x7fffffffL - 1) == 0);
}

TEST_CASE("mission name longer than the save name buffer is cut, never written past") {
    struct Frame { char buf[16]; char guard[8]; } f;
    std::memset(&f, 'G', sizeof(f));
    const std::string longName(1000, 'a');
    mc2::limits::formatSaveName(f.buf, "Auto %s", longName.c_str());
    CHECK(std::strlen(f.buf) == sizeof(f.buf) - 1);
    CHECK(std::memcmp(f.buf, "Auto aaaa", 9) == 0);
    for (char c : f.guard) CHECK(c == 'G');
    mc2::limits::formatSaveName(f.buf, "Auto %s", "");
    CHECK(std::string(f.buf) == "Auto ");
    mc2::limits::formatSaveName(f.buf, "%s", std::string(sizeof(f.buf) - 1, 'b').c_str());
    CHECK(std::strlen(f.buf) == sizeof(f.buf) - 1);
    mc2::limits::formatSaveName(f.buf, "%s", std::string(sizeof(f.buf), 'b').c_str());
    CHECK(std::strlen(f.buf) == sizeof(f.buf) - 1);
    for (char c : f.guard) CHECK(c == 'G');
}

TEST_CASE("path lock range never passes the lock list or the steps of the path") {
    using mc2::limits::pathLockLastStep;
    constexpr long cap = 10;
    constexpr long start = 3;
    constexpr long steps = 100;
    CHECK(pathLockLastStep(start, 0, cap, steps) == start);
    CHECK(pathLockLastStep(start, 1, cap, steps) == start + 1);
    CHECK(pathLockLastStep(start, cap, cap, steps) == start + cap);
    CHECK(pathLockLastStep(start, cap + 1, cap, steps) == start + cap);
    CHECK(pathLockLastStep(start, 0x7fffffffL, cap, steps) == start + cap);
    CHECK(pathLockLastStep(start, -5, cap, steps) == start);
    CHECK(pathLockLastStep(start, cap, cap, start + 2) == start + 2);
}

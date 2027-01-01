// Astra HIGH 12-19 mission GUI input fixes (#104-#111): the pure helpers behind each call site (code/missiongui_input_fix.h).
#include <cstdio>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include "doctest.h"
#if __has_include("../../code/missiongui_input_fix.h")
#include "../../code/missiongui_input_fix.h"
#define MC2_GUIINPUT_FIX 1
#else
#define MC2_GUIINPUT_FIX 0
#endif
#include "../../code/waypoint_latch.h"
namespace {
bool sourceHas(const char* file, const char* needle) {
    std::string path = std::string(MC2_MISSIONGUI_SOURCE_ROOT) + "/" + file, text;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096]; size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
        std::fclose(f);
    }
    return text.find(needle) != std::string::npos;
}
template <class L, class = void> struct HasPendingRelease : std::false_type {};
template <class L> struct HasPendingRelease<L, std::void_t<decltype(std::declval<L&>().pendingRelease())>> : std::true_type {};
template <class L> void checkPendingRelease(L& l) {
    if constexpr (HasPendingRelease<L>::value) { CHECK(l.pendingRelease()); l.consumeRelease(); CHECK_FALSE(l.pendingRelease()); }
    else CHECK(false);   // old latch drops a release nobody took
}
}
#if MC2_GUIINPUT_FIX
using namespace mc2::guiinput;
TEST_CASE("Run and jump cursor banks stop before the next cursor") {
    CHECK(inCursorBank(175, 112));
    CHECK_FALSE(inCursorBank(176, 112));
    CHECK(inCursorBank(176, 176));
    CHECK(inCursorBank(239, 176));
    CHECK_FALSE(inCursorBank(240, 176));
}
TEST_CASE("#104 rotate speed multiplier scales the continuous keyboard rate") {
    CHECK(scaledRotateRate(45.0f, 4.0f) == doctest::Approx(180.0f));
    CHECK(scaledRotateRate(45.0f, 1.0f) == doctest::Approx(45.0f));
}
TEST_CASE("#106 drag starts when either axis moved") {
    CHECK(dragMoved(10.f, 20.f, 30.f, 20.f));   // X only
    CHECK(dragMoved(10.f, 20.f, 10.f, 50.f));   // Y only
    CHECK(dragMoved(10.f, 20.f, 11.f, 21.f)); CHECK_FALSE(dragMoved(10.f, 20.f, 10.f, 20.f));
}
TEST_CASE("#107 vertical move direction picks rotation 8 or 24") {
    CHECK(moveArrowRotation(0.0f, -5.0f) == 8);    // goal above on screen
    CHECK(moveArrowRotation(0.0f, 5.0f) == 24);    // goal below
    CHECK(moveArrowRotation(5.0f, 0.0f) == 16); CHECK(moveArrowRotation(-5.0f, 0.0f) == 0);
}
TEST_CASE("#108 move marker art is rebuilt when walk/run changes") {
    CHECK(markerNeedsRebuild(false, false, true)); CHECK_FALSE(markerNeedsRebuild(true, true, true));
    CHECK(markerNeedsRebuild(true, false, true));   // built walk, now run
    CHECK(markerNeedsRebuild(true, true, false));   // built run, now walk
}
namespace { struct FakePilot { bool exec = false; bool getExecutingTacOrderQueue() const { return exec; } }; }
TEST_CASE("#109 null pilot is tolerated before the queue is read") {
    FakePilot p; CHECK(pilotQueueIdle<FakePilot>(&p));
    p.exec = true; CHECK_FALSE(pilotQueueIdle<FakePilot>(&p));
    CHECK_FALSE(pilotQueueIdle<FakePilot>(nullptr));
}
TEST_CASE("#110 command verb fixture state clears on reset") {
    VerbsState s; s.pinned.push_back(7); s.walk.active = true; s.walk.partId = 42;
    s.reset();
    CHECK(s.pinned.empty()); CHECK_FALSE(s.walk.active); CHECK(s.walk.partId == -1);
}
TEST_CASE("#111 damaged health bar detects armor below max") {
    const float cur[3] = {10.f, 20.f, 5.f}; const unsigned char mx[3] = {10, 20, 10};
    CHECK(belowFullArmor(cur, mx));
    const float full[2] = {10.f, 20.f};
    CHECK_FALSE(belowFullArmor(full, mx)); CHECK_FALSE(belowFullArmor(std::span<const float>(cur, 0), mx));
}
TEST_CASE("#1944 ground beside and above the drawn bar is not HUD, drawn widgets are, at 16:9 and 21:9") {
    CHECK(overDrawnHud(true)); CHECK_FALSE(overDrawnHud(false));   // the HUD-inverse test alone: it is the drawn place, larger or smaller than authored
    // authored panel: full width tab strip 0..sw, 235 px high at the bottom, drawn at 0.8; 21:9 canvas is the centred 16:9 box
    struct Scr { float sw, sh, cx, cw; } const scr[2] = { {1920.f, 1080.f, 0.f, 1920.f}, {3440.f, 1440.f, 700.f, 2560.f} };
    for (const Scr& s : scr) {
        const float t = s.sh - 235.f, sc = 0.8f;
        auto on = [&](float x, float y) { return overDrawnRect(x, y, 0.f, t, s.sw, s.sh, s.sw, s.sh, sc, s.cx, s.cw); };
        const float top = s.sh - 235.f * sc;
        CHECK(on(s.cx + s.cw * 0.5f, s.sh - 10.f));          // on the bar
        CHECK_FALSE(on(s.cx + s.cw * 0.5f, top - 85.f));     // above the drawn tabs
        CHECK_FALSE(on(s.cx + 2.f, top - 1.f));              // just above the left corner
        if (s.cx > 0.f) { CHECK_FALSE(on(s.cx - 20.f, s.sh - 10.f)); CHECK_FALSE(on(s.sw - 5.f, s.sh - 10.f)); }   // beside the canvas
        // UI scale Largest: the bar is drawn larger than authored, so its top edge lies above the authored top and still counts
        auto big = [&](float x, float y) { return overDrawnRect(x, y, 0.f, t, s.sw, s.sh, s.sw, s.sh, 1.34f, s.cx, s.cw); };
        CHECK(big(s.cx + s.cw * 0.5f, t - 20.f));
        CHECK_FALSE(big(s.cx + s.cw * 0.5f, s.sh - 235.f * 1.34f - 2.f));
    }
}
#else
TEST_CASE("mission GUI input fix helpers are present") { CHECK(false); }
#endif
TEST_CASE("#105 a waypoint release survives frames until it is consumed") {
    mc2::input::WaypointLatch l;
    l.update(true, false, true);  l.update(false, false, true);   // tap on
    l.update(true, false, true);  l.update(false, false, true);   // tap off: released
    CHECK(l.released());
    l.update(false, false, true);  // GUI suspended: the consumer did not run, next frame arrives
    l.update(false, false, true); checkPendingRelease(l);
}
TEST_CASE("mission GUI input fixes are reached from their callers") {
    CHECK(sourceHas("code/missiongui.cpp", "degPerSecRot *= mc2::options::current().rotateSpeedMult"));
    CHECK(sourceHas("code/missiongui_cursor.cpp", "mc2::guiinput::dragMoved("));
    CHECK(sourceHas("code/missiongui_cursor.cpp", "mc2::guiinput::moveArrowRotation("));
    CHECK(sourceHas("code/missiongui_orders.cpp", "mc2::guiinput::markerNeedsRebuild("));
    CHECK(sourceHas("code/missiongui_style.cpp", "mc2::guiinput::pilotQueueIdle("));
    CHECK(sourceHas("code/missiongui_orders.cpp", "if ( !pMover || !pMover->getPilot() ) continue;"));
    CHECK(sourceHas("code/missiongui_uicmd_verbs.cpp", "WalkLeg& s_walk = s_verbs.walk;"));
    CHECK(sourceHas("code/missiongui.cpp", "commandVerbsReset();"));
    CHECK(sourceHas("code/missiongui_update.cpp", "latch.pendingRelease()"));
    CHECK(sourceHas("code/missiongui_style.cpp", "waypointLatch().consumeRelease()"));
    CHECK(sourceHas("code/missiongui_update.cpp", "moverBelowFullArmor( m )"));
}

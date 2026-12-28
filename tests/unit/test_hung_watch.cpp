// Trigger paths: hung_watch.h, focus_regain_meter.h (HUNG v1 rows, [FOCUS v1] alt-tab regain line).
#include "doctest.h"
#include "../../GameOS/gameos/hung_watch.h"
#include "../../GameOS/gameos/focus_regain_meter.h"
#include <fstream>
#include <iterator>
#include <string>

using mc2::hung::Edge;
using mc2::hung::Watch;

TEST_CASE("HUNG v1: one begin and one end per Windows hung span, with duration and page faults") {
    Watch w;
    CHECK(w.step(1000, false, 100) == Edge::None);
    CHECK(w.step(1500, true, 140) == Edge::Begin);
    CHECK(w.pfDelta == 40);                       // faults in the tick that saw the hang
    CHECK(w.step(2000, true, 900) == Edge::None);
    CHECK(w.step(2500, true, 950) == Edge::None);
    CHECK(w.step(3000, false, 1000) == Edge::End);
    CHECK(w.hungMs == 1500);
    CHECK(w.pfDelta == 860);                      // faults while hung
    CHECK(w.step(3500, false, 1000) == Edge::None);
}

TEST_CASE("HUNG v1: watchdog lateness, and the late row only past 2 s") {
    Watch w;
    w.step(1000, false, 0);
    CHECK(w.lateMs == 0);
    w.step(1500, false, 0);
    CHECK(w.lateMs == 0);
    w.step(3500, false, 0);                       // woke 2000 ms late: not over the row bound
    CHECK(w.lateMs == 1500);
    CHECK_FALSE(w.lateRow());
    CHECK(w.step(50000, true, 0) == Edge::Begin); // a 47 s freeze, seen hung on wake
    CHECK(w.lateMs == 46000);
    CHECK(w.lateRow());
}

TEST_CASE("SLOW_FRAME: time per phase within a frame, a revisited phase adds up, clear keeps the running phase") {
    static const char draw[] = "draw", swap[] = "swap";
    mc2::hung::PhaseClock c;
    c.enter(draw, 0);
    c.enter(swap, 300);
    c.enter(draw, 350);
    c.charge(600);
    REQUIRE(c.count == 2);
    CHECK(c.ms[0] == 550);
    CHECK(c.ms[1] == 50);
    c.clear();
    c.charge(700);
    CHECK(c.count == 1);
    CHECK(c.ms[0] == 100);
}

TEST_CASE("FOCUS v1: reports once, after the first present and the settle window") {
    mc2::focus::RegainMeter m;
    m.lost(1000);
    m.gained(3000);
    CHECK(m.awayMs == 2000);
    CHECK_FALSE(m.frame(3016, 16, 0));
    CHECK(m.regainMs == 16);
    CHECK_FALSE(m.frame(3400, 380, 3390));
    CHECK(m.firstPresentMs == 390);
    CHECK(m.frame(8100, 900, 8090));              // past the settle window: ready, the late frame is outside it
    CHECK(m.worstFrameMs == 380);
    CHECK_FALSE(m.frame(8200, 16, 8190));
}

TEST_CASE("hang dump: a pumped wait on a never-finishing worker trips the predicate, load checkpoints hold it off") {
    mc2::hung::HangClock stuck{0, 0};
    CHECK_FALSE(stuck.step(0, 7, 0));
    bool dumped = false;
    // The wait pumps the window every tick, but only a load checkpoint feeds lastLoadMs: it stays at the start.
    for (std::uint64_t now = 500; now <= 13000 && !dumped; now += 500) dumped = stuck.step(now, 7, 0);
    CHECK(dumped);
    CHECK_FALSE(stuck.step(13500, 7, 0));   // one dump per stall
    mc2::hung::HangClock loading{0, 0};
    loading.step(0, 7, 0);
    for (std::uint64_t now = 500; now <= 30000; now += 500) CHECK_FALSE(loading.step(now, 7, now - 1000));
}

TEST_CASE("hang dump: load progress renews the hold but a stuck load still dumps") {
    mc2::hung::LoadHold hold;
    mc2::hung::HangClock clock{0, 0};
    clock.step(0, 7, 0);
    bool dumped = false;
    std::uint64_t at = 0;
    for (std::uint64_t now = 500; now <= 70000 && !dumped; now += 500) {
        dumped = clock.step(now, 7, hold.stamp(now, 1, now));
        at = now;
    }
    CHECK_FALSE(dumped);
    CHECK(at == 70000);
    CHECK(clock.step(135000, 7, hold.stamp(135000, 1, 70000)));
    CHECK(hold.stamp(80000, 0, 79000) == 79000);   // closed: the last checkpoint
    CHECK(hold.stamp(80000, 0, 1234) == 70000);   // or the last sample that found the load held
    CHECK(hold.stamp(80500, 2, 1234) == 80500);   // a new scope gets a fresh cap
    // one scope closes and the next opens between two samples: the new one still gets its own cap
    CHECK(hold.stamp(80500 + mc2::hung::LoadHold::kCapMs + 500, 3, 1234) == 80500 + mc2::hung::LoadHold::kCapMs + 500);
}

TEST_CASE("hang report: names the load step, main phase and seconds in the newer one") {
    char line[160];
    mc2::hung::formatStepLine(line, sizeof line, "render_prewarm_ready", "logistics_add_mechs", 58);
    CHECK(std::string(line) == "Load step: render_prewarm_ready, main phase: logistics_add_mechs, for 58 s");
    mc2::hung::formatStepLine(line, sizeof line, nullptr, "draw", 0);
    CHECK(std::string(line) == "Load step: none, main phase: draw, for 0 s");
    mc2::hung::formatStepLine(line, sizeof line, "", nullptr, 12);
    CHECK(std::string(line) == "Load step: none, main phase: none, for 12 s");
    CHECK(mc2::hung::stepSeconds(100000, 40000, 0) == 60);
    CHECK(mc2::hung::stepSeconds(100000, 40000, 95000) == 5);
    CHECK(mc2::hung::stepSeconds(100000, 0, 0) == 0);
    CHECK(mc2::hung::stepSeconds(500, 0, 900) == 0);
}

namespace {
std::string read_repo_source(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + rel, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
bool crumb_before(const std::string& src, const char* marker, const char* crumb, std::size_t maxGap) {
    const auto m = src.find(marker);
    if (m == std::string::npos) return false;
    const auto c = src.rfind(crumb, m);
    return c != std::string::npos && m - c <= maxGap;
}
}

TEST_CASE("hang report: the steps after render_prewarm_ready carry a main-phase breadcrumb") {
    const std::string logistics = read_repo_source("code/logistics_begin.cpp");
    CHECK(crumb_before(logistics, "ObjectManager->numMechs = 0;", "graphics::main_phase(\"logistics_add_mechs\")", 200));
    CHECK(crumb_before(logistics, "for (auto & iter : list) {", "graphics::main_phase(\"logistics_add_mechs\")", 200));

    const std::string mission = read_repo_source("code/mission.cpp");
    const auto start = mission.find("void Mission::start (void)");
    const auto startCrumb = mission.find("graphics::main_phase(\"mission_start\")", start);
    const auto ready = mission.find("mission_phase_mark(\"mission_ready\")", start);
    CHECK(start != std::string::npos);
    CHECK(startCrumb != std::string::npos && ready != std::string::npos && startCrumb < ready);

    const std::string render = read_repo_source("GameOS/gameos/gos_render.cpp");
    const auto endEvents = render.find("void end_loading_events()");
    const auto endCrumb = render.find("main_phase(\"end_loading_events\")", endEvents);
    const auto endWork = render.find("mc2::load::checkpoint = nullptr;", endEvents);
    CHECK(endEvents != std::string::npos);
    CHECK(endCrumb != std::string::npos && endWork != std::string::npos && endCrumb < endWork);

    const std::string main = read_repo_source("GameOS/gameos/gameosmain.cpp");
    CHECK(crumb_before(main, "ctx->reserveSpareHostBlock()", "graphics::main_phase(\"reserve_spare_host_block\")", 200));
    CHECK(crumb_before(main, "mc2::warmup::arm(", "graphics::main_phase(\"warmup_arm\")", 200));

    const std::string crash = read_repo_source("Platform/win32/Crash.cpp");
    CHECK(crash.find("mc2::hung::formatStepLine") != std::string::npos);
    CHECK(crash.find("note_wine_version") != std::string::npos);
}

// merge-1223-121700, saveload-mc2_01: one frame held an 8.1 s quick load and a 5.2 s save after it; the game ran on.
TEST_CASE("hang dump: the time of a load does not count against the step after it, a real hang there still dumps") {
    for (const bool checkpoint : {true, false}) {   // a load that ends with a checkpoint, and one that has none
        mc2::hung::LoadHold hold;
        mc2::hung::HangClock clock{0, 0};
        clock.step(31000, 1200, 0);
        std::uint64_t now = 31500;
        for (; now <= 39000; now += 500) CHECK_FALSE(clock.step(now, 1200, hold.stamp(now, 1, checkpoint ? now : 0)));
        const std::uint64_t pump = checkpoint ? 39000 : 0;
        for (; now <= 44500; now += 500) CHECK_FALSE(clock.step(now, 1200, hold.stamp(now, 0, pump)));
        std::uint64_t at = 0;
        for (; now <= 60000 && !at; now += 500) if (clock.step(now, 1200, hold.stamp(now, 0, pump))) at = now;
        CHECK(at == 51500);   // more than 12 s after the load
    }
}

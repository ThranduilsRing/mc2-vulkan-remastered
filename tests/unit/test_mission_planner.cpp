// clang++ -std=c++23 tests/unit/test_mission_planner.cpp -o planner.exe
// With one argument, check a play_mission.py summary and the engine log it names.
#define MC2_PLANNER_STANDALONE
#include "../../code/mission_update_test.cpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
using namespace mission_bot;
#define CHECK(...) do { if (!(__VA_ARGS__)) { std::cerr << "Failed line " << __LINE__ << '\n'; std::exit(1); } } while (false)

static void lastGroup(std::string_view route, Point pending, bool pilotOnly = false) {
    State bot;
    CHECK(parseRoute(route, bot.route));
    Contacts visible;
    const auto& leg = bot.route.back();
    for (auto part : leg.ids) visible[part] = {leg.point, false, false, false, true};
    auto live = bot.replay({}, visible, {}, true);
    CHECK(live.act == Action::Attack && live.leg == 0 && live.target);
    CHECK(bot.replay({}, {}, {}, true).act == Action::Wait && !leg.done);
    for (auto& [key, c] : visible) c.defeated = true;
    if (pilotOnly) {
        visible[live.target].defeated = false; visible[live.target].pilotGone = true;
        CHECK(bot.replay({}, visible, {}, false).act == Action::Attack);
    }
    std::vector<Goal> goals(1);
    const auto replay = bot.replay(goals, visible, {}, true);
    CHECK(leg.done && replay.act == Action::Wait && !replay.target && !replay.point.known());
    const auto selected = choose(goals, {replay, {Action::Move, 0, 0, pending}}, {}, 1);
    CHECK(selected.leg == -1 && selected.point.distance(pending) == 0 && selected.act == (pending.known() ? Action::Move : Action::Wait));
}
static void replays() {
    // Endpoints and part lists from the four 5acbfd23 logs, line 30; reduced fixtures, not claims about unknown predicates.
    lastGroup("2088.18,-9371.66@-1e704+709+707+708", {8187.75f, 8253.08f}); // avalon01
    lastGroup("1938,-2475.24@-1e717+704+719", {}, true); // styk03
    lastGroup("10554,-3577.35@-1e717+716+708+709", {}); // hesp05
    lastGroup("9365.33,-7957.33@-1e716", {2436.58f, -5621.87f}, true); // eaton03
    // 0303 final p leg and the two following n records. Inability to capture
    // 753 cannot certify a transfer. Resolving the bonus must release its leg.
    State bot;
    CHECK(parseRoute("-957,-3902@1p753;3400,3600@1n704+705+706+707+708;3600,3400@1n709+710", bot.route));
    std::vector<Goal> goals(2); goals[1].required = false;
    Contacts known{{753, {{-957, -3902}, false, false, false, true}}};
    bot.tick = 6 * hz;
    CHECK(bot.replay(goals, known, {}, false).act == Action::Wait && !bot.route[0].done);
    goals[1].open = false;
    CHECK(bot.replay(goals, known, {}, false).act == Action::Wait && bot.route[0].done);
    CHECK(bot.route[1].ids.size() + bot.route[2].ids.size() == 7);
    CHECK(choose(goals, {{Action::Move, 0, 0, {}}}, {}, 1).act == Action::Wait);
    CHECK(parseRoute("3400,3600@0n704;3400,3600@0p704", bot.route));
    known[704] = {{3400, 3600}, false, false, false, true};
    CHECK(bot.replay(goals, known, {}, false).act == Action::Wait);
    known[704].capturable = true;
    CHECK(bot.replay(goals, known, {}, false).act == Action::Capture);
    known[704].owned = true;
    CHECK(bot.replay(goals, known, {}, false).act == Action::Wait && bot.route.back().done);
}
static void parser() {
    State bot;
    CHECK(parseRoute("4,-6;1,2@0u;2,4@0k;1,2@0b;1,2@0c;1,2@0a;1,2@-1e717+718", bot.route));
    CHECK(bot.route.size() == 7 && bot.route.front().objective == -1 && bot.route.back().ids == std::vector<long>{717, 718});
    for (auto bad : {"1", "2,z", "2,4@0e72+", "2,3@-2", "2,3@0n0", "1,2@0x", "4,5;bad", "inf,2"})
        CHECK(!parseRoute(bad, bot.route) && bot.route.size() == 7);
    CHECK(parseRoute("1,2;3,4@0u", bot.route));
    std::vector<Goal> goals(1);
    CHECK(bot.replay(goals, {}, {1, 2}, false).leg == 1);
    bot.tick = 30 * hz;
    CHECK(bot.replay(goals, {}, {3, 4}, false).act == Action::Wait);
    CHECK(waypointFor({Action::Move, 0, 0, {30, 40}}, 2) == 2 && waypointFor({}, 2) == -1);
    CHECK(waypointFor({Action::Move, 0, 0, {30, 40}, false, 0}, 2) == 0);
    CHECK(parseRoute("322,7156@0a", bot.route) && bot.replay(goals, {}, {322, 7156}, false).act == Action::Extract);
    goals[0].open = false;
    CHECK(bot.replay(goals, {}, {322, 7156}, false).act == Action::Wait);
    CHECK(parseRoute("30,40@-1b", bot.route));
    Contacts buildings{{15231, {{30, 40}, false, false, false, true, false, false, true}}};
    CHECK(bot.replay({}, buildings, {}, false).target == 15231);
    buildings[15231].destroyed = true;
    CHECK(bot.replay({}, buildings, {}, false).act == Action::Wait);
}
static void pursuit() {
    State bot;
    CHECK(parseRoute("500,500@0e717+718+719", bot.route));
    std::vector<Goal> goals(1);
    Contacts group{{717, {{10, 20}, false, false, false, true}}, {718, {{40, 60}, false, false, false, true}}};
    auto pick = [&]() { return bot.replay(goals, group, {}, false); };
    CHECK((bot.focus = pick().target) == 717);
    group[718].point = {1, 2}; CHECK(pick().target == 717);
    auto& p = bot.work[717];
    p.evidence(0, 200, 1, 0);
    p.sample(0, 900, {{512, 1, 2, 1, 0, 1177, 800}});
    p.sample(20 * hz, 910, {{512, 2, 3, 2, 0, 1089, 700}});
    p.sample(60 * hz, 920, {{512, 2, 3, 2, 0, 990, 700}});
    CHECK(!p.alternate() && p.available(60 * hz));
    p.sample(80 * hz, 950, {{512, 1, 2, 1, 0, 1177, 800}}); CHECK(p.alternate());
    p.sample(100 * hz, 950, {{512, 2, 3, 2, 0, 1089, 700}}); CHECK(!p.alternate());
    p.sample(120 * hz, 940, {{512, 2, 3, 2, 0, 1089, 700}});
    bot.tick = 120 * hz; CHECK(p.attempts == 1 && pick().target == 718);
    group[718].defeated = true; CHECK(pick().target == 0 && !bot.route[0].done);
    bot.tick += 20 * hz; CHECK(pick().target == 717);
    p.sample(bot.tick, 950, {});
    bot.tick += 60 * hz;
    p.sample(bot.tick, 950, {});
    CHECK(!p.available(bot.tick + 300 * hz) && p.attempts == 2);
    p.evidence(bot.tick, 199, 1, 0); CHECK(pick().target == 717 && p.attempts == 0);
    p.evidence(++bot.tick, 199, 1, 1); CHECK(p.last == bot.tick);
    p.evidence(++bot.tick, 199, 0, 1); CHECK(p.last == bot.tick);
    group[717].defeated = true; CHECK(!pick().target && !bot.route[0].done); // 719 has not appeared
    group[719] = {{100, 150}, false, false, false, true}; CHECK(pick().target == 719);
    group[719].defeated = true; CHECK(!pick().target && bot.route[0].done);
    bot = {}; CHECK(bot.route.empty() && bot.work.empty() && !bot.focus);
}
static void priorities() {
    std::vector<Goal> goals(3);
    goals[0].seconds = 70; goals[1].seconds = 60; goals[2].required = false; goals[2].seconds = 5;
    std::vector<Task> tasks{{Action::Attack, 0, 777, {100, 0}}, {Action::Move, 1, 0, {40, 0}}, {Action::Move, 2, 0, {1, 1}}};
    CHECK(choose(goals, tasks, {}, 10).goal == 1);
    tasks[0].point = {300, 0}; CHECK(choose(goals, tasks, {}, 10).goal == 0);
    goals[0].ready = false; CHECK(choose(goals, tasks, {}, 10).goal == 1);
    tasks.push_back({Action::Attack, 1, 705, {10, 0}, true});
    CHECK(choose(goals, tasks, {}, 10).target == 705);
    State bot;
    std::vector<Task> extract{{Action::Extract, 1, 0, {322, 7156}}};
    CHECK(selectTask(bot, goals, extract, {}, 10).act == Action::Extract);
    CHECK(selectTask(bot, goals, tasks, {}, 10).act == Action::Extract);
    goals[1].open = false; CHECK(selectTask(bot, goals, tasks, {}, 10).act != Action::Extract);
    tasks[2].point = {60, 0}; CHECK(choose(goals, tasks, {}, 10).act == Action::Wait);
    goals[2].seconds = 7; CHECK(choose(goals, tasks, {}, 10).goal == 2);
    CHECK(unsafe({0, 0}, {48, 0}, 50, true) && !unsafe({0, 0}, {56, 0}, 50, true) && !unsafe({0, 0}, {48, 0}, 50, false));
    CHECK(selectCapturer(0, {{513, 1}, {512, 1}}) == 512);
    CHECK(selectCapturer(513, {{513, 5}, {512, 1}}) == 513 && selectCapturer(513, {}) == 0);
    CHECK(role(Action::Capture, false, true) == Role::Capture && role(Action::Capture, false, false) == Role::Cover);
    CHECK(role(Action::Capture, true, false) == Role::Guard);
    for (int i = 0; i < 4; ++i) CHECK(role(Action::Extract, i == 0, i == 1) == Role::Extract);
}
static bool checkRun(std::string_view wrapper, std::istream& log) {
    std::string line; bool eligible = false, matched = false; int receipts = 0, verdicts = 0;
    while (std::getline(log, line)) {
        if (line.starts_with("[MISSION_VERDICT v1] ")) {
            ++verdicts;
            matched = line.starts_with("[MISSION_VERDICT v1] verdict=PASS ") && wrapper.starts_with(line + " mission=");
        }
        if (line.starts_with("[MISSION_AUDIT v1] ")) {
            ++receipts;
            eligible = line.starts_with("[MISSION_AUDIT v1] engine=WIN ") &&
                line.contains(" errors=0 assisted=false ") && line.ends_with(" eligible=true harness=PENDING fair=PENDING");
        }
        if (line.starts_with("[CONTENT]") || line.starts_with("[SOAK]")) return false;
    }
    return log.eof() && matched && eligible && receipts == 1 && verdicts == 1;
}
static void audit() {
    Proof clean{true, false, false, false, 2, 2};
    CHECK(clean.fair(true) && !clean.fair(false));
    for (Proof p : {Proof{true, false, true, false, 2, 2}, Proof{false, true, false, false, 2, 2},
            Proof{true, true, false, false, 2, 2}, Proof{true, false, false, true, 2, 2},
            Proof{false, false, false, false, 2, 2}, Proof{true, false, false, false, 2, 1}})
        CHECK(!p.fair(true));
    CHECK(Proof{true, false, false, false, 2, 1}.inconsistent());
    const std::string verdict = "[MISSION_VERDICT v1] verdict=PASS passed=2 failed=1";
    const std::string receipt = verdict + "\n[MISSION_AUDIT v1] engine=WIN errors=0 assisted=false eligible=true harness=PENDING fair=PENDING\n";
    const auto summary = verdict + " mission=case";
    std::istringstream ok(receipt), error(receipt), late(receipt + "[CONTENT] data\n"), duplicate(receipt + receipt);
    CHECK(checkRun(summary, ok));
    CHECK(!checkRun("[MISSION_VERDICT v1] verdict=ERROR", error));
    CHECK(!checkRun(summary, late) && !checkRun(summary, duplicate));
}
int main(int argc, char** argv) {
    if (argc == 2) {
        std::ifstream wrapper(argv[1]);
        std::string summary, line, path;
        std::getline(wrapper, summary);
        while (std::getline(wrapper, line))
            if (line.starts_with("log: ")) {
                if (!path.empty()) return 2;
                path = line.substr(5);
            }
        std::ifstream log(path);
        const bool fair = wrapper.eof() && log && checkRun(summary, log);
        std::cout << "fair=" << (fair ? "YES" : "NO") << '\n';
        return fair ? 0 : 1;
    }
    if (argc != 1) return 2;
    parser(); replays(); pursuit(); priorities(); audit();
    std::cout << "PASS parser, avalon01, styk03, hesp05, eaton03, 0303, pursuit, priorities, audit\n";
}

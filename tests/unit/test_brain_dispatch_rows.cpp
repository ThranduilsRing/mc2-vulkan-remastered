// 2237: the rows of tests/fixtures/brain_runtime/manifest.json against the real brain_special_dispatch.cpp and brain_special_apply.cpp:
// which orders a mission script gives, and how many. The game's order functions are the recorders of brain_dispatch_stubs.cpp.
#include "doctest.h"
#ifdef MC2_BRAIN_ROWS   // a selected build (--only test_brain_dispatch_rows): the real dispatcher and the recorders are linked only there
#include "Platform/DataPath.hpp"
#include "brain_special_dispatch.h"
#include "mech_brain_runtime.h"
#include "gameobj.h"
#include "objmgr.h"
#include "techscript_mission.h"
#include "warrior.h"
#include <cstdio>
#include <fstream>
#include <nlohmann/json.hpp>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace brainrows {
struct Order { TacticalOrderCode code; long targetWID; float point[3]; };
extern std::vector<Order> orders;
extern int clearMoves;
extern int priorityWrites;
extern Team* warriorTeam;
extern uint32_t timeMs;
extern int armor;
}  // namespace brainrows

namespace {
using json = nlohmann::json;

// Runs fn with the process stderr redirected into a temporary file and returns what it wrote.
template <class Fn>
std::string captureStderr(Fn fn) {
    std::fflush(stderr);
    std::FILE* sink = std::tmpfile();
    REQUIRE(sink != nullptr);
#ifdef _WIN32
    const int saved = _dup(_fileno(stderr));
    _dup2(_fileno(sink), _fileno(stderr));
#else
    const int saved = dup(fileno(stderr));
    dup2(fileno(sink), fileno(stderr));
#endif
    fn();
    std::fflush(stderr);
#ifdef _WIN32
    _dup2(saved, _fileno(stderr));
    _close(saved);
#else
    dup2(saved, fileno(stderr));
    close(saved);
#endif
    std::string text;
    std::rewind(sink);
    char chunk[256];
    while (const size_t n = std::fread(chunk, 1, sizeof chunk, sink))
        text.append(chunk, n);
    std::fclose(sink);
    return text;
}

struct Target : GameObject {
    Team* side = nullptr;
    Team* getTeam() override { return side; }
    void bind(unsigned id, Team* team) { watchID = id; side = team; setExists(true); }
};
struct Watches : GameObjectManager {
    GameObject* entries[128]{};
    Watches() { watchList = entries; nextWatchID = 128; collisionSystem = nullptr; moverLineOfSightTable = nullptr; }
};
struct Pilot : MechWarrior {
    MechBrainRuntime runtime;
    Pilot() { brainRuntime = &runtime; }
    ~Pilot() { brainRuntime = nullptr; }
};

char s_teamBytes[2];
Team* const s_ownTeam = reinterpret_cast<Team*>(&s_teamBytes[0]);   // never read through: only compared
Team* const s_otherTeam = reinterpret_cast<Team*>(&s_teamBytes[1]);

bool contains(const std::string& text, const json& list, std::vector<std::string>& missing) {
    for (const auto& sub : list)
        if (text.find(sub.get<std::string>()) == std::string::npos) missing.push_back(sub.get<std::string>());
    return missing.empty();
}

struct Row {
    const json& row;
    std::string name;
    std::string path;
    BrainSpecialBody body;
    SpecialIndex index;
    Watches watches;
    Target target;
    GameObjectManager* saved;

    explicit Row(const json& r) : row(r), name(r["name"]),
        path(std::string(MC2_REPO_ROOT) + "/tests/fixtures/brain_runtime/" + r["file"].get<std::string>()) {
        brainrows::orders.clear();
        brainrows::clearMoves = brainrows::priorityWrites = 0;
        brainrows::warriorTeam = s_ownTeam;
        brainrows::timeMs = 0;
        saved = ObjectManager;
        ObjectManager = &watches;
        if (r.value("strict", false)) techScriptMarkStrict(path);
    }
    ~Row() { ObjectManager = saved; }
    bool has(const char* key) const { return row.value(key, false); }
};

void checkReadRow(Row& r, std::string& trace) {
    VarStore vars;   // the game always passes its unit's store: without one a called body's Var.Set is an unknown word
    trace = captureStderr([&] {
        parseBrainSpecialBodyFromPath(r.path.c_str(), r.body, &r.index);
        if (r.body.loaded) executeSpecialBody_TraceOnly(r.body, 1, &vars, &r.index, nullptr);
    });
    CHECK_MESSAGE(r.body.loaded, r.name);
    if (!r.body.loaded) return;
    const auto expect = [&](const char* key, bool actual) { if (r.has(key)) CHECK_MESSAGE(actual, r.name << ": " << key); };
    expect("expected_bodyHasPowerdown", bodyHasPowerdown(r.body));
    expect("expected_bodyHasUnitEject", bodyHasUnitEject(r.body));
    expect("expected_bodyHasCoreGuard", bodyHasCoreGuard(r.body));
    expect("expected_bodyHasCoreMoveTo", bodyHasCoreMoveTo(r.body));
    expect("expected_bodyHasCoreAttack", bodyHasCoreAttack(r.body));
    expect("expected_bodyHasUnitRetreat", bodyHasUnitRetreat(r.body));
    expect("expected_bodyHasEffect", bodyHasEffect(r.body));
}

// The order sink after one body (or all bodies of a sequential row) was applied and committed.
void checkOrders(const Row& r, const json& exp) {
    const int want = exp.value("expected_count", 1);
    REQUIRE_MESSAGE(static_cast<int>(brainrows::orders.size()) == want, r.name);
    if (want == 0) return;
    const std::string code = exp.value("expected_order_code", "NONE");
    const brainrows::Order& first = brainrows::orders[0];
    const std::pair<const char*, TacticalOrderCode> codes[] = {
        {"TACTICAL_ORDER_POWERDOWN", TACTICAL_ORDER_POWERDOWN}, {"TACTICAL_ORDER_EJECT", TACTICAL_ORDER_EJECT},
        {"TACTICAL_ORDER_GUARD", TACTICAL_ORDER_GUARD}, {"TACTICAL_ORDER_MOVETO_POINT", TACTICAL_ORDER_MOVETO_POINT},
        {"TACTICAL_ORDER_ATTACK_OBJECT", TACTICAL_ORDER_ATTACK_OBJECT}, {"TACTICAL_ORDER_WITHDRAW", TACTICAL_ORDER_WITHDRAW}};
    for (const auto& [name, value] : codes)
        if (code == name) CHECK_MESSAGE(first.code == value, r.name);
    if (exp.contains("expected_target_wid")) CHECK_MESSAGE(first.targetWID == exp["expected_target_wid"].get<long>(), r.name);
    if (exp.contains("expected_waypoint"))
        for (int i = 0; i < 3; ++i) CHECK_MESSAGE(first.point[i] == doctest::Approx(exp["expected_waypoint"][i].get<float>()), r.name);
}

void applyOne(Row& r, const json& exp) {
    const std::string role = exp.value("attack_role", "absent");
    const long fakeWid = exp.value("attack_fake_obj_wid", 0L);
    long warriorWid = 1;
    if (role != "absent" && fakeWid > 0) {
        r.target.bind(static_cast<unsigned>(fakeWid), role == "enemy" ? s_otherTeam : s_ownTeam);
        r.watches.entries[fakeWid] = &r.target;
        if (role == "self") warriorWid = fakeWid;
    }
    Pilot pilot;
    const std::string trace = captureStderr([&] {
        executeSpecialBody_Apply(r.body, &pilot, static_cast<int>(warriorWid), nullptr, &r.index, nullptr);
        commitBrainIntents(&pilot, &pilot.runtime);
    });
    checkOrders(r, exp);
    std::vector<std::string> missing;
    CHECK_MESSAGE(contains(trace, exp.value("apply_trace_substrings", json::array()), missing), r.name << ": trace lacks " << (missing.empty() ? "" : missing[0]) << "\n" << trace);
    if (r.name == "clearmoveorders-intent") CHECK(brainrows::clearMoves == 1);
    if (r.name == "settargetpriority-intent") CHECK(brainrows::priorityWrites == 1);
}

// Every body of the file, in order, on one unit; `passes` with the brain clock at the given times. A row with "passes" names
// its own: each sets the clock ("time"), unit variables ("set"), the unit's state ("state") and the armor the fake read gives.
void applySequence(Row& r, const json& exp, const std::vector<uint32_t>& times, std::string& trace, const json& passes) {
    Pilot pilot;
    const size_t count = passes.is_array() && !passes.empty() ? passes.size() : times.size();
    trace = captureStderr([&] {
        for (size_t i = 0; i < count; ++i) {
            if (passes.is_array() && !passes.empty()) {
                const json& p = passes[i];
                brainrows::timeMs = p.value("time", 0u);
                brainrows::armor = p.value("armor", 100);
                if (p.contains("state")) std::snprintf(pilot.runtime.currentState, sizeof pilot.runtime.currentState, "%s", p["state"].get<std::string>().c_str());
                if (p.contains("set"))
                    for (const auto& [key, value] : p["set"].items()) pilot.runtime.varStore.set(key.c_str(), value.get<std::string>().c_str(), VarScope::Unit);
            } else {
                brainrows::timeMs = times[i];
            }
            for (const SpecialIndexEntry& e : r.index) {
                executeSpecialBody_Apply(e.body, &pilot, 1, &pilot.runtime.varStore, &r.index, e.key.c_str());
                if (pilot.runtime.pendingIntentCount > 0) commitBrainIntents(&pilot, &pilot.runtime);
            }
        }
    });
    if (exp.contains("expected_count")) CHECK_MESSAGE(static_cast<int>(brainrows::orders.size()) == exp["expected_count"].get<int>(), r.name);
    if (exp.contains("expected_codes")) {   // the orders in the order they were given
        const std::pair<const char*, TacticalOrderCode> names[] = {
            {"GUARD", TACTICAL_ORDER_GUARD}, {"WITHDRAW", TACTICAL_ORDER_WITHDRAW}, {"EJECT", TACTICAL_ORDER_EJECT}, {"POWERDOWN", TACTICAL_ORDER_POWERDOWN}};
        std::vector<std::string> gave;
        for (const brainrows::Order& o : brainrows::orders)
            for (const auto& [name, code] : names)
                if (o.code == code) gave.emplace_back(name);
        CHECK_MESSAGE(json(gave) == exp["expected_codes"], r.name << ": gave " << json(gave).dump());
    }
}
}  // namespace

TEST_CASE("brain dispatch rows: every manifest row gives the orders it names") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/tests/fixtures/brain_runtime/manifest.json");
    REQUIRE(in.good());
    const json manifest = json::parse(in);
    int ran = 0;
    for (const json& fixture : manifest["fixtures"]) {
        Row r(fixture);
        INFO("row " << r.name);
        if (r.has("partial")) continue;
        ++ran;
        std::string trace;
        checkReadRow(r, trace);
        if (!r.body.loaded) continue;
        const bool fsm = r.has("fsm_sequential"), flow = r.has("flow_sequential");
        const json exp = fixture.value("apply_expectation", json::object());
        std::vector<std::string> missing;
        if (fsm || flow) {
            applySequence(r, exp, flow ? std::vector<uint32_t>{0, 1000, 6000} : std::vector<uint32_t>{0}, trace, fixture.value("passes", json::array()));
            if (fsm) CHECK_MESSAGE(brainrows::orders.size() == 1, r.name << ": the open CoreGuard gives one order");
        }
        CHECK_MESSAGE(contains(trace, fixture.value("expected_trace_substrings", json::array()), missing), r.name << ": trace lacks " << (missing.empty() ? "" : missing[0]) << "\n" << trace);
        if (!fsm && !flow && fixture.contains("apply_expectation")) applyOne(r, exp);
    }
    CHECK(ran >= 40);
}

namespace {
double s_areaHit = 0.0;
bool readAreaHit(const char* word, int, MechWarrior*, double& out) {
    if (std::string(word) != "istriggerareahit") return false;
    out = s_areaHit;
    return true;
}
size_t triggerOf(techscript::Event e) {
    const auto& t = missionTriggers();
    for (size_t i = 0; i < t.size(); ++i)
        if (t[i].event == e) return i;
    FAIL("no trigger of that event in the fixture");
    return 0;
}
std::string runnerFixture(const char* file) { return std::string(MC2_REPO_ROOT) + "/tests/fixtures/brain_runtime/" + file; }
}  // namespace

TEST_CASE("mission runner: MissionSpecials and Trigger events of a strict file") {
    const std::string path = runnerFixture("mc2_01_techscript_runner_strict_specials.fit");
    techScriptMarkStrict(path);
    resetMissionVarStore();
    brainrows::timeMs = 0;
    const uint32_t createdBefore = techscript::missionRunnersCreated();
    std::string trace;
    const std::string loadText = captureStderr([&] { cacheMissionSpecialBodyFromPath(path.c_str()); });
    REQUIRE(techscript::missionRunnerActive());
    CHECK(techscript::missionRunnersCreated() == createdBefore + 1);

    SUBCASE("a refused event gives a message and the rest of the file loads") {
        bool named = false;
        for (const std::string& m : techScriptMessages()) named = named || (m.find("OnMoraleBreak") != std::string::npos && m.find("not available") != std::string::npos);
        CHECK_MESSAGE(named, loadText);
        CHECK(missionTriggers().size() == 2);
    }

    SUBCASE("a MissionSpecial runs with no unit: WAIT, then the line") {
        trace = captureStderr([] { techscript::missionRunnerStep(); });
        CHECK(g_missionVarStore.get("runner_done") == nullptr);
        brainrows::timeMs = 6000;
        trace = captureStderr([] { techscript::missionRunnerStep(); });
        REQUIRE(g_missionVarStore.get("runner_done") != nullptr);
        CHECK(std::string(g_missionVarStore.get("runner_done")) == "1");
    }

    SUBCASE("a unit hit twice in one step starts the Special once, with the first attacker") {
        const size_t trig = triggerOf(techscript::Event::OnUnitDamaged);
        const int bit = techscript::alarmEventBit(PILOT_ALARM_HIT_BY_WEAPONFIRE);
        Pilot other, pilot;
        other.setIndex(3);
        pilot.setIndex(4);
        brainStoreEvent(&other.runtime, bit, 7);
        brainStoreEvent(&pilot.runtime, bit, 9);
        brainStoreEvent(&pilot.runtime, bit, 5);
        trace = captureStderr([&] {
            techscript::deliverUnitEvents(&other, &other.runtime, 1);
            techscript::deliverUnitEvents(&pilot, &pilot.runtime, 2);
        });
        CHECK(techscript::triggerStarts(trig) == 1);
        CHECK(trace.find("key=event.target value=5") != std::string::npos);
        CHECK(pilot.runtime.pendingEventMask == 0);
    }

    SUBCASE("an alarm to a unit without a runtime stores nothing") {
        brainStoreEvent(nullptr, techscript::alarmEventBit(PILOT_ALARM_HIT_BY_WEAPONFIRE), 1);
        Pilot pilot;
        pilot.setIndex(4);
        MechBrainRuntime* none = nullptr;
        CHECK_FALSE(techscript::deliverUnitEvents(&pilot, none, 2));
        CHECK(techscript::triggerStarts(triggerOf(techscript::Event::OnUnitDamaged)) == 0);
    }

    SUBCASE("OnAreaEntered starts on the false-to-true change: hit, left, hit is two starts") {
        const size_t trig = triggerOf(techscript::Event::OnAreaEntered);
        techscript::setReadHook(readAreaHit);
        for (const double hit : {1.0, 0.0, 1.0}) {
            s_areaHit = hit;
            trace = captureStderr([] { techscript::missionRunnerStep(); });
        }
        techscript::setReadHook(nullptr);
        CHECK(techscript::triggerStarts(trig) == 2);
    }
    resetMissionSpecialCache();
    brainrows::timeMs = 0;
}

TEST_CASE("mission runner: a file that is not strict makes none") {
    const uint32_t createdBefore = techscript::missionRunnersCreated();
    cacheMissionSpecialBodyFromPath(runnerFixture("mc2_01_flow_wait_specials.fit").c_str());
    CHECK_FALSE(techscript::missionRunnerActive());
    CHECK(techscript::missionRunnersCreated() == createdBefore);
    resetMissionSpecialCache();
}
#endif  // MC2_BRAIN_ROWS

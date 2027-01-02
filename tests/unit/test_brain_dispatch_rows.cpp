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
double s_objective = 0.0;
struct ReadCall { std::string word; int arg; MechWarrior* unit; };
std::vector<ReadCall> s_reads;
// The reads the runner polls, as the tests set them; every call is kept.
bool readAreaHit(const char* word, int arg, MechWarrior* unit, double& out) {
    const std::string w = word;
    s_reads.push_back({w, arg, unit});
    if (w == "areaoccupied") out = s_areaHit;
    else if (w == "checkobjectivestatus") out = s_objective;
    else if (w == "getarmorpts") out = 10.0;
    else if (w == "getmaxarmor") out = 100.0;
    else return false;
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
        CHECK(std::string(g_missionVarStore.get("runner_done")) == "0");   // an unset key reads "0"
        brainrows::timeMs = 6000;
        trace = captureStderr([] { techscript::missionRunnerStep(); });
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
    cacheMissionSpecialBodyFromPath(runnerFixture("mc2_01_flow_wait_specials.fit").c_str());
    CHECK_FALSE(techscript::missionRunnerActive());
    resetMissionSpecialCache();
}
namespace {
// The review fixture loaded as the mission's Specials, with a unit seated at warrior index 4.
struct ReviewRunner {
    std::string path = runnerFixture("mc2_01_techscript_runner_review_specials.fit");
    ReviewRunner() {
        techScriptMarkStrict(path);
        resetMissionVarStore();
        brainrows::timeMs = 0;
        s_reads.clear();
        captureStderr([&] { cacheMissionSpecialBodyFromPath(path.c_str()); });
        REQUIRE(techscript::missionRunnerActive());
    }
    ~ReviewRunner() {
        techscript::setReadHook(nullptr);
        resetMissionSpecialCache();
        brainrows::timeMs = 0;
    }
};
struct Seated {
    MechWarrior* was;
    int index;
    Seated(Pilot& p, int i) : was(MechWarrior::warriorList[i]), index(i) { p.setIndex(i); MechWarrior::warriorList[i] = &p; }
    ~Seated() { MechWarrior::warriorList[index] = was; }
};
size_t occurrences(const std::string& t, const std::string& w) { size_t n = 0; for (size_t at = t.find(w); at != std::string::npos; at = t.find(w, at + w.size())) ++n; return n; }
}  // namespace

TEST_CASE("mission runner: the cases of its review") {
    ReviewRunner run;
    using techscript::Event;
    std::string trace;

    SUBCASE("a MissionSpecial keeps both its bodies; the area target is the area, not the trigger's place") {
        techscript::setReadHook(readAreaHit);
        s_areaHit = 1.0;
        trace = captureStderr([] { techscript::missionRunnerStep(); });
        CHECK(std::string(g_missionVarStore.get("rv_first")) == "1");
        CHECK(std::string(g_missionVarStore.get("rv_second")) == "1");
        CHECK(trace.find("event=OnAreaEntered run=rv.show owner=0 target=5") != std::string::npos);
        CHECK(trace.find("key=event.target value=5") != std::string::npos);
        CHECK(triggerOf(Event::OnAreaEntered) != 5);
    }

    SUBCASE("consecutive objective changes both fire") {
        techscript::setReadHook(readAreaHit);
        for (const double status : {0.0, 1.0, 0.0, 0.0}) { s_objective = status; captureStderr([] { techscript::missionRunnerStep(); }); }
        CHECK(techscript::triggerStarts(triggerOf(Event::OnObjectiveChanged)) == 2);   // 0 to 1 and 1 to 0, not the unchanged step
    }

    SUBCASE("area reentry uses real trigger state") {
        auto areas = std::make_unique<TriggerAreaManager>();
        TriggerAreaManager* const saved = Mover::triggerAreaMgr;
        Mover::triggerAreaMgr = areas.get();
        areas->triggerAreas[5].type = static_cast<char>(TRIGGER_AREA_MOVER);
        for (const bool inside : {true, false, true}) {   // markHit is what setHit does for a mover in the area
            if (inside) areas->markHit(5);
            captureStderr([] { techscript::missionRunnerStep(); });
        }
        CHECK(areas->isHit(5));   // the latch the old scripts read stays set
        Mover::triggerAreaMgr = saved;
        CHECK(techscript::triggerStarts(triggerOf(Event::OnAreaEntered)) == 2);
    }

    SUBCASE("a removed and reused area handle starts a new history") {
        auto areas = std::make_unique<TriggerAreaManager>();
        TriggerAreaManager* const saved = Mover::triggerAreaMgr;
        Mover::triggerAreaMgr = areas.get();
        for (int i = 1; i < 5; ++i) areas->triggerAreas[i].type = static_cast<char>(TRIGGER_AREA_MOVER);   // so the next add gives handle 5
        const auto step = [&] { trace += captureStderr([] { techscript::missionRunnerStep(); }); };
        const auto remake = [&](long at, bool occupied) {   // the script removes the area and makes one with the same handle
            areas->markHit(5);
            areas->remove(5);
            REQUIRE(areas->add(at, at, at + 1, at + 1, static_cast<long>(TRIGGER_AREA_MOVER), 0) == 5);
            if (occupied) areas->markHit(5);
            step();
            return techscript::triggerStarts(triggerOf(Event::OnAreaEntered));
        };
        REQUIRE(areas->add(0, 0, 1, 1, static_cast<long>(TRIGGER_AREA_MOVER), 0) == 5);
        areas->markHit(5);
        step();
        CHECK(techscript::triggerStarts(triggerOf(Event::OnAreaEntered)) == 1);
        CHECK(remake(10, false) == 1);   // nobody is in the new area
        CHECK(remake(20, true) == 2);    // a unit that stood in the old area and now stands in the new one entered it
        Mover::triggerAreaMgr = saved;
    }

    SUBCASE("low armor polls the selected unit") {
        Pilot pilot;
        Seated seat(pilot, 4);
        techscript::setReadHook(readAreaHit);
        trace = captureStderr([] { techscript::missionRunnerStep(); });
        int armorReads = 0;   // getarmorpts and getmaxarmor, each for the selected unit
        for (const ReadCall& c : s_reads)
            if (c.word == "getarmorpts" || c.word == "getmaxarmor") { ++armorReads; CHECK(c.arg == -1); CHECK(c.unit == &pilot); }
        CHECK(armorReads >= 2);
        CHECK(techscript::triggerStarts(triggerOf(Event::OnLowArmor)) == 1);
    }

    SUBCASE("destroyed owners deliver death once") {
        techscript::unitKilledNote(3, 77);
        techscript::unitKilledNote(3, 88);   // the same death recorded by a second path
        techscript::unitKilledNote(5, 99);   // another unit: the trigger is for Warrior3
        trace = captureStderr([] { techscript::missionRunnerStep(); });
        CHECK(trace.find("event=OnUnitKilled run=rv.show owner=3 target=77") != std::string::npos);
        CHECK(techscript::triggerStarts(triggerOf(Event::OnUnitKilled)) == 1);
        techscript::unitKilledNote(3, 66);
        trace = captureStderr([] { techscript::missionRunnerStep(); });
        CHECK(techscript::triggerStarts(triggerOf(Event::OnUnitKilled)) == 1);
    }

    SUBCASE("state transitions finish event instances, and every one publishes its entry") {
        const struct { PilotAlarmType alarm; const char* line; } transitions[] = {
            {PILOT_ALARM_PLAYER_ORDER, "[BRAIN_FSM_SETSTATE] "},
            {PILOT_ALARM_NO_MOVEPATH, "[BRAIN_FSM_SETSTATEPREV]"},
            {PILOT_ALARM_DEATH_OF_MATE, "[BRAIN_FSM_SETSTATEIF] var=ready cur=1 want=1 match=1"}};
        for (const auto& tr : transitions) {
            INFO("alarm " << tr.alarm);
            Pilot pilot;
            Seated seat(pilot, 4);
            brainStoreEvent(&pilot.runtime, techscript::alarmEventBit(tr.alarm), 1);
            trace = captureStderr([&] { techscript::deliverUnitEvents(&pilot, &pilot.runtime, 2); });
            CHECK(trace.find(tr.line) != std::string::npos);
            const uint8_t entry = static_cast<uint8_t>(1u << techscript::unitEventBit(Event::OnBrainStateEnter));
            CHECK((pilot.runtime.pendingEventMask & entry) != 0);   // the transition published its entry
            // Nothing new happened: the handler that made the transition must not run again.
            trace = captureStderr([&] { techscript::deliverUnitEvents(&pilot, &pilot.runtime, 2); });
            CHECK(trace.find(tr.line) == std::string::npos);
        }
    }

    SUBCASE("patrol fired marks belong to the instance") {
        Pilot pilot;
        Seated seat(pilot, 4);
        const SpecialIndexEntry* patrol = specialIndexFind(missionSpecialIndex(), "rv.patrol");
        REQUIRE(patrol != nullptr);
        MechBrainRuntime first, second;
        const auto run_in = [&](MechBrainRuntime& flow) {
            pilot.runtime.patrolActive = false;   // the patrol of the last run is over
            bool finished = false;
            return captureStderr([&] {
                executeSpecialBody_Apply(patrol->body, &pilot, 2, &flow.varStore, &missionSpecialIndex(), "rv.patrol", &flow, &finished);
            });
        };
        const std::string a = run_in(first), b = run_in(second), again = run_in(first);
        CHECK(occurrences(a, "[BRAIN_PATROL_START]") == 1);
        CHECK(occurrences(b, "[BRAIN_PATROL_START]") == 1);      // another instance starts its own patrol
        CHECK(occurrences(again, "[BRAIN_PATROL_START]") == 0);  // the first one already did
    }

    SUBCASE("unit events follow source alarm order") {   // stored with the alarm codes the alarms carry
        Pilot pilot;
        Seated seat(pilot, 4);
        brainStoreEvent(&pilot.runtime, techscript::alarmEventBit(PILOT_ALARM_HIT_BY_WEAPONFIRE), 2, PILOT_ALARM_HIT_BY_WEAPONFIRE);
        brainStoreEvent(&pilot.runtime, techscript::alarmEventBit(PILOT_ALARM_TARGET_OF_WEAPONFIRE), 1, PILOT_ALARM_TARGET_OF_WEAPONFIRE);
        trace = captureStderr([&] { techscript::deliverUnitEvents(&pilot, &pilot.runtime, 2); });
        const size_t contact = trace.find("event=OnContact"), damaged = trace.find("event=OnUnitDamaged");
        REQUIRE(contact != std::string::npos);
        REQUIRE(damaged != std::string::npos);
        CHECK(contact < damaged);   // target of weapon fire is alarm 0, a hit alarm 1
    }

    SUBCASE("a new mover runs at the place of its own alarm, after a player order") {
        const auto store = [](Pilot& p, long alarm, int32_t id) {
            brainStoreEvent(&p.runtime, techscript::alarmEventBit(alarm), id, static_cast<int32_t>(alarm));
        };
        Pilot pilot;
        Seated seat(pilot, 4);
        store(pilot, PILOT_ALARM_NEW_MOVER, 5);
        store(pilot, PILOT_ALARM_PLAYER_ORDER, 6);
        trace = captureStderr([&] { techscript::deliverUnitEvents(&pilot, &pilot.runtime, 2); });
        size_t contact = trace.find("event=OnContact"), order = trace.find("event=OnPlayerOrder");
        REQUIRE(contact != std::string::npos);
        REQUIRE(order != std::string::npos);
        CHECK(order < contact);   // the player order is alarm 14, a new mover alarm 18

        // Both sources of contact together: it runs once, where the lower alarm puts it.
        store(pilot, PILOT_ALARM_NEW_MOVER, 5);
        store(pilot, PILOT_ALARM_TARGET_OF_WEAPONFIRE, 7);
        store(pilot, PILOT_ALARM_PLAYER_ORDER, 6);
        trace = captureStderr([&] { techscript::deliverUnitEvents(&pilot, &pilot.runtime, 2); });
        contact = trace.find("event=OnContact");
        order = trace.find("event=OnPlayerOrder");
        REQUIRE(contact != std::string::npos);
        REQUIRE(order != std::string::npos);
        CHECK(contact < order);
        CHECK(occurrences(trace, "event=OnContact") == 1);
    }
}

namespace {
int s_destructiveReads = 0;
// An area read that clears what it reads, as the occupancy flag does.
bool readAreaOnce(const char* word, int, MechWarrior*, double& out) {
    if (std::string_view(word) != "areaoccupied") return false;
    out = s_destructiveReads++ == 0 ? 1.0 : 0.0;
    return true;
}
}  // namespace

TEST_CASE("mission runner: the second round of its review") {
    const std::string path = runnerFixture("mc2_01_techscript_runner_round2_specials.fit");
    techScriptMarkStrict(path);
    resetMissionVarStore();
    brainrows::timeMs = 0;

    SUBCASE("the units' body is never a handler, a helper of one, or a Trigger's typo") {   // helpers are found on the resolved index, as execution finds them
        const struct { const char* file; const char* body; } rows[] = {
            {"mc2_01_techscript_runner_review_specials.fit", "rv_entry"},     // not rv.show, the handler that comes first in the file
            {"mc2_01_techscript_runner_strict_specials.fit", ""},             // a MissionSpecial and handlers only: the units get no body
            {"mc2_01_techscript_runner_round2_specials.fit", "r2_entry"},     // the first Special's Trigger has a typo: still a handler
            {"mc2_01_techscript_runner_helper_specials.fit", "hp_entry_body"},   // the helper first in the file is only called by a handler
            {"mc2_01_techscript_runner_norun_specials.fit", "nr_alias_body"},    // a Trigger without run makes no handler of an alias-only Special
            {"mc2_01_techscript_runner_case_specials.fit", "cs_entry_body"},     // helpers called by another case of the key, and by an alias
            {"mc2_01_techscript_runner_callalias_specials.fit", "ca_entry_body"},   // the call is spelled by an alias of TechSpecial.Call
            {"mc2_01_techscript_runner_shadow_specials.fit", "sh_main_body"},    // the alias of the entry is called, but an exact key wins
            {"mc2_01_techscript_runner_inherit_specials.fit", "ih_entry_body"},  // the handler inherits the call of its parent
            {"mc2_01_techscript_runner_parent_specials.fit", "pa_entry_body"},   // the parent whose body a handler inherits is first in the file
            {"mc2_01_techscript_runner_chain_specials.fit", "ch_entry_body"},    // the same through an empty middle link
            {"mc2_01_techscript_runner_override_specials.fit", "ov_base_body"},  // a handler with a Body of its own takes nothing from its parent
            {"mc2_01_techscript_runner_declared_specials.fit", "dc_main_body"},  // an inherited parent that is the declared entry stays the body
            {"mc2_01_techscript_runner_mainhelper_specials.fit", "m_main_body"},   // a handler-only helper that has scenario_main in its key is not the declared entry
            {"mc2_01_techscript_runner_rootmain_specials.fit", "rm_guard_body"},   // the MissionSpecial is the declared entry: its scenario_main-named helper is not
            {"global_handler/mc2_01_specials.fit", "gh_entry_body"}};            // the handler calls a global Special that calls the helper
        for (const auto& row : rows) {
            INFO(row.file);
            const std::string file = runnerFixture(row.file);
            techScriptMarkStrict(file);
            BrainSpecialBody body;
            SpecialIndex index;
            captureStderr([&] { parseBrainSpecialBodyFromPath(file.c_str(), body, &index); });
            CHECK(body.verbs.empty() == !*row.body);   // no marker: the runner owns every Special, the units get no body
            if (*row.body && !body.verbs.empty()) CHECK(body.verbs[0].find(row.body) != std::string::npos);
        }
    }

    SUBCASE("a save load leaves no Specials or runner of the mission before it") {
        for (const bool techBrain : {false, true}) {   // a policy without Specials, and a saved mission that has no file
            captureStderr([&] { cacheMissionSpecialBodyFromPath(path.c_str()); });
            REQUIRE(techscript::missionRunnerActive());
            captureStderr([&] { reloadMissionSpecialsForLoad(techBrain, "no_such_mission"); });
            CHECK_FALSE(techscript::missionRunnerActive());
        }
    }

    SUBCASE("two area triggers on one area both fire") {
        captureStderr([&] { cacheMissionSpecialBodyFromPath(path.c_str()); });
        REQUIRE(techscript::missionRunnerActive());
        s_destructiveReads = 0;
        techscript::setReadHook(readAreaOnce);
        captureStderr([] { techscript::missionRunnerStep(); });
        techscript::setReadHook(nullptr);
        REQUIRE(missionTriggers().size() == 2);   // the refused Trigger is dropped
        CHECK((techscript::triggerStarts(0) == 1 && techscript::triggerStarts(1) == 1));
        CHECK(s_destructiveReads == 1);   // the area was read once for the step
    }
    resetMissionSpecialCache();
    brainrows::timeMs = 0;
}

namespace {
struct Loaded {
    BrainSpecialBody body;
    SpecialIndex index;
    explicit Loaded(const char* file) {
        const std::string path = runnerFixture(file);
        captureStderr([&] { parseBrainSpecialBodyFromPath(path.c_str(), body, &index); });
    }
};
// One step of a body on a unit, the way the brain step runs it; returns whether the run finished.
bool stepBody(Pilot& pilot, const Loaded& l, uint32_t timeMs) {
    brainrows::timeMs = timeMs;
    bool finished = false;
    captureStderr([&] {
        executeSpecialBody_Apply(l.body, &pilot, 1, &pilot.runtime.varStore, &l.index, "", nullptr, &finished);
        commitBrainIntents(&pilot, &pilot.runtime);
    });
    return finished;
}
}  // namespace

TEST_CASE("called Specials give their orders through the caller's marks") {
    brainrows::orders.clear();
    brainrows::timeMs = 0;

    SUBCASE("a WAIT in a called body keeps the run unfinished; the caller's own lines go on") {
        Loaded l("mc2_01_callee_wait_specials.fit");
        REQUIRE(l.body.loaded);
        Pilot pilot;
        CHECK_FALSE(stepBody(pilot, l, 0));
        REQUIRE(brainrows::orders.size() == 1);   // the caller's POWERDOWN; the GUARD waits
        CHECK(brainrows::orders[0].code == TACTICAL_ORDER_POWERDOWN);
        CHECK_FALSE(stepBody(pilot, l, 1000));
        CHECK(brainrows::orders.size() == 1);
        CHECK(stepBody(pilot, l, 6000));
        REQUIRE(brainrows::orders.size() == 2);
        CHECK(brainrows::orders[1].code == TACTICAL_ORDER_GUARD);
        CHECK(stepBody(pilot, l, 7000));
        CHECK(brainrows::orders.size() == 2);   // nothing is given again
    }

    SUBCASE("a save of a body without calls: its root marks give no order again") {
        Loaded l("mc2_01_flow_wait_specials.fit");   // Var.Set, WAIT 5, OPORD.CoreGuard, STOP
        REQUIRE(l.body.loaded);
        Pilot pilot;
        pilot.runtime.waitStates[0] = {};   // the marks a save of the plain-line scheme holds: the WAIT open, the GUARD given
        pilot.runtime.waitStates[0].verbIndex = 1;
        pilot.runtime.waitStates[0].armed = pilot.runtime.waitStates[0].satisfied = 1;
        pilot.runtime.waitStateCount = 1;
        pilot.runtime.flowFiredIdx[0] = 2;
        pilot.runtime.flowFiredCount = 1;
        CHECK(stepBody(pilot, l, 0));
        CHECK(brainrows::orders.empty());
    }

    SUBCASE("a Special called from a skipped and a running line gives its order once") {
        Loaded l("mc2_01_skipped_call_specials.fit");
        REQUIRE(l.body.loaded);
        Pilot pilot;
        CHECK(stepBody(pilot, l, 0));
        CHECK(stepBody(pilot, l, 1000));
        CHECK(stepBody(pilot, l, 2000));
        REQUIRE(brainrows::orders.size() == 1);
        CHECK(brainrows::orders[0].code == TACTICAL_ORDER_GUARD);
    }

    SUBCASE("a Special whose Call line the run does not reach keeps its marks") {
        Loaded l("mc2_01_unreached_call_specials.fit");
        REQUIRE(l.body.loaded);
        Pilot pilot;
        pilot.runtime.varStore.set("hold", "0", VarScope::Unit);
        stepBody(pilot, l, 0);
        REQUIRE(brainrows::orders.size() == 1);
        pilot.runtime.varStore.set("hold", "1", VarScope::Unit);   // the STOP ends the run before the open Call line
        stepBody(pilot, l, 1000);
        pilot.runtime.varStore.set("hold", "0", VarScope::Unit);
        stepBody(pilot, l, 2000);
        CHECK(brainrows::orders.size() == 1);
    }

    SUBCASE("a Call line held by a closed WAIT_UNTIL keeps the marks of its Special") {
        Loaded l("mc2_01_held_call_specials.fit");
        REQUIRE(l.body.loaded);
        Pilot pilot;
        const auto vars = [&](const char* c, const char* b, const char* go) {
            pilot.runtime.varStore.set("c", c, VarScope::Unit);
            pilot.runtime.varStore.set("b", b, VarScope::Unit);
            pilot.runtime.varStore.set("go", go, VarScope::Unit);
        };
        vars("1", "0", "0");
        stepBody(pilot, l, 0);
        REQUIRE(brainrows::orders.size() == 1);
        vars("0", "1", "0");   // the first Call line is skipped, the second is held
        stepBody(pilot, l, 1000);
        vars("0", "1", "1");
        stepBody(pilot, l, 2000);
        CHECK(brainrows::orders.size() == 1);
    }

    SUBCASE("a script write to the unit's Special binding is refused") {
        const std::string path = runnerFixture("mc2_01_unit_bound_specials.fit");
        techScriptMarkStrict(path);
        captureStderr([&] { cacheMissionSpecialBodyFromPath(path.c_str()); });
        Pilot pilot;
        REQUIRE(bindUnitToSpecial(&pilot.runtime, "ub.guard"));
        const VarEntry* bound = pilot.runtime.varStore.find(kSpecialBindingVar, VarScope::Unit);
        REQUIRE(bound);
        const std::string before = bound->value;
        captureStderr([&] { handleVarSet(kSpecialBindingVar, "0", static_cast<uint8_t>(VarScope::Unit), &pilot.runtime.varStore, 1); });
        bound = pilot.runtime.varStore.find(kSpecialBindingVar, VarScope::Unit);
        REQUIRE(bound);
        CHECK(before == bound->value);
        const BrainSpecialBody held = pilot.runtime.specialBody;
        applyCachedSpecialBodyToRuntime(&pilot.runtime);
        CHECK(pilot.runtime.specialBody.loaded == held.loaded);
        CHECK(pilot.runtime.specialBody.lines == held.lines);
        resetMissionSpecialCache();
    }

    SUBCASE("units bound to two Specials run their own and nothing else") {
        const std::string path = runnerFixture("mc2_01_unit_bound_specials.fit");
        techScriptMarkStrict(path);
        captureStderr([&] { cacheMissionSpecialBodyFromPath(path.c_str()); });
        Pilot guard, down, unbound, wrong;
        CHECK(bindUnitToSpecial(&guard.runtime, "ub.guard"));
        CHECK(bindUnitToSpecial(&down.runtime, "ub.powerdown"));
        applyCachedSpecialBodyToRuntime(&unbound.runtime);
        const size_t messages = techScriptMessages().size();
        captureStderr([&] { CHECK_FALSE(bindUnitToSpecial(&wrong.runtime, "ub.mission")); });   // not a UnitBrainSpecial
        CHECK(techScriptMessages().size() > messages);
        const auto run = [&](Pilot& p) {
            brainrows::orders.clear();
            captureStderr([&] {
                executeSpecialBody_Apply(p.runtime.specialBody, &p, 1, &p.runtime.varStore, &p.runtime.specialIndex, "");
                commitBrainIntents(&p, &p.runtime);
            });
            return brainrows::orders.size();
        };
        CHECK(run(guard) == 1);
        CHECK(brainrows::orders[0].code == TACTICAL_ORDER_GUARD);
        CHECK(run(down) == 1);
        CHECK(brainrows::orders[0].code == TACTICAL_ORDER_POWERDOWN);
        CHECK(run(unbound) == 0);
        CHECK(run(wrong) == 0);
        // a load gives the same unit the same Special again, whatever body it held
        down.runtime.specialBody = guard.runtime.specialBody;
        applyCachedSpecialBodyToRuntime(&down.runtime);
        CHECK(run(down) == 1);
        CHECK(brainrows::orders[0].code == TACTICAL_ORDER_POWERDOWN);
        resetMissionSpecialCache();
    }
}
#endif  // MC2_BRAIN_ROWS

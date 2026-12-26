#include "doctest.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "objmgr_watch_policy.h"
#include "mc2format.h"
#include "dobjclass.h"
#include "mp_watch_hook.h"

#include <cstdint>
#include <vector>

namespace {
namespace wp = mc2watch;

static constexpr long MAXOBJ = 7;

TEST_CASE("objmgr_contract_harness/assign_at_max_succeeds") {

    CHECK((wp::canAssignWatchId((unsigned long)MAXOBJ, MAXOBJ) == true));
    CHECK((wp::canAssignWatchId((unsigned long)MAXOBJ + 1, MAXOBJ) == false));

    std::vector<int> watchList(MAXOBJ + 1, 0);
    unsigned long next = 1;
    int assigned = 0;
    while (wp::canAssignWatchId(next, MAXOBJ)) {
        watchList[next] = (int)next;
        ++next; ++assigned;
    }
    CHECK((next == (unsigned long)MAXOBJ + 1));
    CHECK((assigned == MAXOBJ));
    return;
}

TEST_CASE("objmgr_contract_harness/assign_beyond_max_fails_safely") {

    CHECK((wp::canAssignWatchId((unsigned long)MAXOBJ + 1, MAXOBJ) == false));
    CHECK((wp::canAssignWatchId(1000000ul, MAXOBJ) == false));
    return;
}

TEST_CASE("objmgr_contract_harness/resolve_rejects_invalid_ids") {
    const unsigned long next = 5;
    CHECK((wp::isResolvableWatchId(0, next) == false));
    CHECK((wp::isResolvableWatchId(next, next) == false));
    CHECK((wp::isResolvableWatchId(next + 1, next) == false));
    CHECK((wp::isResolvableWatchId(1000000ul, next) == false));
    CHECK((wp::isResolvableWatchId((unsigned long)-1, next) == false));
    return;
}

TEST_CASE("objmgr_contract_harness/resolve_accepts_live_ids") {
    const unsigned long next = 5;
    for (unsigned long id = 1; id < next; ++id)
        CHECK((wp::isResolvableWatchId(id, next) == true));
    return;
}

TEST_CASE("objmgr_contract_harness/save_loop_limit_never_exceeds_capacity") {

    for (unsigned long next = 0; next <= (unsigned long)MAXOBJ + 4; ++next) {
        long hi = wp::clampSaveLoopLimit(next, MAXOBJ);
        CHECK((hi <= MAXOBJ));
        long expect = ((long)next < MAXOBJ) ? (long)next : MAXOBJ;
        CHECK((hi == expect));
    }
    return;
}

TEST_CASE("objmgr_contract_harness/copyfrom_clamps_corrupt_next") {
    const long cap = MAXOBJ + 1;
    CHECK((wp::clampSavedNextWatchId(-1, MAXOBJ) == 1ul));
    CHECK((wp::clampSavedNextWatchId(-99999, MAXOBJ) == 1ul));
    CHECK((wp::clampSavedNextWatchId(cap + 1, MAXOBJ) == (unsigned long)cap));
    CHECK((wp::clampSavedNextWatchId(0x7fffffff, MAXOBJ) == (unsigned long)cap));

    CHECK((wp::clampSavedNextWatchId(0, MAXOBJ) == 0ul));
    CHECK((wp::clampSavedNextWatchId(3, MAXOBJ) == 3ul));
    CHECK((wp::clampSavedNextWatchId(cap, MAXOBJ) == (unsigned long)cap));
    return;
}

TEST_CASE("objmgr_contract_harness/load_rejects_out_of_range_index") {
    CHECK((wp::isValidWatchSaveIndex(-1, MAXOBJ) == false));
    CHECK((wp::isValidWatchSaveIndex((int32_t)(MAXOBJ + 1), MAXOBJ) == false));
    CHECK((wp::isValidWatchSaveIndex(INT32_MAX, MAXOBJ) == false));
    CHECK((wp::isValidWatchSaveIndex(INT32_MIN, MAXOBJ) == false));
    return;
}

TEST_CASE("objmgr_contract_harness/load_allows_boundary_and_valid_index") {
    CHECK((wp::isValidWatchSaveIndex(0, MAXOBJ) == true));
    CHECK((wp::isValidWatchSaveIndex((int32_t)MAXOBJ, MAXOBJ) == true));
    CHECK((wp::isValidWatchSaveIndex(3, MAXOBJ) == true));
    return;
}

TEST_CASE("objmgr_contract_harness/load_restore_never_derefs_oob") {

    std::vector<int> objList(MAXOBJ + 1);
    for (long i = 0; i <= MAXOBJ; ++i) objList[i] = 0x1000 + (int)i;
    const int32_t watchSave[] = { -1, 0, (int32_t)MAXOBJ, (int32_t)(MAXOBJ + 1),
                                  INT32_MAX, INT32_MIN, 3 };
    std::vector<int> watchList(sizeof(watchSave) / sizeof(watchSave[0]), -777);
    for (size_t j = 0; j < watchList.size(); ++j) {
        const int32_t idx = watchSave[j];
        if (!wp::isValidWatchSaveIndex(idx, MAXOBJ)) {
            watchList[j] = 0;
            continue;
        }
        watchList[j] = objList[idx];
    }

    CHECK((watchList[0] == 0));
    CHECK((watchList[3] == 0));
    CHECK((watchList[4] == 0));
    CHECK((watchList[5] == 0));
    CHECK((watchList[1] == objList[0]));
    CHECK((watchList[2] == objList[MAXOBJ]));
    CHECK((watchList[6] == objList[3]));
    return;
}

TEST_CASE("objmgr_contract_harness/demo_intentional_fail" * doctest::should_fail()) {
    CHECK((wp::isValidWatchSaveIndex((int32_t)(MAXOBJ + 1), MAXOBJ) == true));
    return;
}

}  // namespace

// 242: the real GameObjectManager::setWatchID and assignAllWatchIDs (code/objmgr.cpp, cut out by CMakeLists.txt) on a stand-in manager.
namespace watch_slice {
namespace mc2_diag {
inline bool tagEnabled(const char*) { return false; }
inline void writeEvent(const char*, int, int, const char*) {}
}
struct GameObject {
    unsigned long watchID = 0;
    ObjectClass cls = BUILDING;
    long teamId = 0;
    bool salvaged = false;
    GameObject* group = nullptr;
    ObjectClass getObjectClass() { return cls; }
    GameObject* getGroup() { return group; }
    void remove(GameObject*) {}
    void tradeRefresh() {}
    void setTeamId(long, bool) {}
    void setCommanderId(long) {}
};
using GameObjectPtr = GameObject*;
using MoverPtr = GameObject*;
struct BattleMech : GameObject { bool killed = false, lost = false; };
inline constexpr int MOVERLIST_TRADE = 2;
struct Team {
    inline static Team* teams[8]{};
    void addToRoster(MoverPtr) {}
};
struct GameObjectManager {
    std::vector<GameObject> store;   // every object: buildings, turrets, gates, terrain objects (trees among them)
    std::vector<GameObjectPtr> buildings, turrets, gates, terrainObjects, watchListStore;
    long numBuildings = 0, numTurrets = 0, numGates = 0, numTerrainObjects = 0, maxObjects = 0;
    unsigned long nextWatchID = 1;
    GameObjectPtr* watchList = nullptr;
    long getMaxObjects() { return maxObjects; }
    void setWatchID(GameObjectPtr obj);
    long assignAllWatchIDs(bool assign = true);
    void tradeMover(MoverPtr mover, long newTeamID, long newCommanderID);
    void modifyMoverLists(MoverPtr, int) {}
    // 3 units (numbered at loading), 3 buildings, 1 turret, 1 gate, and among the terrain objects 2 trees and 1 prop.
    GameObjectManager() : store(11) {
        for (int i = 0; i < 3; ++i) store[i].cls = BATTLEMECH;
        store[6].cls = TURRET; store[7].cls = GATE; store[8].cls = TREE; store[9].cls = TERRAINOBJECT; store[10].cls = TREE;
        for (int i = 3; i < 6; ++i) buildings.push_back(&store[i]);
        turrets.push_back(&store[6]);
        gates.push_back(&store[7]);
        for (int i = 8; i < 11; ++i) terrainObjects.push_back(&store[i]);
        numBuildings = 3; numTurrets = 1; numGates = 1; numTerrainObjects = 3;
        maxObjects = 40;
        watchListStore.assign(maxObjects + 1, nullptr);
        watchList = watchListStore.data();
        for (int i = 0; i < 3; ++i) setWatchID(&store[i]);
    }
    std::vector<unsigned long> ids() const { std::vector<unsigned long> v; for (const auto& o : store) v.push_back(o.watchID); return v; }
};
#include "objmgr_watch_assign.inc"
#include "objmgr_trade.inc"
}  // namespace watch_slice

namespace {
TEST_CASE("objmgr_contract_harness/mouse_between_does_not_change_numbers_after_assign_all") {
    using watch_slice::GameObjectManager;
    GameObjectManager c, d;
    CHECK((c.assignAllWatchIDs(false) == 41 - 4 - 6));   // counting assigns nothing: 6 objects would take a number
    CHECK((c.nextWatchID == 4));
    const long freeC = c.assignAllWatchIDs();
    const long freeD = d.assignAllWatchIDs();
    d.setWatchID(&d.store[5]);   // the mouse of PC d points at a building afterwards: it already has its number
    CHECK((c.ids() == d.ids()));
    CHECK((c.nextWatchID == d.nextWatchID));
    CHECK((freeC == freeD));
    CHECK((freeC == 41 - 10));
    // Every list is numbered in manager order (buildings, turrets, gates, terrain objects), trees never are.
    CHECK((c.ids() == std::vector<unsigned long>{1, 2, 3, 4, 5, 6, 7, 8, 0, 9, 0}));
    CHECK((c.assignAllWatchIDs(false) == freeC));   // nothing left to number
    // Old order of events (mouse first, the rest later): the numbers differ between the two PCs.
    GameObjectManager e, f;
    e.setWatchID(&e.store[6]);
    e.assignAllWatchIDs();
    f.assignAllWatchIDs();
    CHECK((e.ids() != f.ids()));
}

TEST_CASE("objmgr_contract_harness/trade keeps the mover watch id and slot") {
    using namespace watch_slice;
    GameObjectManager mgr;
    Team team;
    Team::teams[0] = &team;
    MoverPtr unit = &mgr.store[0];
    unit->cls = GROUNDVEHICLE;
    mgr.watchList[unit->watchID] = unit;
    const unsigned long id = unit->watchID;
    mgr.tradeMover(unit, 0, 1);
    CHECK((unit->watchID == id));
    CHECK((mgr.watchList[id] == unit));
}

// 242: every MC2_MP_WATCH_HOOK spec that could never act is refused (the hook then stops the match), so a proof cannot pass quietly.
TEST_CASE("objmgr_contract_harness/mp_watch_hook_refuses_a_spec_that_cannot_act") {
    namespace h = mc2::mp_watch_hook;
    h::Spec s;
    CHECK((h::parse("1:attack:2400:131747", 3600, s).empty()));
    CHECK((s.slot == 1 && s.attack && s.tick == 2400 && s.part == 131747));
    CHECK((h::parse("0:point", 0, s).empty()));
    CHECK((s.slot == 0 && !s.attack && s.tick == 300 && s.part == 0));
    CHECK((h::parse("2:attack:2400:131747", 3600, s) == "slot is not in the match"));   // neither game is slot 2
    CHECK((h::parse("1:attack:3600", 3600, s) == "tick past the end of the run"));      // the run ends first
    CHECK((h::parse("1:point:3541", 3600, s) == "tick past the end of the run"));       // the act fits, its echo does not
    CHECK((h::parse("1:point:3539", 3600, s).empty()));
    CHECK((h::parse("1:point:99999", 0, s).empty()));                                     // no --ticks: no cap to check against
    CHECK((h::parse("1:shoot", 0, s) == "unknown mode"));
    CHECK((h::parse("x", 0, s) == "bad spec"));
    CHECK((h::parse("1:point:300:-5", 0, s) == "bad part id"));
}

TEST_CASE("objmgr_contract_harness/mp_watch_hook_acts_again_in_the_next_match") {
    mc2::mp_watch_hook::State st;
    st.observe(300); st.done = true; st.echoTick = 360;
    st.observe(3600);
    CHECK((st.done));            // same match: acted once
    st.observe(0);               // a new match starts its steps from 0
    CHECK((!st.done && st.echoTick == 0));
}

}

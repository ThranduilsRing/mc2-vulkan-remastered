// For RED retain this test, its CMake slices and the pure header, restoring
// warrior_target.cpp, ablmc2_misc.cpp and team.cpp from origin/main.
#include "doctest.h"
#include "../../code/target_priority_rules.h"
#include "../../code/unitdesg.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace target_priority_slice {
#include "target_priority_types.inc"
#include "target_priority_record.inc"
#include "target_contact_types.inc"
#include "target_team_limit.inc"
#include "target_order_types.inc"

constexpr int MAX_MOVERS = 16, NO_ERR = 0, ORDER_ORIGIN_COMMANDER = 1;
constexpr int BATTLEMECH = 1, GROUNDVEHICLE = 2, BUILDING = 3, TURRET = 4;
constexpr int OBJECT_FLAG_MECHBAY = 1, OBJECT_FLAG_CANREFIT = 2, OBJECT_FLAG_CONTROLBUILDING = 4;
constexpr int BUILDING_SUBTYPE_WALL = 99;
constexpr float metersPerWorldUnit = 1.0f;
using GameObjectWatchID = int32_t;
struct GameObject;
struct Mover;
struct Building;
struct MechWarrior;
struct Team;
using GameObjectPtr = GameObject*;
using MoverPtr = Mover*;
using BattleMechPtr = Mover*;
using GroundVehiclePtr = Mover*;
using BuildingPtr = Building*;
using MechWarriorPtr = MechWarrior*;
using TeamPtr = Team*;
struct TacticalOrder {
    TacticalOrderCode code = TACTICAL_ORDER_NONE;
    GameObjectWatchID targetWID = 0;
    struct { bool obliterate = false; } attackParams;
    bool isCombatOrder();
};
#include "target_combat_order.inc"

struct Team {
    // Real capacity; checked access turns the old 508/team-0 overrun into a
    // test failure instead of reading arbitrary memory.
    struct Slots {
        std::array<TeamPtr, MAX_TEAMS> entries{};
        TeamPtr& operator[](std::size_t index) { return entries.at(index); }
    };
    static Slots teams;
    static TeamPtr home;
    int id = 0, rosterSize = 0;
    GameObjectWatchID roster[MAX_MOVERS]{};
    bool isFriendly(TeamPtr other) { return other && other->id == id; }
    bool isEnemy(TeamPtr other) { return other && !isFriendly(other); }
    int getId() { return id; }
    bool isContact(MoverPtr, MoverPtr, int);
    bool isTargeting(GameObjectWatchID, GameObjectWatchID);
};
Team::Slots Team::teams;
TeamPtr Team::home = nullptr;
int watchAllocations = 0;
struct GameObject {
    virtual ~GameObject() = default;
    int part = 0, handle = 0, wid = 0, kind = BUILDING, flags = 0;
    TeamPtr team = nullptr;
    glm::vec3 position{0.0f};
    bool disabled = false, marine = false, armed = true, visible = true;
    int homeAttackers = 0;
    GameObjectWatchID refitBuddyWID = 0;
    GameObjectWatchID getWatchID(bool assign = true) {
        if (!wid && assign) { ++watchAllocations; wid = 9000 + watchAllocations; }
        return wid;
    }
    int getNumAttackers() { return homeAttackers; }
    int getObjectClass() { return kind; }
    bool isMover() { return kind == BATTLEMECH || kind == GROUNDVEHICLE; }
    bool isBuilding() { return kind == BUILDING; }
    bool isMarine() { return marine; }
    bool isDisabled() { return disabled; }
    bool isDestroyed() { return disabled; }
    bool getFlag(int flag) { return (flags & flag) != 0; }
    bool isCaptureable(int) { return true; }
    TeamPtr getTeam() { return team; }
    glm::vec3 getPosition() { return position; }
    float distanceFrom(glm::vec3 other) { return glm::length(position - other); }
    bool isEnemy(TeamPtr other) { return team && team->isEnemy(other); }
    bool isFriendly(TeamPtr other) { return team && team->isFriendly(other); }
};
struct Mover : GameObject {
    Mover() { kind = GROUNDVEHICLE; }
    MechWarriorPtr pilot = nullptr;
    int numBodyLocations = 1, numArmorLocations = 1, numAmmoTypes = 1;
    struct { float curInternalStructure = 10, maxInternalStructure = 10; } body[1];
    struct { float curArmor = 10, maxArmor = 10; } armor[1];
    struct { int curAmount = 10, maxAmount = 10; } ammoTypeTotal[1];
    int ammoReachable(long ammo) { return ammoTypeTotal[ammo].maxAmount; }
    bool mechNeedsRefit = true;
    bool needsRefit() { return kind == BATTLEMECH && mechNeedsRefit; }
    MechWarriorPtr getPilot() { return pilot; }
    long getContacts(int*, int, int);
};
struct Building : GameObject {
    float refitPoints = 100;
    struct Type { int getSubType() { return 0; } } type;
    Type* getObjectType() { return &type; }
    float getRefitPoints() { return refitPoints; }
};
struct MechWarrior {
    MoverPtr vehicle = nullptr;
    GameObjectPtr lastTarget = nullptr, currentTarget = nullptr;
    TacticalOrder order;
    int repairOrders = 0, repairResult = NO_ERR;
    long repairParams = 0;
    BuildingPtr repairBay = nullptr;
    TeamPtr getTeam() { return vehicle->team; }
    bool fireOnly = false;
    bool getSituationUponFireOnly() { return fireOnly; }
    MoverPtr getVehicle() { return vehicle; }
    TacticalOrder* getCurTacOrder() { return &order; }
    GameObjectPtr getLastTarget() { return lastTarget; }
    GameObjectPtr getCurrentTarget() { return currentTarget; }
    int orderGetFixed(int, BuildingPtr bay, long params) {
        ++repairOrders; repairBay = bay; repairParams = params;
        return repairResult;
    }
};
namespace mc2::world { struct SpatialGrid { struct Candidate { int id; }; }; }
namespace mc2 { namespace target_priority = ::mc2::target_priority; }
struct Manager {
    std::vector<GameObjectPtr> objects;
    std::vector<int> contacts, scans;
    std::vector<GameObjectPtr> turrets, turretControls, gateControls;
    GameObjectPtr get(int id) {
        for (auto* object : objects) if (object->handle == id) return object;
        return nullptr;
    }
    GameObjectPtr getByWatchID(int id) {
        if (id) for (auto* object : objects) if (object->wid == id) return object;
        return nullptr;
    }
    GameObjectPtr findByPartId(int id) {
        if (id) for (auto* object : objects) if (object->part == id) return object;
        return nullptr;
    }
    int getNumTurrets() { return static_cast<int>(turrets.size()); }
    GameObjectPtr getTurret(int i) { return turrets.at(i); }
    int getNumTurretControls() { return static_cast<int>(turretControls.size()); }
    GameObjectPtr getTurretControl(int i) { return turretControls.at(i); }
    int getNumGateControls() { return static_cast<int>(gateControls.size()); }
    GameObjectPtr getGateControl(int i) { return gateControls.at(i); }
    void nearbyBuildingsInto(glm::vec3 position, float radius,
                             std::vector<mc2::world::SpatialGrid::Candidate>& out) {
        out.clear();
        for (auto* object : objects)
            if (object->isBuilding() && object->distanceFrom(position) < radius)
                out.push_back({object->handle});
    }
    template<class T> T* getEntity(int id) { return dynamic_cast<T*>(get(id)); }
} manager;
auto* ObjectManager = &manager;
MoverPtr CurObject = nullptr;
GameObjectPtr getObject(long id) { return id == -1 ? CurObject : manager.findByPartId(id); }
bool Team::isContact(MoverPtr, MoverPtr target, int criteria) {
    return target->visible &&
        (!(criteria & CONTACT_CRITERIA_ENEMY) || isEnemy(target->team)) &&
        (!(criteria & CONTACT_CRITERIA_NOT_DISABLED) || !target->disabled) &&
        (!(criteria & CONTACT_CRITERIA_ARMED) || target->armed);
}
long Mover::getContacts(int* out, int criteria, int) {
    manager.scans.push_back(criteria);
    std::vector<MoverPtr> found;
    for (int handle : manager.contacts) {
        auto* mover = dynamic_cast<MoverPtr>(manager.get(handle));
        if (mover && team->isContact(this, mover, criteria)) found.push_back(mover);
    }
    std::stable_sort(found.begin(), found.end(), [&](auto* a, auto* b) {
        return distanceFrom(a->position) < distanceFrom(b->position);
    });
    int count = 0;
    for (auto* mover : found) out[count++] = mover->handle;
    return count;
}
void Fatal(int, const char* message) { throw std::runtime_error(message); }
void Assert(bool condition, int, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct TargetPriorityList {
    int32_t size = 0;
    TargetPriority list[MAX_TARGET_PRIORITIES]{};
    int32_t calcAction(MechWarriorPtr, GameObjectPtr);
    int32_t calcTarget(MechWarriorPtr, glm::vec3, int32_t, int32_t&);
};
long args[3]{}, integerResult = 0;
int argIndex = 0;
bool booleanResult = false;
long ABLi_popInteger() { return args[argIndex++]; }
void ABLi_pushInteger(long value) { integerResult = value; }
void ABLi_pushBoolean(bool value) { booleanResult = value; }
#include "target_calc.inc"
#include "target_repair.inc"
#include "target_team_query.inc"
#include "target_team.inc"

// Only scalar transport is doubled; the field(TargetPriority/List) methods
// come from the pilot codec, detecting any future mask on load.
struct PriorityCodec {
    std::vector<int32_t>& words;
    bool reading;
    std::size_t cursor = 0;
    void field(int32_t& value) {
        if (reading) value = words.at(cursor++);
        else words.push_back(value);
    }
    template<class T, std::size_t N> void field(T (&values)[N]) {
        for (auto& value : values) field(value);
    }
    template<class... T> void operator()(T&... values) { (field(values), ...); }
#include "target_priority_codec.inc"
};
struct World {
    Team own, enemy;
    Mover self, convoy, armed;
    Building control, bay;
    MechWarrior pilot, enemyPilot;
    TargetPriorityList priorities;
    int32_t action = -1;
    World() {
        manager = {}; Team::teams.entries.fill(nullptr); watchAllocations = 0;
        own.id = 0; enemy.id = 1;
        Team::home = &own; Team::teams[0] = &own; Team::teams[1] = &enemy;
        add(self, 101, 11, 21, &own, 0);
        add(convoy, 202, 12, 22, &enemy, 100); convoy.armed = false;
        add(armed, 303, 13, 23, &enemy, 200);
        add(control, 404, 14, 24, &enemy, 150); control.flags = OBJECT_FLAG_CONTROLBUILDING;
        add(bay, 505, 15, 25, &own, 50); bay.flags = OBJECT_FLAG_CANREFIT;
        pilot.vehicle = &self; self.pilot = &pilot;
        enemyPilot.vehicle = &armed; armed.pilot = &enemyPilot;
        CurObject = &self;
        own.roster[own.rosterSize++] = self.wid;
        enemy.roster[enemy.rosterSize++] = armed.wid;
        manager.contacts = {convoy.handle, armed.handle};
    }
    ~World() {
        manager = {}; Team::teams.entries.fill(nullptr); Team::home = nullptr; CurObject = nullptr;
    }
    void add(GameObject& object, int part, int handle, int wid, TeamPtr team, float x) {
        object.part = part; object.handle = handle; object.wid = wid;
        object.team = team; object.position.x = x; manager.objects.push_back(&object);
    }
    void entry(int type, int part = 0, int radius = 300, int criteria = 97) {
        priorities.list[priorities.size++] = {type, {part, radius, criteria}};
    }
    int scan() { return priorities.calcTarget(&pilot, {}, 0, action); }
    bool targeting(long team, long target, long except = 0) {
        args[0] = team; args[1] = target; args[2] = except; argIndex = 0;
        execIsTeamTargeting(); return booleanResult;
    }
    long repair(long fixee, long repairBay, long params = 7) {
        args[0] = fixee; args[1] = repairBay; args[2] = params; argIndex = 0;
        execGetFixed(); return integerResult;
    }
};
} // namespace target_priority_slice

TEST_CASE("TargetPriority/pure criteria and bay rules") {
    using namespace mc2::target_priority;
    for (int stored : {97, 225, 353, 481}) {
        CHECK(baseCriteria(stored) == 97);
        for (int scan = 0; scan != 3; ++scan) CHECK(armedCriteria(stored) == 225);
    }
    CHECK(bayServes(true, true)); CHECK(bayServes(false, false));
    CHECK_FALSE(bayServes(true, false)); CHECK_FALSE(bayServes(false, true));
}

TEST_CASE("TargetPriority/three scans prefer nearby armed and preserve saved criteria") {
    using namespace target_priority_slice;
    for (int saved : {97, 225, 353, 481}) {
        for (int armedDistance : {200, 900}) {
            World w; w.entry(TARGET_PRIORITY_MOVER, 0, 300, saved);
            w.armed.position.x = static_cast<float>(armedDistance);
            for (int scan = 0; scan != 3; ++scan) {
                CHECK(w.scan() == (armedDistance == 200 ? w.armed.wid : w.convoy.wid));
                CHECK(w.priorities.list[0].params[2] == saved);
            }
            const std::vector<int> expected = armedDistance == 200
                ? std::vector<int>{225, 225, 225} : std::vector<int>{225, 97, 225, 97, 225, 97};
            CHECK(manager.scans == expected);
        }
    }
}

TEST_CASE("TargetPriority/unarmed convoy remains a target on every scan") {
    using namespace target_priority_slice;
    World w; w.entry(TARGET_PRIORITY_MOVER); manager.contacts = {w.convoy.handle};
    for (int scan = 0; scan != 3; ++scan) CHECK(w.scan() == w.convoy.wid);
    w.convoy.position.x = 300; CHECK(w.scan() == 0);
}

TEST_CASE("TargetPriority/named objects use part IDs without forcing armed") {
    using namespace target_priority_slice;
    for (int type : {TARGET_PRIORITY_GAMEOBJECT, TARGET_PRIORITY_MOVER}) {
        for (int criteria : {0, 97, 225, 353, 481}) {
            World w; w.entry(type, w.convoy.part, 300, criteria);
            for (int scan = 0; scan != 3; ++scan) {
                CHECK(w.scan() == w.convoy.wid);
                CHECK(w.priorities.list[0].params[2] == criteria);
            }
            CHECK(manager.scans.empty());
        }
    }
}

TEST_CASE("TargetPriority/zero criteria never scan and GAMEOBJECT does not become MOVER") {
    using namespace target_priority_slice;
    for (int type : {TARGET_PRIORITY_MOVER, TARGET_PRIORITY_GAMEOBJECT}) {
        for (int saved : {0, 128, 256, 384}) {
            World w; w.entry(type, 0, 0, saved);
            for (int scan = 0; scan != 3; ++scan) {
                CHECK(w.scan() == 0); CHECK(w.priorities.list[0].params[2] == saved);
            }
            CHECK(manager.scans.empty());
        }
    }
    World w; w.entry(TARGET_PRIORITY_GAMEOBJECT);
    CHECK(w.scan() == 0); CHECK(manager.scans.empty());
}

TEST_CASE("TargetPriority/script criteria retain disabled contacts and named buildings") {
    using namespace target_priority_slice;
    World w; w.entry(TARGET_PRIORITY_MOVER, 0, 300, 33); w.armed.disabled = true;
    CHECK(w.scan() == w.armed.wid);
    w.priorities.list[0].params[2] = 97; CHECK(w.scan() == w.convoy.wid);
    w.priorities = {}; w.entry(TARGET_PRIORITY_GAMEOBJECT, w.control.part); w.control.disabled = true;
    w.action = -1;
    CHECK(w.scan() == w.control.wid);
    CHECK(w.action == -1);
    w.convoy.marine = true; w.convoy.team = &w.own;
    w.priorities.list[0].params[0] = w.convoy.part; CHECK(w.scan() == w.convoy.wid);
}

TEST_CASE("TargetPriority/current attack target uses watch ID not handle") {
    using namespace target_priority_slice;
    World w; w.entry(TARGET_PRIORITY_CURTARGET, -1, 300, 0);
    w.pilot.order.code = TACTICAL_ORDER_ATTACK_OBJECT; w.pilot.order.targetWID = w.control.wid;
    w.bay.handle = w.control.wid; // a real collision must not pick the friendly bay
    CHECK(w.scan() == w.control.wid);
    CHECK(w.action == std::to_underlying(TACTICAL_ORDER_CAPTURE));
    w.pilot.order.targetWID = 999; w.pilot.lastTarget = &w.convoy;
    CHECK(w.scan() == w.convoy.wid);
    w.pilot.lastTarget = nullptr; CHECK(w.scan() == 0);
}

TEST_CASE("TargetPriority/move capture and repair orders cannot attack their own bay") {
    using namespace target_priority_slice;
    for (auto order : {TACTICAL_ORDER_MOVETO_OBJECT, TACTICAL_ORDER_CAPTURE, TACTICAL_ORDER_GETFIXED}) {
        World w; w.entry(TARGET_PRIORITY_CURTARGET, -1, 300, 0);
        w.pilot.order.code = order; w.pilot.order.targetWID = w.bay.wid;
        w.bay.handle = w.bay.wid; // old get(handle) also resolves: isolate combat guard
        w.pilot.lastTarget = &w.convoy; CHECK(w.scan() == w.convoy.wid);
    }
}

TEST_CASE("TargetPriority/current target disabled in this step needs obliterate") {
    using namespace target_priority_slice;
    World w; w.entry(TARGET_PRIORITY_CURTARGET, -1, 300, 0);
    w.pilot.order.code = TACTICAL_ORDER_ATTACK_OBJECT; w.pilot.order.targetWID = w.armed.wid;
    w.armed.disabled = true; w.pilot.lastTarget = &w.convoy;
    CHECK(w.scan() == w.convoy.wid);
    w.pilot.order.attackParams.obliterate = true; CHECK(w.scan() == w.armed.wid);
}

TEST_CASE("TargetPriority/no turret in range reaches controls including neutral controls") {
    using namespace target_priority_slice;
    for (int type : {TARGET_PRIORITY_TURRET_CONTROL, TARGET_PRIORITY_GATE_CONTROL}) {
        for (bool neutral : {false, true}) {
            World w; w.entry(TARGET_PRIORITY_TURRET); w.entry(type);
            w.entry(TARGET_PRIORITY_MOVER, w.convoy.part);
            w.armed.kind = TURRET; w.armed.position.x = 900; manager.turrets = {&w.armed};
            (type == TARGET_PRIORITY_TURRET_CONTROL ? manager.turretControls : manager.gateControls) = {&w.control};
            if (neutral) w.control.team = nullptr;
            CHECK(w.scan() == (neutral ? w.convoy.wid : w.control.wid));
            manager.turrets.clear();
            CHECK(w.scan() == (neutral ? w.convoy.wid : w.control.wid));
        }
    }
}

TEST_CASE("TargetPriority/turret wreck does not hide next mover") {
    using namespace target_priority_slice;
    World w; w.entry(TARGET_PRIORITY_TURRET); w.entry(TARGET_PRIORITY_MOVER, w.convoy.part);
    w.armed.kind = TURRET; w.armed.disabled = true; manager.turrets = {&w.armed};
    CHECK(w.scan() == w.convoy.wid);
}

TEST_CASE("TargetPriority/save codec preserves BUILDING minus one and raised contact criteria") {
    using namespace target_priority_slice;
    World w; w.entry(TARGET_PRIORITY_BUILDING, 0, 300, -1); w.entry(TARGET_PRIORITY_MOVER, 0, 300, 353);
    std::vector<int32_t> words;
    PriorityCodec writer{words, false}; writer.field(w.priorities);
    TargetPriorityList loaded;
    PriorityCodec reader{words, true}; reader.field(loaded);
    CHECK(loaded.list[0].params[2] == -1); CHECK(loaded.list[1].params[2] == 353);
    w.priorities = loaded; CHECK(w.scan() == w.control.wid);
    w.control.disabled = true; CHECK(w.scan() == w.armed.wid);
    std::vector<int32_t> after;
    PriorityCodec writerAfter{after, false}; writerAfter.field(w.priorities);
    CHECK(after == words);
}

TEST_CASE("TargetPriority/repair bay class and each vehicle deficit reach real order") {
    using namespace target_priority_slice;
    for (int deficit : {0, 1, 2}) {
        World w;
        if (deficit == 0) w.self.body[0].curInternalStructure = 9;
        if (deficit == 1) w.self.armor[0].curArmor = 9;
        if (deficit == 2) w.self.ammoTypeTotal[0].curAmount = 9;
        CHECK_FALSE(w.self.needsRefit());
        CHECK(w.repair(w.self.part, w.bay.part) == 0);
        CHECK(w.pilot.repairOrders == 1); CHECK(w.pilot.repairBay == &w.bay); CHECK(w.pilot.repairParams == 7);
    }
    for (bool mech : {false, true}) {
        for (bool mechBay : {false, true}) {
            World w; w.self.kind = mech ? BATTLEMECH : GROUNDVEHICLE; w.self.armor[0].curArmor = 9;
            if (mechBay) w.bay.flags |= OBJECT_FLAG_MECHBAY;
            CHECK(w.repair(w.self.part, w.bay.part) == (mech == mechBay ? 0 : 2));
            CHECK(w.pilot.repairOrders == (mech == mechBay ? 1 : 0));
        }
    }
}

TEST_CASE("TargetPriority/repair preserves full health busy destroyed and invalid rejections") {
    using namespace target_priority_slice;
    World w; CHECK(w.repair(w.self.part, w.bay.part) == 6);
    w.self.kind = BATTLEMECH; w.self.mechNeedsRefit = false; w.bay.flags |= OBJECT_FLAG_MECHBAY;
    CHECK(w.repair(w.self.part, w.bay.part) == 6);
    w.self.kind = GROUNDVEHICLE; w.bay.flags &= ~OBJECT_FLAG_MECHBAY; w.self.armor[0].curArmor = 9;
    w.bay.refitBuddyWID = w.self.wid; CHECK(w.repair(w.self.part, w.bay.part) == 3);
    w.bay.refitBuddyWID = w.armed.wid; CHECK(w.repair(w.self.part, w.bay.part) == 4);
    w.bay.refitBuddyWID = 0; w.self.refitBuddyWID = w.armed.wid;
    CHECK(w.repair(w.self.part, w.bay.part) == 5);
    w.self.refitBuddyWID = 0; w.bay.refitPoints = 0;
    CHECK(w.repair(w.self.part, w.bay.part) == 1);
    w.bay.refitPoints = 100; w.bay.team = nullptr;
    CHECK(w.repair(w.self.part, w.bay.part) == 9);
    w.bay.team = &w.own;
    CHECK(w.repair(999, w.bay.part) == 7); CHECK(w.repair(w.self.part, 999) == 8);
    CHECK(w.pilot.repairOrders == 0);
    w.pilot.repairResult = -1; CHECK(w.repair(w.self.part, w.bay.part) == -1);
    CHECK(w.pilot.repairOrders == 1);
}

TEST_CASE("TargetPriority/team binding resolves part IDs and legal zero or unknown exception") {
    using namespace target_priority_slice;
    World w; w.pilot.currentTarget = &w.convoy;
    CHECK(w.targeting(500, w.convoy.part)); CHECK(w.targeting(500, w.convoy.part, 999));
    CHECK_FALSE(w.targeting(500, w.convoy.part, w.self.part)); CHECK_FALSE(w.targeting(500, 999));
    CHECK_FALSE(w.targeting(500, w.convoy.wid)); CHECK_FALSE(w.targeting(500, w.convoy.handle));
    w.control.wid = 0; CHECK(w.targeting(500, w.convoy.part, w.control.part));
    CHECK(w.control.wid == 0); CHECK(watchAllocations == 0);
    w.convoy.wid = 0; CHECK_FALSE(w.targeting(500, w.convoy.part));
    CHECK(w.convoy.wid == 0); CHECK(watchAllocations == 0);
}

TEST_CASE("TargetPriority/team zero ignores home attacker counts and obeys exception") {
    using namespace target_priority_slice;
    World w; w.enemyPilot.currentTarget = &w.convoy;
    for (TeamPtr home : {&w.own, &w.enemy}) {
        Team::home = home;
        for (int count : {0, 4}) {
            w.convoy.homeAttackers = count;
            CHECK(w.targeting(0, w.convoy.part));
            CHECK_FALSE(w.targeting(0, w.convoy.part, w.armed.part));
        }
    }
    w.enemyPilot.currentTarget = nullptr;
    CHECK_FALSE(w.targeting(0, w.convoy.part));
    CHECK_FALSE(w.targeting(OBJ_ID_LAST_TEAM, w.convoy.part));
    CHECK_FALSE(w.targeting(499, w.convoy.part)); CHECK_FALSE(w.targeting(-2, w.convoy.part));
    Team::teams[1] = nullptr; Team::teams[MAX_TEAMS - 1] = &w.enemy;
    w.enemyPilot.currentTarget = &w.convoy;
    CHECK(w.targeting(OBJ_ID_FIRST_TEAM + MAX_TEAMS - 1, w.convoy.part));
    CHECK(w.targeting(0, w.convoy.part));
}

TEST_CASE("TargetPriority/real team query handles roster watch IDs missing objects and null pilots") {
    using namespace target_priority_slice;
    World w; w.pilot.currentTarget = &w.convoy;
    CHECK(w.own.isTargeting(w.convoy.wid, 0));
    CHECK_FALSE(w.own.isTargeting(w.convoy.wid, w.self.wid));
    CHECK_FALSE(w.own.isTargeting(w.convoy.part, 0));
    w.own.roster[0] = 999;
    for (int except : {0, w.armed.wid}) CHECK_FALSE(w.own.isTargeting(w.convoy.wid, except));
    w.own.roster[0] = w.self.wid; w.self.pilot = nullptr;
    CHECK_FALSE(w.own.isTargeting(w.convoy.wid, 0));
    w.self.pilot = &w.pilot; w.pilot.currentTarget = nullptr;
    CHECK_FALSE(w.own.isTargeting(w.convoy.wid, 0));
}

TEST_CASE("TargetPriority/real team query never assigns watch IDs while inspecting other targets") {
    using namespace target_priority_slice;
    World w; w.pilot.currentTarget = &w.control; w.control.wid = 0;
    for (int except : {0, w.armed.wid}) CHECK_FALSE(w.own.isTargeting(w.convoy.wid, except));
    CHECK(w.control.wid == 0); CHECK(watchAllocations == 0);
    CHECK_FALSE(w.own.isTargeting(0, 0));
}

TEST_CASE("TargetPriority/equal distance preserves contact order and teamless pilot has no target") {
    using namespace target_priority_slice;
    World w; w.entry(TARGET_PRIORITY_MOVER); w.convoy.armed = true; w.armed.position = w.convoy.position;
    CHECK(w.scan() == w.convoy.wid);
    manager.contacts = {w.armed.handle, w.convoy.handle}; CHECK(w.scan() == w.armed.wid);
    w.self.team = nullptr; CHECK(w.scan() == 0);
}

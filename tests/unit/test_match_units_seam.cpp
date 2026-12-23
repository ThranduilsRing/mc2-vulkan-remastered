// 240: which units the two players of a match share, with the real Mission, BattleMech and GroundVehicle code. mc2_tests does not contain it.
#include "doctest.h"
#include "mission.h"
#include "mech.h"
#include "gvehicl.h"
#include "warrior.h"
#include "team.h"
#include "net/runtime.h"
#include <memory>

namespace {
struct MatchPilot : MechWarrior {};
template <class Base> struct MatchUnit : Base {
    void place(MechWarrior& warrior, long watch, bool exists) {
        this->pilot = &warrior;
        this->teamId = 0; this->commanderId = 0;
        this->watchID = watch;
        this->setExists(exists);
        this->setAwake(true);
        this->setOnGUI(true);
        this->status = OBJECT_STATUS_NORMAL;
    }
    ~MatchUnit() { this->pilot = nullptr; this->teamId = this->commanderId = -1; }   // the test owns the pilot, no team is loaded
    void setState(int value) { this->status = static_cast<unsigned char>(value); }
    bool walks = true;
    bool canMove() override { return walks; }
};
struct MatchObjects : GameObjectManager {
    GameObject* watches[5]{};
    BattleMechPtr mechSlots[2]{};
    GroundVehiclePtr vehicleSlots[1]{};
    MatchObjects(BattleMechPtr mech, GroundVehiclePtr vehicle, BattleMechPtr absent) {
        watchList = watches; nextWatchID = 4;
        collisionSystem = nullptr; moverLineOfSightTable = nullptr;
        watches[1] = vehicle; watches[2] = mech; watches[3] = absent;
        mechs = mechSlots; mechSlots[0] = mech; mechSlots[1] = absent; numMechs = 2;
        vehicles = vehicleSlots; vehicleSlots[0] = vehicle; numVehicles = 1;
        maxMechs = maxVehicles = 0;
        buildMoverLists();
        ObjectManager = this;
    }
    GameObjectManager* previous = ObjectManager;
    ~MatchObjects() { ObjectManager = previous; mechs = nullptr; vehicles = nullptr; numMechs = numVehicles = 0; }
};
struct MatchMission : Mission {
    void roster(Part* entries, long count) { parts = entries; numParts = count; }
};
struct MatchWorld {
    bool previousInitialize = GameObject::initialize;
    unsigned long previousIcon = Mover::holdFireIconHandle;
    MatchWorld() { GameObject::initialize = true; Mover::holdFireIconHandle = 1; }
    ~MatchWorld() { Mover::holdFireIconHandle = previousIcon; GameObject::initialize = previousInitialize; }
};
}

TEST_CASE("MatchUnits/mechs come before vehicles whatever the part order, and a unit that does not exist is not shared") {
    MatchWorld world;
    MatchPilot pilots[3];
    MatchUnit<GroundVehicle> vehicle;
    MatchUnit<BattleMech> mech, absent;
    vehicle.place(pilots[0], 1, true);
    mech.place(pilots[1], 2, true);
    absent.place(pilots[2], 3, false);
    MatchObjects objects(&mech, &vehicle, &absent);
    // Mission's destructor shuts global systems down: this test keeps the object.
    static auto* owner = new MatchMission;
    Part parts[4]{};
    for (long part = 1; part <= 3; ++part) parts[part].objectWID = part;
    owner->roster(parts, 3);
    owner->resetOrderIngress();
    owner->bindOrderRecipients();
    const auto units = owner->matchUnits();
    REQUIRE(units.size() == 2);
    CHECK(owner->resolveOrderRecipient(units[0]) == static_cast<Mover*>(&mech));      // number 0: the host's
    CHECK(owner->resolveOrderRecipient(units[1]) == static_cast<Mover*>(&vehicle));   // number 1: the second player's
    CHECK(mc2::net::moverOwner(0, 2) == 0);
    CHECK(mc2::net::moverOwner(1, 2) == 1);
    owner->resetOrderIngress();
    owner->roster(nullptr, 0);
}

TEST_CASE("MatchUnits/only a unit that takes the order without being woken is usable") {
    MatchWorld world;
    MatchPilot pilot;
    const auto check = [&](auto& unit) {
        unit.place(pilot, 1, true);
        CHECK(Mission::matchUnitUsable(unit));
        unit.setOnGUI(false);                       // mc2_08 Part2: hidden until the team finds it
        CHECK_FALSE(Mission::matchUnitUsable(unit));
        unit.setOnGUI(true); unit.setAwake(false);  // Active=0
        CHECK_FALSE(Mission::matchUnitUsable(unit));
        unit.setAwake(true); unit.setState(OBJECT_STATUS_DISABLED);
        CHECK_FALSE(Mission::matchUnitUsable(unit));
        unit.setState(OBJECT_STATUS_DESTROYED);
        CHECK_FALSE(Mission::matchUnitUsable(unit));
        unit.setState(OBJECT_STATUS_NORMAL); unit.walks = false;
        CHECK_FALSE(Mission::matchUnitUsable(unit));
        unit.walks = true; unit.setExists(false);
        CHECK_FALSE(Mission::matchUnitUsable(unit));
    };
    MatchUnit<BattleMech> mech;
    check(mech);
    MatchUnit<GroundVehicle> vehicle;
    check(vehicle);
}

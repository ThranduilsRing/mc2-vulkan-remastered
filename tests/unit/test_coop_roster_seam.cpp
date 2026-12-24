// 240: the unit list Mission::start builds for a network match (mc2_authored_order_seam links the game code; mc2_tests does not).
#include "doctest.h"
#include "mission.h"
#include "mech.h"
#include "gvehicl.h"
#include "objmgr.h"

namespace {
template <class T> struct Unit : T {
    long team = 0, commander = 0;
    Unit() { this->teamId = -1; }   // no team object: buildMoverLists only lists the mover
    long getTeamId() override { return team; }
    long getCommanderId() override { return commander; }
};
}

TEST_CASE("CoopRoster/player units: mechs come first, another team or commander stays out") {
    const auto previousInitialize = GameObject::initialize;
    const auto previousObjects = ObjectManager;
    GameObject::initialize = true;
    Unit<BattleMech> mech;
    Unit<GroundVehicle> vehicle, enemy, other;
    enemy.team = 1;
    other.commander = 1;
    struct Objects : GameObjectManager {
        BattleMechPtr mechSlots[1]{};
        GroundVehiclePtr vehicleSlots[3]{};
        Objects(BattleMechPtr m, GroundVehiclePtr a, GroundVehiclePtr b, GroundVehiclePtr c) {
            mechs = mechSlots; mechSlots[0] = m; numMechs = 1;
            vehicles = vehicleSlots; vehicleSlots[0] = a; vehicleSlots[1] = b; vehicleSlots[2] = c; numVehicles = 3;
            maxMechs = maxVehicles = 0;
            collisionSystem = nullptr; moverLineOfSightTable = nullptr;
        }
        ~Objects() { mechs = nullptr; numMechs = 0; vehicles = nullptr; numVehicles = 0; }
    } objects(&mech, &vehicle, &enemy, &other);
    objects.buildMoverLists();
    ObjectManager = &objects;
    const auto units = Mission::playerUnits();
    ObjectManager = previousObjects;
    GameObject::initialize = previousInitialize;
    REQUIRE(units.size() == 2);
    CHECK(units[0] == &mech);       // the vehicle was first in the vehicle table, the mech still leads the list
    CHECK(units[1] == &vehicle);
}

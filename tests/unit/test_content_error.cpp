#include "doctest.h"
#include "content_error.h"
#include "../../code/mover_move_type.h"

TEST_CASE("content_error/MC2X drone uses air path map without losing its type") {
    CHECK(MOVETYPE_DRONE == 2);
    CHECK(moveLevelForType(MOVETYPE_GROUND) == 0);
    CHECK(moveLevelForType(MOVETYPE_AIR) == 2);
    CHECK(moveLevelForType(MOVETYPE_DRONE) == 2);
    CHECK(moveLevelForType(-1) == -1);
    CHECK(moveLevelForType(NUM_MOVETYPES) == -1);
}

TEST_CASE("content_error/stock and broken fixture counts") {
    using namespace mc2::content;
    resetMission();
    reportMission("stock_fixture");
    CHECK(count(Kind::Texture) == 0);
    CHECK(count(Kind::ObjectType) == 0);
    error(Kind::Texture, "broken.txm", "invalid size");
    error(Kind::Texture, "broken.txm", "invalid size");
    error(Kind::Shape, "missing.ase", "missing shape");
    error(Kind::MissionData, "pilot.fit", "missing profile");
    CHECK(count(Kind::Texture) == 1);
    CHECK(count(Kind::Shape) == 1);
    CHECK(count(Kind::MissionData) == 1);
    CHECK(count(Kind::Sound) == 0);
    reportMission("broken_fixture");
    resetMission();
    CHECK(count(Kind::Texture) == 0);
    error(Kind::Texture, "broken.txm", "invalid size");
    error(Kind::Texture, "broken.txm", "read error");
    error(Kind::Texture, "other.txm", "invalid size");
    CHECK(count(Kind::Texture) == 3);
    resetMission();
}

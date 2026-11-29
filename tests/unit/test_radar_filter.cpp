#include "doctest.h"
#include "../../code/radar_filter.h"

TEST_CASE("radar: foot infantry is not listed, everything else is")
{
    CHECK_FALSE(mc2::radar::listsOnRadar(true));
    CHECK(mc2::radar::listsOnRadar(false));
}

TEST_CASE("radar: the real predicate hides elementals and null-signature ground vehicles only")
{
    CHECK_FALSE(mc2::radar::listsOnRadar(ELEMENTAL, false));
    CHECK_FALSE(mc2::radar::listsOnRadar(GROUNDVEHICLE, true));
    CHECK(mc2::radar::listsOnRadar(GROUNDVEHICLE, false));
    CHECK(mc2::radar::listsOnRadar(BATTLEMECH, true));    // a mech is always listed, whatever its signature flag says
    CHECK(mc2::radar::listsOnRadar(BATTLEMECH, false));
}

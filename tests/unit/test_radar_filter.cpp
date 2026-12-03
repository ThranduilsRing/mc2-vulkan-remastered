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

TEST_CASE("radar: foot infantry never wears the in-world sensor-contact shape; a seen unit keeps its contact")
{
    const auto sensed = mc2::contactVisibility(CONTACT_SENSOR_QUALITY_2);
    CHECK(sensed.blip);
    CHECK_FALSE(mc2::radar::worldContact(sensed, GROUNDVEHICLE, true).blip);
    CHECK_FALSE(mc2::radar::worldContact(sensed, ELEMENTAL, false).blip);
    CHECK(mc2::radar::worldContact(sensed, GROUNDVEHICLE, false).blip);
    CHECK(mc2::radar::worldContact(sensed, BATTLEMECH, false).blip);
    const auto seen = mc2::contactVisibility(CONTACT_VISUAL);
    CHECK(mc2::radar::worldContact(seen, ELEMENTAL, false).blip);
    CHECK(mc2::radar::worldContact(seen, ELEMENTAL, false).model);
}

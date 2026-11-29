#include "doctest.h"
#include "../../code/radar_filter.h"

TEST_CASE("radar: foot infantry is not listed, everything else is")
{
    CHECK_FALSE(mc2::radar::listsOnRadar(true));
    CHECK(mc2::radar::listsOnRadar(false));
}

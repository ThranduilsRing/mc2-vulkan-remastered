#include "doctest.h"
#include "mech_load_bounds.h"

#include <cmath>

using namespace mc2::mech_load;

TEST_CASE("finding40 vehicle inventory counts must fit the 72-slot inventory")
{
    CHECK(inventoryCountsFit(72, 0, 0));
    CHECK(inventoryCountsFit(40, 20, 12));
    CHECK_FALSE(inventoryCountsFit(73, 0, 0));
    CHECK_FALSE(inventoryCountsFit(60, 10, 3));
}

TEST_CASE("finding76 weapon and ammo passes stop writing at the 73rd inventory slot")
{
    CHECK(inventorySlotAvailable(0));
    CHECK(inventorySlotAvailable(71));
    CHECK_FALSE(inventorySlotAvailable(72));
}

TEST_CASE("finding73 out-of-range critical-space ids are stored as empty")
{
    CHECK(critSpaceInventoryId(5, 10) == 5);
    CHECK(critSpaceInventoryId(10, 10) == 255);
    CHECK(critSpaceInventoryId(200, 80) == 255);
    CHECK(critSpaceInventoryId(72, 100) == 255);
    CHECK(critSpaceInventoryId(255, 100) == 255);
}

TEST_CASE("finding74 zero max armor is undamaged, not NaN")
{
    CHECK(armorRatio(0.0f, 0.0f) == 1.0f);
    CHECK_FALSE(std::isnan(armorRatio(0.0f, 0.0f)));
    CHECK(armorRatio(5.0f, 10.0f) == doctest::Approx(0.5f));
}

TEST_CASE("finding81 NumFastFiles is bounded before allocation")
{
    CHECK(sanitizeFastFileCount(4) == 4);
    CHECK(sanitizeFastFileCount(-1) == 0);
    CHECK(sanitizeFastFileCount(0) == 0);
    CHECK(sanitizeFastFileCount(2000000000L) == 0);
}

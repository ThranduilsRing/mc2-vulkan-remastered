#include "doctest.h"
#include "classic_grid.h"
#include "chassis_layout.h"
#include <set>
#include <utility>

// MECHLAB-LOCATIONS-FIX-1. Mad Cat Prime: CLASSIC grid 5x4 (madcat.csv LogisticsX/Y); icon sizes from compbas.csv
// (Clan ER PPC 1x3, every other weapon here 1x1; the lab's LRM20/MRM10 are 1x3 racks).
namespace {
using namespace mc2::classic_grid;
using mc2pkg::EquipmentKind;
constexpr long kW = 5, kH = 4;
struct Item { long w, h; };

// Mirrors LogisticsVariant: grid cell first, LOCATIONS may fall back to the rows below the grid.
bool add(std::vector<Rect>& placed, Item it, bool locations) {
    auto cell = firstGridCell(kW, kH, it.w, it.h, placed);
    if (!cell && locations) cell = firstOffGridCell(kW, kH, it.w, it.h, placed);
    if (!cell) return false;
    placed.push_back({cell->first, cell->second, it.w, it.h});
    return true;
}
std::vector<Item> stock() {   // PPC x2, ER laser x2, LRM5 x4, MG array x2
    return {{1,3},{1,3},{1,1},{1,1},{1,1},{1,1},{1,1},{1,1},{1,1},{1,1}};
}
}

TEST_CASE("classic_grid/stripped_stock_loadout_always_restores") {
    std::vector<Rect> placed;
    for (const Item& it : stock()) CHECK(add(placed, it, false));   // even CLASSIC fits the stock loadout...
    placed.clear();                                                  // ...strip weapons...
    for (const Item& it : stock()) CHECK(add(placed, it, true));     // ...and every stock item goes back
    CHECK_FALSE(anyOutside(kW, kH, placed));
}

TEST_CASE("classic_grid/locations_add_is_not_limited_by_the_grid") {
    std::vector<Rect> placed;
    for (int n = 0; n < 5; ++n) REQUIRE(add(placed, {1,3}, false));  // 15 of 20 cells
    for (int n = 0; n < 5; ++n) REQUIRE(add(placed, {1,1}, false));  // the owner's full-grid loadout
    CHECK_FALSE(firstGridCell(kW, kH, 1, 1, placed));                // the classic grid refuses a 1x1 now
    CHECK_FALSE(add(placed, {1,1}, false));
    CHECK(add(placed, {1,3}, true));                                 // LOCATIONS accepts an extra PPC
    CHECK(add(placed, {1,1}, true));
    CHECK(anyOutside(kW, kH, placed));                               // so CLASSIC cannot show this design
    for (size_t i = 0; i < placed.size(); ++i)                       // and no two items ever share a cell
        for (size_t j = i + 1; j < placed.size(); ++j) CHECK_FALSE(overlaps(placed[i], placed[j]));
}

TEST_CASE("classic_grid/switch_to_classic_blocked_only_while_something_is_off_grid") {
    std::vector<Rect> placed;
    for (int n = 0; n < 8; ++n) add(placed, {1,3}, false);           // five fit, the rest are refused
    add(placed, {1,3}, true);
    REQUIRE(anyOutside(kW, kH, placed));                             // switch blocked
    placed.pop_back();                                               // remove the off-grid item
    CHECK_FALSE(anyOutside(kW, kH, placed));                         // switch allowed again, nothing was moved
}

TEST_CASE("classic_grid/location_slots_cap_a_location_at_twelve_omni_mounts") {
    const auto layout = mc2pkg::stockWeaponLayout({}, true);
    mc2pkg::LayoutComponent laser; laser.kind = EquipmentKind::Weapon; laser.mountMask = mc2pkg::Energy;
    std::vector<mc2pkg::LocationItem> items;
    for (int n = 0; n < 12; ++n) {
        items.push_back({laser, 4, n, 0});
        CHECK(mc2pkg::matchLocationMounts(layout, items, 4));
    }
    items.push_back({laser, 4, -1, 0});
    CHECK_FALSE(mc2pkg::matchLocationMounts(layout, items, 4));      // the 13th is refused by the location, not the grid
}

TEST_CASE("classic_grid/every_mounted_item_maps_to_one_location_box") {
    for (const bool clanLoadout : {true, false}) {   // Mad Cat Prime-like and an Inner Sphere-like (fewer, larger weapons)
        mc2pkg::LocationVariant record;
        std::vector<mc2pkg::LayoutComponent> comps;
        const int weapons = clanLoadout ? 8 : 5;
        for (int n = 0; n < weapons; ++n) {
            mc2pkg::LayoutComponent c; c.id = 100 + n; c.kind = EquipmentKind::Weapon; c.mountMask = mc2pkg::Energy;
            comps.push_back(c);
            record.items.push_back({c.id, n, 0, 0, -1, -1, 0});
        }
        mc2pkg::ChassisLayout layout;
        mc2pkg::mapLegacyLocations(layout, record, comps);
        std::set<std::pair<int, int>> seen;
        for (const auto& item : record.items) {
            CHECK(item.location >= 0);
            CHECK(item.location < 8);
            CHECK(seen.insert({item.location, item.slot}).second);   // one box slot per item
        }
    }
}

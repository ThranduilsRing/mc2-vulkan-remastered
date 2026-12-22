#include "tree_static_cache.h"
#include "doctest.h"

TEST_CASE("tree_decorations_same_mission_reload_refreshes_offset") {
    TreeStaticCaches caches;
    int reads = 0;
    auto offset = [&](float value) { return caches.decorationOffset("M", [&] { ++reads; return value; }); };
    CHECK(offset(32.0f) == 32.0f);
    caches.endMission();
    CHECK(offset(0.0f) == 0.0f);      // resource removed before the reload
    caches.endMission();
    CHECK(offset(64.0f) == 64.0f);
    CHECK(reads == 3);
    CHECK(offset(99.0f) == 64.0f);    // within one mission it is read once
    CHECK(reads == 3);
}

TEST_CASE("tree_root_radius_cache_does_not_outlive_the_mission_shapes") {
    TreeStaticCaches caches;
    int shapeSlot = 0;                // stands in for a freed-and-reused shape address
    CHECK(caches.rootRadius(&shapeSlot, [] { return 2.0f; }) == 2.0f);
    CHECK(caches.rootRadius(&shapeSlot, [] { return 9.0f; }) == 2.0f);
    caches.endMission();              // TreeAppearanceType::destroy freed the shape
    CHECK(caches.rootRadius(&shapeSlot, [] { return 5.0f; }) == 5.0f);
}

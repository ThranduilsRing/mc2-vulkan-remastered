// Terrain overlay ring-growth skip: footprints and decals draw every frame except a genuine ring growth after the terrain run bound the set.
#include "doctest.h"

#include "terrain_overlay_ring.h"

using mc2vk::overlayRingGrew;

TEST_CASE("overlay ring: a set the overlay bound itself never skips") {
    const int cleared[4] = {0, 0, 0, 0}, ring[4] = {1, 2, 3, 4}, old[4] = {9, 2, 3, 4};
    CHECK_FALSE(overlayRingGrew(false, cleared, ring));
    CHECK_FALSE(overlayRingGrew(false, old, ring));
}

TEST_CASE("overlay ring: a cleared binding after the terrain run is not growth") {
    const int cleared[4] = {0, 0, 0, 0}, partial[4] = {1, 0, 3, 0}, ring[4] = {1, 2, 3, 4};
    CHECK_FALSE(overlayRingGrew(true, cleared, ring));
    CHECK_FALSE(overlayRingGrew(true, partial, ring));
}

TEST_CASE("overlay ring: a different live buffer after the terrain run is growth") {
    const int ring[4] = {1, 2, 3, 4}, same[4] = {1, 2, 3, 4}, grown[4] = {1, 2, 7, 4};
    CHECK_FALSE(overlayRingGrew(true, same, ring));
    CHECK(overlayRingGrew(true, grown, ring));
}

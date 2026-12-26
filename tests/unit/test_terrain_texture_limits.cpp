// terrain texture limits: overlays that did not fit the full table own no slots, so a tile with no overlay decodes as none.
#include "doctest.h"
#include "terrain_overlay_tiles.h"
#include <vector>

TEST_CASE("an overlay that did not fit the texture table never matches the no-overlay handle") {
    const std::vector<long> base{-1, -1, -1}, count{10, 20, 5};
    const long noOverlaySlot = static_cast<long>(0xffff0000) >> 16;   // -1, as getOverlayInfoFromHandle reads it
    CHECK(mc2::overlayKindForSlot(base, count, 1, noOverlaySlot).overlay == -1);
    CHECK(mc2::overlayKindForSlot(base, count, 1, 0).overlay == -1);
    CHECK(mc2::overlayTileForHandle(base, count, -1).overlay == 0);   // legacy fallback, never a failed overlay's tile

    const std::vector<long> mixed{-1, 40, 60}, mixedCount{10, 20, 5};
    const auto hit = mc2::overlayKindForSlot(mixed, mixedCount, 1, 45);
    CHECK(hit.overlay == 1);
    CHECK(hit.tile == 5);
    CHECK(mc2::overlayKindForSlot(mixed, mixedCount, 1, noOverlaySlot).overlay == -1);
}

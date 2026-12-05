#include "doctest.h"
#include <initializer_list>
#include "object_texture_tier.h"

#include <initializer_list>

TEST_CASE("object texture tier: prefs clamp to the shipped 32/64/128 tiers") {
    for (const long shipped : {32L, 64L, 128L}) CHECK(mc2::clampObjectTextureTier(shipped) == shipped);
    for (const long unshipped : {256L, 512L, 1024L, 4096L}) CHECK(mc2::clampObjectTextureTier(unshipped) == 128);
    CHECK(mc2::clampObjectTextureTier(100) == 64);
    CHECK(mc2::clampObjectTextureTier(40) == 32);
    CHECK(mc2::clampObjectTextureTier(0) == 128);
    CHECK(mc2::clampObjectTextureTier(-1) == 128);
    CHECK(mc2::clampObjectTextureTier(16) == 128);
}

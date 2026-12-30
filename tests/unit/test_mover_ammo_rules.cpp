#include "doctest.h"
#include "mover_ammo_rules.h"

TEST_CASE("mover ammo rules/orphan and out-of-range bins skip the pool update") {
    using namespace mc2::mover_ammo;
    CHECK(explosionPool(-1, 1) == -1);
    CHECK(explosionPool(-1, 0) == -1);
    CHECK(explosionPool(2, 2) == -1);
    CHECK(explosionPool(1, 2) == 1);
}

TEST_CASE("mover ammo rules/saved bin links only to a matching pool") {
    using namespace mc2::mover_ammo;
    const long pools[] = {10, 20};
    auto id = [&](int p) { return pools[p]; };
    CHECK(relinkBin(-1, 2, 20, id) == 1);
    CHECK(relinkBin(-1, 2, 99, id) == -1);
    CHECK(relinkBin(-1, 0, 99, id) == -1);
    CHECK(relinkBin(1, 2, 99, id) == 1);
    CHECK(relinkBin(5, 2, 20, id) == 1);
}

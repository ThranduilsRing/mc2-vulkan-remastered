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

TEST_CASE("mover ammo rules/refit pays for a whole round and restores its explosive bin") {
    struct { int masterId, curAmount, maxAmount; } pool{4, 0, 10};
    struct Bin { int masterID, amount, startAmount, ammoIndex; bool disabled; };
    Bin bins[] = {{4, 0, 10, -1, true}, {5, 0, 10, 1}, {4, 0, 10, -1}};
    const auto cycle = [&](float& points) { mc2::mover_ammo::rearm(pool, 0, std::span<Bin>(bins), 0.5f, 1, points); };
    float points = 3;
    cycle(points);
    CHECK(points == 1);
    CHECK(pool.curAmount == 1);
    CHECK(bins[2].amount == 1);
    CHECK(bins[2].ammoIndex == 0);
    CHECK(bins[0].amount == 0);
    CHECK(bins[1].amount == 0);
    cycle(points);
    CHECK(points == 1);
    CHECK(pool.curAmount == 1);
    bins[2].disabled = true;
    points = 4;
    mc2::mover_ammo::rearm(pool, 0, std::span<Bin>(bins), 1.5f, 1, points);
    CHECK(points == 4);
    CHECK(pool.curAmount == 1);
}

TEST_CASE("mover ammo rules/a pool whose live bins are full is done although a bin was lost") {
    struct { int masterId, curAmount, maxAmount; } pool{4, 60, 200};
    struct Bin { int masterID, amount, startAmount, ammoIndex; bool disabled; };
    Bin bins[] = {{4, 0, 100, 0, true}, {4, 60, 100, 0}, {5, 0, 100, 1}};
    const auto most = [&] { return mc2::mover_ammo::reachable(pool, std::span<Bin>(bins)); };
    CHECK(most() == 100);
    float points = 1000;
    mc2::mover_ammo::rearm(pool, 0, std::span<Bin>(bins), 1, 1000, points);
    CHECK(pool.curAmount == 100);
    CHECK(pool.curAmount >= most());   // finished: the bay lets go and nobody sends the unit back
    bins[1].disabled = true;
    pool.curAmount = 0;
    CHECK(most() == 0);   // its only bins are gone: nothing to fetch
    bins[0].disabled = bins[1].disabled = false;
    bins[1].amount = 0;
    CHECK(most() == 200);
}

TEST_CASE("mover ammo rules/the 11th ammo kind gets no pool, the unlimited kind always does") {
    using namespace mc2::mover_ammo;
    CHECK(newKindSlot(9, 10, false) == 9);
    CHECK(newKindSlot(10, 10, false) == -1);
    CHECK(newKindSlot(10, 10, true) == 9);
    CHECK(newKindSlot(3, 10, true) == 3);
}

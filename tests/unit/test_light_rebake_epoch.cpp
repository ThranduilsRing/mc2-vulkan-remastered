// Deferred light re-bake bookkeeping; no renderer or graphics context.
#include "doctest.h"
#include "gameos/light_rebake_epoch.h"

#include <vector>

TEST_CASE("light rebake epoch: owners deferred before the lighting is final rebake once at settle") {
    mc2::LightRebakeEpoch epoch;
    int a = 0, b = 0, gone = 0;
    CHECK(epoch.defer(&a));
    CHECK(epoch.defer(&a));  // a duplicate defer is one owner
    CHECK(epoch.defer(&b));
    CHECK(epoch.defer(&gone));
    epoch.forget(&gone);     // destroyed before settle

    std::vector<void*> rebaked;
    epoch.settle([&](void* o) { rebaked.push_back(o); });
    REQUIRE(rebaked.size() == 2);
    CHECK(((rebaked[0] == &a && rebaked[1] == &b) || (rebaked[0] == &b && rebaked[1] == &a)));

    rebaked.clear();
    epoch.settle([&](void* o) { rebaked.push_back(o); });
    CHECK(rebaked.empty());  // one pass only
}

TEST_CASE("light rebake epoch: after settle the baked light is already final, so nothing waits") {
    mc2::LightRebakeEpoch epoch;
    int a = 0;
    epoch.settle([](void*) {});
    CHECK_FALSE(epoch.defer(&a));
    int calls = 0;
    epoch.settle([&](void*) { ++calls; });
    CHECK(calls == 0);
}

TEST_CASE("light rebake epoch: mission unload starts the next mission empty and unsettled") {
    mc2::LightRebakeEpoch epoch;
    int a = 0, b = 0;
    epoch.defer(&a);
    epoch.settle([](void*) {});
    epoch.reset();
    CHECK(epoch.defer(&b));
    std::vector<void*> rebaked;
    epoch.settle([&](void* o) { rebaked.push_back(o); });
    REQUIRE(rebaked.size() == 1);
    CHECK(rebaked[0] == &b);
}

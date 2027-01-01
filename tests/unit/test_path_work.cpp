#include "doctest.h"
#include "../../mclib/path_work.h"
#include "../../mclib/open_heap.h"
#include <thread>

namespace {
struct Request {
    long enqueueFrame = 0;
    Request* prev = nullptr;
    Request* next = nullptr;
    bool player = false;
};
auto isPlayer = [](Request* rec) { return rec->player; };
}

TEST_CASE("PathWork/a goal closed in by standing units is replaced by the nearest cell the search reached") {
    struct Node { long flags = 0; };
    struct Grid { long height = 9, width = 9, maxWidth = 10, startR = 0, startC = 0, goalR = 6, goalC = 6; Node map[90]; } grid;
    constexpr long reached = 2, unit = 16;
    const auto nearest = [&] { return mc2::path_work::nearestReached(grid, reached, unit, 4); };
    for (long r = 0; r < 9; ++r)
        for (long c = 0; c < 9; ++c)
            if (r < 5 || c < 5 || r > 7 || c > 7)
                grid.map[r * 10 + c].flags = reached;
    CHECK(nearest() == -1);   // closed in by ground: no path, as before
    for (long i : {55, 56, 57, 65, 67, 75, 76, 77})
        grid.map[i].flags = unit;
    CHECK(nearest() == 46);   // (4,6), the first of the nearest ones
    grid.startR = 4, grid.startC = 6;
    CHECK(nearest() == -1);   // already as near as it gets: stay
}

TEST_CASE("PathWork/the off-map start area does not block the first step with the door the search closed again") {
    using namespace mc2::path_work;
    CHECK_FALSE(doorClosedForStep(0, true, true));
    CHECK_FALSE(doorClosedForStep(0, false, true));
    CHECK(doorClosedForStep(0, false, false));
    CHECK(doorClosedForStep(1, false, true));
    CHECK(doorClosedForStep(3, false, true));
    // Reopening the start area never waives a later closed door; an open door
    // remains traversable whether the start was inside or outside the map.
    for (bool offMap : {false, true}) {
        for (long step : {0L, 1L, 2L})
            CHECK_FALSE(doorClosedForStep(step, true, offMap));
        CHECK(doorClosedForStep(2, false, offMap));
    }
}

TEST_CASE("PathWork/empty zero cost exact threshold overshoot and next tick") {
    using namespace mc2::path_work;
    Request a, b;
    a.next = &b;
    b.prev = &a;
    CHECK(nextRequest<Request>(nullptr, 0, 0, isPlayer) == nullptr);
    CHECK(nextRequest(&a, 0, 0, isPlayer) == &a);
    CHECK(nextRequest(&b, 0, 0, isPlayer) == &b); // zero-cost request did not consume work
    CHECK(nextRequest(&b, kTickBudget - 1, 0, isPlayer) == &b);
    CHECK(nextRequest(&b, kTickBudget, 0, isPlayer) == nullptr);
    CHECK(nextRequest(&b, kTickBudget + 20000, 0, isPlayer) == nullptr);
    CHECK(nextRequest(&b, 0, 1, isPlayer) == &b); // next update uses a fresh delta
}

TEST_CASE("PathWork/player third opportunity bypasses budget with stable FIFO carry") {
    using namespace mc2::path_work;
    Request a, b, c, d;
    a.next = &b; b.prev = &a; b.next = &c; c.prev = &b; c.next = &d; d.prev = &c;
    b.player = d.player = true;
    auto* front = &a;
    auto* end = &d;
    CHECK(nextRequest(front, kTickBudget, 0, isPlayer) == nullptr);
    CHECK(nextRequest(front, kTickBudget, 1, isPlayer) == nullptr);
    auto* due = nextRequest(front, kTickBudget, 2, isPlayer);
    REQUIRE(due == &b);
    promote(front, end, due);
    CHECK(front == &b);
    CHECK(front->prev == nullptr);
    CHECK(a.next == &c);
    CHECK(c.prev == &a);
    CHECK(end == &d);
    // Pop b as the production manager does, then service the next due player.
    front = b.next; front->prev = nullptr;
    REQUIRE(nextRequest(front, kTickBudget + 100, 2, isPlayer) == &d);
    promote(front, end, &d);
    CHECK(front == &d);
    CHECK(end == &c);
    CHECK(c.next == nullptr);
    front = d.next; front->prev = nullptr;
    CHECK(front == &a);
    CHECK(front->next == &c);
    CHECK(nextRequest(front, 0, 3, isPlayer) == &a);
    promote(front, end, front);
    CHECK(front == &a);
}

TEST_CASE("PathWork/twelve player group obeys six solve cap across deadline cliff") {
    using namespace mc2::path_work;
    Request group[12];
    for (int i = 0; i < 12; ++i) {
        group[i].player = true;
        group[i].next = i < 11 ? &group[i + 1] : nullptr;
    }
    auto* front = group;
    for (long tick = 0; tick < 4; ++tick) {
        long served = 0;
        while (nextRequest(front, served * kTickBudget, tick, isPlayer, served)) {
            front = front->next;
            ++served;
        }
        CHECK(served == (tick < 2 ? 1 : tick == 2 ? 6 : 4));
        CHECK(nextRequest(group, 0, tick, isPlayer, 6) == nullptr);
    }
    CHECK(front == nullptr);
}

TEST_CASE("PathWork/counts real heap pops without diagnostic gates and isolates worker") {
    using namespace mc2::path_work;
    const auto before = expansions;
    mc2::OpenHeap heap(3);
    heap.insert({20, 0, 0, 0});
    heap.insert({10, 1, 0, 1});
    REQUIRE(popNode(heap).has_value());
    CHECK(expansions - before == 1);
    REQUIRE(popNode(heap).has_value());
    CHECK(expansions - before == 2);
    CHECK_FALSE(popNode(heap).has_value());
    CHECK(expansions - before == 2);
    std::uint64_t workerCount = 0;
    std::thread worker([&] {
        mc2::OpenHeap local(1);
        local.insert({1, 0, 0, 0});
        popNode(local);
        workerCount = expansions;
    });
    worker.join();
    CHECK(workerCount == 1);
    CHECK(expansions - before == 2);
}

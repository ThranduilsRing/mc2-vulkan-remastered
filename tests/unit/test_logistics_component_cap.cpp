// tests/unit/test_logistics_component_cap.cpp
//
// HUNT-027 01: the vehicle FIT loader must never write past components[53]. The loader itself needs FitIniFile and
// LogisticsData, so the bounded walk lives in logistics_component_cap.h and is proven here with a synthetic source.
#include "doctest.h"
#include "logistics_component_cap.h"

#include <vector>

using namespace mc2::logistics_cap;

namespace {
struct Run { int count; bool truncated; int maxIndexWritten; int calls; int slotMismatch; };

Run load(int startCount, int numItems, int validEvery) {
    std::vector<int> slots(kMaxComponents + 300, -1);
    int next = startCount;
    int calls = 0;
    int slotMismatch = 0;
    bool truncated = false;
    const int count = appendInventoryItems(startCount, 4, numItems, [&](int i, int slot) {
        ++calls;
        if (slot != next) ++slotMismatch;
        if ((i - 4) % validEvery != 0) return false;
        slots[next++] = i;
        return true;
    }, truncated);
    int maxIdx = -1;
    for (int k = 0; k < static_cast<int>(slots.size()); ++k)
        if (slots[k] >= 0) maxIdx = k;
    return {count, truncated, maxIdx, calls, slotMismatch};
}
}

TEST_CASE("component cap: pts 255 all valid stops at 54") {
    const Run r = load(0, 255, 1);
    CHECK(r.count == 54);
    CHECK(r.maxIndexWritten == 53);
    CHECK(r.truncated);
}

TEST_CASE("component cap: exactly 54 and 53 are not truncated") {
    const Run a = load(0, 54, 1);
    CHECK(a.count == 54);
    CHECK_FALSE(a.truncated);
    const Run b = load(0, 53, 1);
    CHECK(b.count == 53);
    CHECK_FALSE(b.truncated);
    CHECK(b.maxIndexWritten == 52);
}

TEST_CASE("component cap: count equals min(valid, 54) with gaps and a nonzero start") {
    const Run gaps = load(0, 255, 2);
    CHECK(gaps.count == 54);
    CHECK(gaps.maxIndexWritten == 53);
    const Run few = load(0, 255, 10);
    CHECK(few.count == 26);
    CHECK_FALSE(few.truncated);
    const Run pre = load(50, 255, 1);
    CHECK(pre.count == 54);
    CHECK(pre.maxIndexWritten == 53);
}

TEST_CASE("component cap: each item is handed its own consecutive slot (not all the start slot)") {
    const Run r = load(0, 10, 1);
    CHECK(r.slotMismatch == 0);
    const Run pre = load(3, 10, 2);
    CHECK(pre.slotMismatch == 0);
    CHECK(pre.count == 8);
}

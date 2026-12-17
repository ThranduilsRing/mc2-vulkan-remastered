// tests/unit/test_logistics_component_cap.cpp
//
// HUNT-027 01: the vehicle FIT loader must never write past components[53]. The loader itself needs FitIniFile and
// LogisticsData, so the bounded walk lives in logistics_component_cap.h and is proven here with a synthetic source.
#include "doctest.h"
#include "logistics_component_cap.h"

#include <vector>

using namespace mc2::logistics_cap;

namespace {
struct Run { int count; bool truncated; int maxIndexWritten; int calls; };

Run load(int startCount, int numItems, int validEvery) {
    std::vector<int> slots(kMaxComponents + 300, -1);
    int next = startCount;
    int calls = 0;
    bool truncated = false;
    const int count = appendInventoryItems(startCount, 4, numItems, [&](int i) {
        ++calls;
        if ((i - 4) % validEvery != 0) return false;
        slots[next++] = i;
        return true;
    }, truncated);
    int maxIdx = -1;
    for (int k = 0; k < static_cast<int>(slots.size()); ++k)
        if (slots[k] >= 0) maxIdx = k;
    return {count, truncated, maxIdx, calls};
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

// Match the production writer: its slot is the caller's count, not a second
// counter advanced by the test. The old by-value helper overwrites slot zero.
TEST_CASE("vehicle components: each valid item occupies its own slot") {
    for (const int start : {0, 2, 50}) {
        std::vector<int> slots(kMaxComponents + 1, -1);
        for (int i = 0; i < start; ++i) slots[i] = 1000 + i;
        long componentCount = start;
        bool truncated = false;
        componentCount = appendInventoryItems(componentCount, 4, 120, [&](int item) {
            if ((item - 4) % 3 != 0) return false;
            slots[componentCount] = item;
            return true;
        }, truncated);
        const int added = start == 50 ? 4 : 40;
        CHECK(componentCount == start + added);
        CHECK(truncated == (start == 50));
        for (int i = 0; i < start; ++i) CHECK(slots[i] == 1000 + i);
        for (int i = 0; i < added; ++i) CHECK(slots[start + i] == 4 + 3 * i);
        CHECK(slots[componentCount] == -1);
    }
}

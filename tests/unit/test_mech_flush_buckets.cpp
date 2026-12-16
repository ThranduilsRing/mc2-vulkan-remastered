#include "doctest.h"
#include <cstdint>
#include <map>
#include <random>
#include <vector>
#include "../../GameOS/gameos/mech_flush_buckets.h"

namespace {
using Ref = std::map<MechBucketKey, std::vector<uint32_t>>;

void checkAgainstMap(const std::vector<MechBucketEntry>& input) {
    Ref ref;
    for (const auto& e : input) ref[e.key].push_back(e.si);
    std::vector<MechBucketEntry> entries = input;
    std::vector<MechBucketRun> runs;
    groupMechBuckets(entries, runs);
    REQUIRE(runs.size() == ref.size());
    size_t r = 0, total = 0;
    for (const auto& [key, subs] : ref) {
        const MechBucketRun run = runs[r++];
        REQUIRE(run.count == subs.size());
        for (uint32_t k = 0; k < run.count; ++k) {
            const MechBucketEntry& e = entries[run.begin + k];
            CHECK(!(e.key < key));
            CHECK(!(key < e.key));
            CHECK(e.si == subs[k]);
        }
        total += run.count;
    }
    CHECK(total == entries.size());
}

// Emit entries in the flush loop order: ascending si, a distinct globalPacketIdx per packet within one submit.
std::vector<MechBucketEntry> randomInput(std::mt19937& rng, uint32_t submits) {
    std::vector<MechBucketEntry> v;
    for (uint32_t si = 0; si < submits; ++si) {
        const uint32_t type = rng() % 4u, first = type * 8u, packets = 1u + rng() % 6u;
        for (uint32_t p = 0; p < packets; ++p)
            v.push_back({{type, first + p, rng() % 3u, rng() % 2u}, si});
    }
    return v;
}
}

TEST_CASE("MechFlushBuckets: matches the std::map grouping on random input") {
    std::mt19937 rng(12345);
    for (int iter = 0; iter < 200; ++iter) checkAgainstMap(randomInput(rng, 1u + rng() % 60u));
}

TEST_CASE("MechFlushBuckets: zero and one submit") {
    checkAgainstMap({});
    std::mt19937 rng(7);
    checkAgainstMap(randomInput(rng, 1));
}

// ---- appendMechPacketTex: retained pool vs the old per-submit vector path ----
namespace {
// Verbatim copy of the pre-change per-submit loop (one fresh vector per submit).
std::vector<uint32_t> oldPacketTex(const std::vector<uint32_t>& slots, uint32_t numTextures, uint32_t slot0,
                                   const std::vector<uint32_t>& live, int* resolves) {
    std::vector<uint32_t> out;
    out.resize(slots.size(), 0);
    uint32_t lastSlot = 0, lastHandle = 0;
    for (uint32_t p = 0; p < slots.size(); ++p) {
        if (slots[p] == 0) {
            out[p] = slot0;
        } else if (slots[p] < numTextures) {
            if (slots[p] != lastSlot || !lastHandle) {
                lastSlot = slots[p];
                lastHandle = live[slots[p]];
                ++*resolves;
            }
            out[p] = lastHandle;
        }
    }
    return out;
}
}  // namespace

TEST_CASE("appendMechPacketTex matches the old per-submit vector path") {
    std::mt19937 rng(7);
    std::vector<uint32_t> pool;
    for (int frame = 0; frame < 200; ++frame) {
        pool.clear();   // retained capacity, cleared per flush
        const uint32_t submits = frame % 7 == 0 ? 0u : 1u + rng() % 40u;   // empty and large/small alternating frames
        std::vector<std::vector<uint32_t>> expect;
        std::vector<uint32_t> offsets;
        std::vector<int> expectResolves, gotResolves(submits, 0);
        for (uint32_t s = 0; s < submits; ++s) {
            const uint32_t n = rng() % 12u, numTex = rng() % 6u;
            std::vector<uint32_t> slots(n), live(8);
            for (auto& v : slots) v = rng() % 8u;               // includes slots >= numTex (stay 0)
            for (auto& v : live) v = (rng() % 3u) ? 100u + rng() % 50u : 0u;   // 0 = failed realization, retried
            const uint32_t slot0 = rng() % 2u ? 0u : 900u + s;  // zero handles included
            int oldRes = 0;
            expect.push_back(oldPacketTex(slots, numTex, slot0, live, &oldRes));
            expectResolves.push_back(oldRes);
            offsets.push_back(appendMechPacketTex(
                pool, n, numTex, slot0, [&](uint32_t p) { return slots[p]; },
                [&](uint32_t slot) { ++gotResolves[s]; return live[slot]; }));
        }
        for (uint32_t s = 0; s < submits; ++s) {
            for (uint32_t p = 0; p < expect[s].size(); ++p) CHECK(pool[offsets[s] + p] == expect[s][p]);
            CHECK(gotResolves[s] == expectResolves[s]);
        }
    }
}

TEST_CASE("appendMechPacketTex does not allocate after warm-up") {
    std::vector<uint32_t> pool;
    auto slotOf = [](uint32_t p) { return p % 4u; };
    auto resolve = [](uint32_t slot) { return 10u + slot; };
    for (int i = 0; i < 48; ++i) appendMechPacketTex(pool, 20, 4, 5, slotOf, resolve);
    const size_t cap = pool.capacity();
    const uint32_t* data = pool.data();
    for (int frame = 0; frame < 10; ++frame) {
        pool.clear();
        for (int i = 0; i < 48; ++i) appendMechPacketTex(pool, 20, 4, 5, slotOf, resolve);
        CHECK(pool.capacity() == cap);
        CHECK(pool.data() == data);
    }
}

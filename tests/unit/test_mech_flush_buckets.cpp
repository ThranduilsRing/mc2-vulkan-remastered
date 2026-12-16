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

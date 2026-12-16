#pragma once
// Mech batcher flush: group (BucketKey, submitIdx) pairs into draw buckets without a per-flush tree.
// Entries sorted by (key, si) reproduce std::map<BucketKey, std::vector<si>> iteration order exactly
// when each (key, si) pair is unique and si was pushed ascending.
#include <algorithm>
#include <cstdint>
#include <vector>

struct MechBucketKey {
    uint32_t typeLodIdx;
    uint32_t globalPacketIdx;
    uint32_t texHandle;
    uint32_t materialFlags;
    bool operator<(const MechBucketKey& o) const {
        if (typeLodIdx      != o.typeLodIdx)      return typeLodIdx      < o.typeLodIdx;
        if (globalPacketIdx != o.globalPacketIdx) return globalPacketIdx < o.globalPacketIdx;
        if (texHandle       != o.texHandle)       return texHandle       < o.texHandle;
        return materialFlags < o.materialFlags;
    }
};

struct MechBucketEntry {
    MechBucketKey key;
    uint32_t si;
};

struct MechBucketRun {
    uint32_t begin;   // first entry of the run
    uint32_t count;   // entries sharing one key
};

// Sort `entries` by (key, si) in place and rebuild `runs` (cleared, capacity kept).
inline void groupMechBuckets(std::vector<MechBucketEntry>& entries, std::vector<MechBucketRun>& runs) {
    std::sort(entries.begin(), entries.end(), [](const MechBucketEntry& a, const MechBucketEntry& b) {
        if (a.key < b.key) return true;
        if (b.key < a.key) return false;
        return a.si < b.si;
    });
    runs.clear();
    const uint32_t n = static_cast<uint32_t>(entries.size());
    for (uint32_t i = 0; i < n;) {
        uint32_t j = i + 1;
        while (j < n && !(entries[i].key < entries[j].key)) ++j;
        runs.push_back({i, j - i});
        i = j;
    }
}

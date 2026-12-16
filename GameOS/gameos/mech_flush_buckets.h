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

// Group `entries` (emitted in ascending si) by key: hash the keys to dense ids, sort only the distinct keys, then
// stable-scatter the entries into key order. Result: entries sorted by (key, si) and `runs` of equal keys (cleared,
// capacity kept). Cost is O(n) hashing + O(u log u) over the u distinct keys (a few dozen per flush), not O(n log n).
inline void groupMechBuckets(std::vector<MechBucketEntry>& entries, std::vector<MechBucketRun>& runs) {
    static std::vector<uint32_t> table;        // open addressing: slot -> distinct id + 1 (0 = empty)
    static std::vector<MechBucketKey> uniq;    // distinct keys in first-seen order
    static std::vector<uint32_t> ids, order, rankOf, cursor;
    static std::vector<MechBucketEntry> out;
    const uint32_t n = static_cast<uint32_t>(entries.size());
    runs.clear();
    if (n == 0u) return;
    uint32_t cap = 16u;
    while (cap < n * 2u) cap <<= 1;
    table.assign(cap, 0u);
    uniq.clear();
    ids.resize(n);
    const uint32_t mask = cap - 1u;
    for (uint32_t i = 0; i < n; ++i) {
        const MechBucketKey& k = entries[i].key;
        uint64_t h = ((static_cast<uint64_t>(k.typeLodIdx) << 32) | k.globalPacketIdx) * 0x9E3779B97F4A7C15ull;
        h ^= ((static_cast<uint64_t>(k.texHandle) << 32) | k.materialFlags) * 0xC2B2AE3D27D4EB4Full;
        h ^= h >> 29;
        uint32_t slot = static_cast<uint32_t>(h) & mask;
        for (;;) {
            const uint32_t t = table[slot];
            if (t == 0u) {
                uniq.push_back(k);
                table[slot] = static_cast<uint32_t>(uniq.size());
                ids[i] = static_cast<uint32_t>(uniq.size()) - 1u;
                break;
            }
            const MechBucketKey& u = uniq[t - 1u];
            if (u.typeLodIdx == k.typeLodIdx && u.globalPacketIdx == k.globalPacketIdx && u.texHandle == k.texHandle &&
                u.materialFlags == k.materialFlags) {
                ids[i] = t - 1u;
                break;
            }
            slot = (slot + 1u) & mask;
        }
    }
    const uint32_t u = static_cast<uint32_t>(uniq.size());
    order.resize(u);
    for (uint32_t d = 0; d < u; ++d) order[d] = d;
    std::sort(order.begin(), order.end(), [](uint32_t a, uint32_t b) { return uniq[a] < uniq[b]; });
    rankOf.resize(u);
    cursor.resize(u);
    for (uint32_t r = 0; r < u; ++r) {
        rankOf[order[r]] = r;
        runs.push_back({0u, 0u});
    }
    for (uint32_t i = 0; i < n; ++i) ++runs[rankOf[ids[i]]].count;
    uint32_t pos = 0;
    for (uint32_t r = 0; r < u; ++r) {
        runs[r].begin = pos;
        cursor[r] = pos;
        pos += runs[r].count;
    }
    out.resize(n);
    for (uint32_t i = 0; i < n; ++i) out[cursor[rankOf[ids[i]]]++] = entries[i];
    entries.swap(out);
}

// Append one submit's per-packet texture handles to the retained `pool` (grown by `packetCount` zeros) and return the
// offset of its first handle. slotOf(p) is packet p's texture slot, resolve(slot) the live handle for a slot >= 1.
// Slot 0 takes the per-actor `slot0Handle`; a slot >= numTextures stays 0. Adjacent packets sharing a slot reuse one
// resolve() call, but a failed (0) resolve is retried by the next packet. Offsets, not pointers: the pool may grow.
template <class SlotOf, class Resolve>
inline uint32_t appendMechPacketTex(std::vector<uint32_t>& pool, uint32_t packetCount, uint32_t numTextures,
                                    uint32_t slot0Handle, SlotOf slotOf, Resolve resolve) {
    const uint32_t offset = static_cast<uint32_t>(pool.size());
    pool.resize(pool.size() + packetCount, 0u);
    uint32_t lastSlot = 0, lastHandle = 0;
    for (uint32_t p = 0; p < packetCount; ++p) {
        const uint32_t slot = slotOf(p);
        if (slot == 0) {
            pool[offset + p] = slot0Handle;
        } else if (slot < numTextures) {
            if (slot != lastSlot || !lastHandle) {
                lastSlot = slot;
                lastHandle = resolve(slot);
            }
            pool[offset + p] = lastHandle;
        }
    }
    return offset;
}

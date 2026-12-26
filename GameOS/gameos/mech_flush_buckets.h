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

// The pool holds texture ASSET ids: slot 0 is the actor's paint asset, slots >= 1 the shape's material assets
// (GetTextureHandle). MechFlushFrame::collectRuns resolves every pool entry to its CPU texture exactly once; resolving
// here too fed a CPU handle back in as an asset id (an unrelated texture, or none: the run drew zero instances).
template <class Shape, class SlotOf>
inline uint32_t appendMechPacketAssets(std::vector<uint32_t>& pool, uint32_t packetCount, Shape& shape,
                                       uint32_t slot0Asset, SlotOf slotOf) {
    return appendMechPacketTex(pool, packetCount, static_cast<uint32_t>(shape.GetNumTextures()), slot0Asset, slotOf,
                               [&](uint32_t slot) { return static_cast<uint32_t>(shape.GetTextureHandle(slot)); });
}

// Calls draw(count, first) for each maximal run of instances in [first, first + count) whose `skip` byte is 0 (an empty
// mask skips nothing). The mech island uses it to keep shadow-only instances out of its depth and colour draws while
// the skin pass, the shadow casters and the RT movers still read the whole run.
template <class Draw>
inline void forEachDrawnInstanceRange(const std::vector<uint8_t>& skip, uint32_t count, uint32_t first, Draw&& draw) {
    if (skip.empty()) { if (count) draw(count, first); return; }
    uint32_t begin = first;
    const uint32_t end = first + count;
    for (uint32_t i = first; i <= end; ++i) {
        if (i < end && (i >= skip.size() || !skip[i])) continue;
        if (i > begin) draw(i - begin, begin);
        begin = i + 1;
    }
}

// Bone staging helpers. `Bone` has float row0..row3[4] (GpuMechBone). Msw/D/F are row-major 4x4, `e` the 12-float
// column-major shapeToWorld. Pure so the production path and the unit test share one implementation.

// Imported-GPU bone: F = Msw * D, F[liftIdx] += lift, columns of F packed into the rows.
// Start a frame in a retained vector: contents cleared, capacity kept; grows only when `want` exceeds it.
template <class V>
inline void beginMechRetained(V& v, size_t want) {
    v.clear();
    if (v.capacity() < want) v.reserve(want);
}

template <class Bone>
inline void packImportedMechBone(Bone& bone, const float* Msw, const float* D, float lift, int liftIdx) {
    float F[16];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            F[r*4+c] = Msw[r*4+0]*D[0*4+c] + Msw[r*4+1]*D[1*4+c]
                     + Msw[r*4+2]*D[2*4+c] + Msw[r*4+3]*D[3*4+c];
    F[liftIdx] += lift;
    bone.row0[0]=F[0]; bone.row0[1]=F[4]; bone.row0[2]=F[ 8]; bone.row0[3]=0.0f;
    bone.row1[0]=F[1]; bone.row1[1]=F[5]; bone.row1[2]=F[ 9]; bone.row1[3]=0.0f;
    bone.row2[0]=F[2]; bone.row2[1]=F[6]; bone.row2[2]=F[10]; bone.row2[3]=0.0f;
    bone.row3[0]=F[3]; bone.row3[1]=F[7]; bone.row3[2]=F[11]; bone.row3[3]=1.0f;
}

// Stock bone from one 12-float shapeToWorld.
template <class Bone>
inline void packStockMechBone(Bone& bone, const float* e) {
    bone.row0[0]=e[0]; bone.row0[1]=e[4]; bone.row0[2]=e[ 8]; bone.row0[3]=0.0f;
    bone.row1[0]=e[1]; bone.row1[1]=e[5]; bone.row1[2]=e[ 9]; bone.row1[3]=0.0f;
    bone.row2[0]=e[2]; bone.row2[1]=e[6]; bone.row2[2]=e[10]; bone.row2[3]=0.0f;
    bone.row3[0]=e[3]; bone.row3[1]=e[7]; bone.row3[2]=e[11]; bone.row3[3]=1.0f;
}

// Pad `stream` with identity bones until it holds boneOffset + numBones entries (the submit's block).
template <class Stream>
inline void padMechBonesIdentity(Stream& stream, size_t boneOffset, uint32_t numBones) {
    while (stream.size() < boneOffset + numBones) {
        typename Stream::value_type id{};
        id.row0[0]=1.f; id.row1[1]=1.f; id.row2[2]=1.f; id.row3[3]=1.f;
        stream.push_back(id);
    }
}

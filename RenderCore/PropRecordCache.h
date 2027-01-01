#pragma once
#include <cstddef>
#include <array>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

// tierOf must use snapshots taken immediately after each instance's advance:
// another instance (including a dynamic one) can share and move its state byte.
template<class Instance, size_t Tiers>
struct PropLodTierCache {
    std::vector<uint8_t> emitted;
    std::array<std::vector<Instance>, Tiers> tiers;

    template<class TierOf, class Retype>
    bool refresh(std::span<const Instance> store, bool rebound, TierOf tierOf, Retype retype) {
        std::bitset<Tiers> changed;
        bool snapshotsChanged = rebound || emitted.size() != store.size();
        if (snapshotsChanged) {
            changed.set();
        } else {
            for (size_t i = 0; i < store.size(); ++i) {
                const uint8_t previous = emitted[i];
                const uint8_t next = tierOf(i);
                if (previous == next) continue;
                snapshotsChanged = true;
                if (previous < Tiers) changed.set(previous);
                if (next < Tiers) changed.set(next);
            }
        }
        if (!snapshotsChanged) return false;
        emitted.resize(store.size());
        for (size_t tier = 0; tier < Tiers; ++tier)
            if (changed[tier]) tiers[tier].clear();
        for (size_t i = 0; i < store.size(); ++i) {
            const uint8_t tier = tierOf(i);
            emitted[i] = tier;
            // Out-of-range snapshots are emitted directly (LOD blend bands).
            if (tier < Tiers && changed[tier]) tiers[tier].push_back(retype(store[i], tier));
        }
        return true;
    }
};

// Rebuild the ordered feed in place. Unchanged blocks already contain exactly
// the bytes the consumer needs; changed blocks and new tails are copied normally.
template<class Instance>
bool appendPropFeed(std::vector<Instance>& flat, size_t& cursor, std::span<const Instance> next) {
    static_assert(std::is_trivially_copyable_v<Instance>);
    const size_t available = flat.size() - cursor;
    const size_t reuse = available < next.size() ? available : next.size();
    const bool changed = reuse && std::memcmp(flat.data() + cursor, next.data(), reuse * sizeof(Instance)) != 0;
    if (changed)
        std::memcpy(flat.data() + cursor, next.data(), reuse * sizeof(Instance));
    if (reuse < next.size()) flat.insert(flat.end(), next.begin() + reuse, next.end());
    cursor += next.size();
    return changed || reuse < next.size();
}

struct PropRecordCacheKey {
    uint64_t scene = 0, material = 0, resource = 0;
    bool operator==(const PropRecordCacheKey&) const = default;
};

// Packet ranges stay fixed while actor counts and their instance bases change.
template<class Run, class Command, size_t Lists>
void patchPropRun(Run& run, std::vector<Command> (&commands)[Lists],
                  const uint32_t* listStart, uint32_t first, uint32_t count) {
    auto& [runFirst, runCount, ranges, padding] = run;
    if (runFirst == first && runCount == count) return;
    runFirst = first;
    runCount = count;
    for (size_t list = 0; list < Lists; ++list) {
        const auto begin = ranges[list][0] - listStart[list];
        for (uint32_t p = begin; p < begin + ranges[list][1]; ++p) {
            commands[list][p].firstInstance = first;
            commands[list][p].instanceCount = count;
        }
    }
}

struct PropInstanceRun {
    uint32_t typeID, first, count;
};

template<class Instance>
void collectPropInstanceRuns(std::span<const Instance> instances, std::vector<PropInstanceRun>& runs) {
    runs.clear();
    for (uint32_t first = 0; first < instances.size();) {
        const uint32_t type = instances[first].typeID;
        uint32_t end = first + 1;
        while (end < instances.size() && instances[end].typeID == type) ++end;
        runs.push_back({type, first, end - first});
        first = end;
    }
}

// Draw metadata depends on ordered type runs, not transforms, light indices,
// tint or fog. Keep its generation separate from the full instance upload.
struct PropTypeGeneration {
    uint64_t generation = 0, topology = 0;
    std::vector<uint64_t> runTypes;
    std::vector<uint32_t> runCounts;
    struct TypeIdentity { uint64_t operator()(uint32_t type) const { return type; } };

    template<class Instance, class Identity = TypeIdentity>
    uint64_t update(std::span<const Instance> instances, Identity identity = {}) {
        std::vector<PropInstanceRun> runs;
        collectPropInstanceRuns(instances, runs);
        return updateRuns(runs, identity);
    }

    template<class Identity = TypeIdentity>
    uint64_t updateRuns(std::span<const PropInstanceRun> runs, Identity identity = {}) {
        bool topologyChanged = topology == 0 || runTypes.size() != runs.size();
        bool populationChanged = runCounts.size() != runs.size();
        runTypes.resize(runs.size());
        runCounts.resize(runs.size());
        for (size_t i = 0; i < runs.size(); ++i) {
            // An identity that takes the run also sees its instances' side; one that takes the type alone is unchanged.
            uint64_t key;
            if constexpr (std::is_invocable_v<Identity, const PropInstanceRun&>) key = identity(runs[i]);
            else key = identity(runs[i].typeID);
            topologyChanged |= runTypes[i] != key;
            populationChanged |= runCounts[i] != runs[i].count;
            runTypes[i] = key;
            runCounts[i] = runs[i].count;
        }
        if (topologyChanged) ++topology;
        if (topologyChanged || populationChanged) ++generation;
        return generation;
    }
};

// The final feed includes visibility, transient props and camera-selected LODs.
// Registry generation alone cannot identify its contents. Compare exactly (no
// hash collisions), and copy only when the published instance bytes change.
struct PropInstanceGeneration {
    uint64_t generation = 0, registry = 0;
    std::vector<std::byte> bytes;

    uint64_t update(uint64_t registryGeneration, std::span<const std::byte> next) {
        if (generation == 0 || registry != registryGeneration || bytes.size() != next.size() ||
            (!next.empty() && std::memcmp(bytes.data(), next.data(), next.size()) != 0)) {
            bytes.assign(next.begin(), next.end());
            registry = registryGeneration;
            ++generation;
        }
        return generation;
    }
};

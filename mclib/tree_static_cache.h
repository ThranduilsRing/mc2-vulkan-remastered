#pragma once
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../RenderCore/gpu_abi/GpuStaticPropInstance.h"

// Per-mission caches of the static tree path. endMission() runs when the tree appearance types are destroyed (their shapes are freed).
class TreeStaticCaches {
public:
    // Footprint radius by shape address. A later mission can allocate another model at the same address.
    template <class Key, class Compute>
    float rootRadius(Key key, Compute compute) {
        if (const auto it = radius_.find(reinterpret_cast<const void*>(key)); it != radius_.end()) { const auto& [cachedKey, cachedRadius] = *it; return cachedRadius; }
        return radius_[reinterpret_cast<const void*>(key)] = compute();
    }
    // Decoration offset of the mission resource, read once per mission name.
    template <class Load>
    float decorationOffset(std::string_view mission, Load load) {
        if (!decorationLoaded_ || decorationMission_ != mission) {
            decorationLoaded_ = true;
            decorationMission_.assign(mission);
            decorationOffset_ = load();
        }
        return decorationOffset_;
    }
    void endMission() { radius_.clear(); decorationLoaded_ = false; undergrowth = 0; plantSources.clear(); }
    unsigned undergrowth = 0;   // small plants placed on this map so far (tree_undergrowth.h)
    // One healthy tree of each model on this map, to make small plants of: its rows and where it stands.
    struct PlantSource { const void* type; bool conifer; float x, y, foot, tall; std::vector<GpuStaticPropInstance> rows; };
    std::vector<PlantSource> plantSources;
private:
    std::unordered_map<const void*, float> radius_;
    std::string decorationMission_;
    float decorationOffset_ = 0.0f;
    bool decorationLoaded_ = false;
};

// The process-wide instance used by bdactor_tree_static.cpp and TreeAppearanceType::destroy().
TreeStaticCaches& treeStaticCaches();

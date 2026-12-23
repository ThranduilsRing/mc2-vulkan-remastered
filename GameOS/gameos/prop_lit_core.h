#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace mc2tex { std::vector<uint8_t> boxDownsampleR8(const std::vector<uint8_t>& src, uint32_t width, uint32_t height); }

// WINDOWS-1221: a building's lit-window core is a "LitWin_" leaf the original draws untextured in the building's window colour,
// seen through the holes of its wall texture. BUILDING-GLASS-1 (vegetation_cutout.h) fills those holes with dark glass, which
// hides the core, so color_prop_tier1 lights that glass at night for the leaves that carry this bit.
namespace mc2::prop_lit_core {

// GpuStaticPropInstance.flags bit 8: a body leaf of a building whose lit-window core has its lights on.
inline constexpr uint32_t kInstanceFlag = 1u << 8;

// The core itself is a window leaf, lit by its own vertex tags, so only the other leaves of the building take the bit.
// An alpha-test leaf (instance bit 2) never takes it: shadow_prop.vert reads every bit above 7 of such a leaf as the forest bake
// (a lower shadow cutoff), so the two uses of bit 8 may not meet on one leaf.
constexpr uint32_t leafFlag(bool buildingHasLitCore, bool leafIsWindow, bool leafIsAlphaTest) {
    return buildingHasLitCore && !leafIsWindow && !leafIsAlphaTest ? kInstanceFlag : 0u;
}

// The night glass is known from a picture of its own: no colour or alpha of the albedo can make it glow. A bucket array whose
// layers hold filled glass (vegetation_cutout.h fillEnclosedGlassHoles) gets one extra RGBA8 layer per such layer, after all
// albedo layers: R = the glass fraction (255 filled, box-filtered through every mip), G/B = the owner albedo layer (low, high
// byte, the same in every texel and mip), A = 255. Albedo layers, cooked BC7 buckets and layers without glass are unchanged.
inline constexpr int32_t kNoGlassLayer = -1;

// The fragment half of the packet row (prop_packet_vk.slang coverageFringePass) carries the fringe bit in bit 0 and the mask
// layer + 1 above it, so the packet brings its mask layer without a new row field, descriptor or varying. 0 above = no mask.
constexpr int32_t packFringeGlass(int32_t fringe, int32_t glassLayer) {
    return (fringe & 1) | ((glassLayer < 0 ? 0 : glassLayer + 1) << 1);
}
constexpr int32_t fringeOf(int32_t packed) { return packed & 1; }
constexpr int32_t glassLayerOf(int32_t packed) { return (packed >> 1) - 1; }

constexpr uint32_t glassMipExtent(uint32_t size, uint32_t level) { return std::max(size >> level, 1u); }

// levels: an RGBA8 array of `albedoLayers` layers of width x height, every mip. masks[k]: the level-0 glass mask (width*height)
// of albedo layer k, empty for no glass. Appends a mask layer per glass layer to every level and returns the mask layer of each
// albedo layer (kNoGlassLayer for none); the caller's layer count becomes albedoLayers + the glass layers.
inline std::vector<int32_t> appendGlassMaskLayers(std::vector<std::vector<uint8_t>>& levels, uint32_t width, uint32_t height,
                                                  uint32_t albedoLayers, std::vector<std::vector<uint8_t>> masks) {
    std::vector<int32_t> maskLayer(albedoLayers, kNoGlassLayer);
    std::vector<uint32_t> owners;
    for (uint32_t k = 0; k < albedoLayers && k < masks.size(); ++k)
        if (masks[k].size() == static_cast<size_t>(width) * height && std::any_of(masks[k].begin(), masks[k].end(), [](uint8_t v) { return v != 0; })) {
            maskLayer[k] = static_cast<int32_t>(albedoLayers + owners.size());
            owners.push_back(k);
        }
    for (uint32_t lvl = 0; lvl < levels.size() && !owners.empty(); ++lvl) {
        const uint32_t lw = glassMipExtent(width, lvl), lh = glassMipExtent(height, lvl);
        std::vector<uint8_t>& level = levels[lvl];
        for (uint32_t k : owners) {
            const std::vector<uint8_t>& m = masks[k];
            const size_t at = level.size();
            level.resize(at + m.size() * 4u);
            for (size_t i = 0; i < m.size(); ++i) {
                uint8_t* t = &level[at + i * 4u];
                t[0] = m[i]; t[1] = static_cast<uint8_t>(k & 255u); t[2] = static_cast<uint8_t>(k >> 8); t[3] = 255;
            }
        }
        if (lvl + 1u < levels.size())
            for (uint32_t k : owners) masks[k] = mc2tex::boxDownsampleR8(masks[k], lw, lh);
    }
    return maskLayer;
}

// The mask layer of each albedo layer read back from an array (a cached one): the same answer appendGlassMaskLayers gave the
// fresh bake. Empty when the layers past albedoLayers are not a valid mask set.
inline std::vector<int32_t> glassMaskLayersOf(const std::vector<std::vector<uint8_t>>& levels, uint32_t width, uint32_t height,
                                              uint32_t layers, uint32_t albedoLayers) {
    std::vector<int32_t> maskLayer(albedoLayers, kNoGlassLayer);
    const size_t layerBytes = static_cast<size_t>(width) * height * 4u;
    if (levels.empty() || layers < albedoLayers || levels[0].size() != layerBytes * layers) return {};
    int64_t previous = -1;   // the bake appends owners in ascending order
    for (uint32_t l = albedoLayers; l < layers; ++l) {
        const uint8_t* t = &levels[0][l * layerBytes];
        const uint32_t owner = t[1] | (static_cast<uint32_t>(t[2]) << 8);
        if (owner >= albedoLayers || static_cast<int64_t>(owner) <= previous) return {};
        maskLayer[owner] = static_cast<int32_t>(l);
        previous = owner;
    }
    return maskLayer;
}

} // namespace mc2::prop_lit_core

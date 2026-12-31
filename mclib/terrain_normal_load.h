#pragma once
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace mc2::terrain {
// Why a detail-layer stack cannot become one array: the first layer that is not square, has no full mip chain down to 1 pixel,
// or differs from layer 0 in size or format. Layer needs width, height, vkFormat and mipCount. text names the numbers a modder
// must fix; nullopt = no mismatch found (the array refused it for another reason).
struct LayerMismatch { std::size_t index; std::string text; };
template<class Layer>
std::optional<LayerMismatch> firstLayerMismatch(std::span<const Layer> layers) {
    if (layers.empty()) return std::nullopt;
    const auto chain = [](int edge) { int levels = 1; for (; edge > 1; edge >>= 1) ++levels; return levels; };
    const auto& first = layers.front();
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto& l = layers[i];
        const bool same = l.width == first.width && l.height == first.height && l.vkFormat == first.vkFormat;
        if (l.width > 0 && l.width == l.height && l.mipCount == chain(l.width) && same) continue;
        std::string why = std::to_string(l.width) + "x" + std::to_string(l.height) + ", format " + std::to_string(l.vkFormat) +
                          ", " + std::to_string(l.mipCount) + " mips";
        if (l.width != l.height) why += "; a layer must be square";
        else if (l.mipCount != chain(l.width)) why += "; a layer needs " + std::to_string(chain(l.width)) + " mips (down to 1x1)";
        if (!same) why += "; layer 0 is " + std::to_string(first.width) + "x" + std::to_string(first.height) + ", format " +
                          std::to_string(first.vkFormat) + " and every layer must match it";
        return LayerMismatch{i, std::move(why)};
    }
    return std::nullopt;
}

// Layer 2's original alpha is simulation data, even when the GPU uses BC7.
// Displacement TGAs have no consumer and must never gate normal textures.
template<class LoadTga>
bool loadNormalSources(bool cooked, LoadTga loadTga) {
    if (cooked) return loadTga(2);
    for (int mat = 0; mat < 9; ++mat)
        if (!loadTga(mat)) return false;
    return true;
}
// GRASS-GROUND-NORMAL / TERRAIN-NORMAL-UNIFORM: the cooked grass layer (slot 1, MAT_LAYER_GRASS) prefers the top-down turf normal
// (tools/mc2texcook/cook_grass_turf.py) and the dirt layer (slot 2, MAT_LAYER_DIRT) prefers the sand/gravel normal
// (tools/mc2texcook/cook_dirt_sand.py, the stock dirt normal is nearly flat), each unless a mod replaces that slot's matN_normal.
// A replacement the array rejects (another size or format) falls back to the slots' own sidecars. load(mat, alt) -> optional
// layer; accept(layers) composes the array. Returns whether the array was accepted.
inline constexpr const char* kGrassTurfSource = "data/terrain_layers/grass_turf_normal.tga";  // loads its .ktx2 sidecar
inline constexpr const char* kDirtSandSource = "data/terrain_layers/dirt_sand_normal.tga";    // loads its .ktx2 sidecar
// Layer 6 (MAT_LAYER_FOREST) is the optional under-forest ground (tools/mc2texcook/cook_forest_floor.py): `out` may hold a 7th slot,
// loaded through load(6, true) only; when absent or rejected by the array the array keeps its six layers (the shader checks the depth).
inline constexpr const char* kForestFloorSource = "data/terrain_layers/forest_floor_normal.tga";  // loads its .ktx2 sidecar
// Layer 7 (MAT_LAYER_SAND) is the optional beach sand (tools/mc2texcook/cook_beach_sand.py): RGB = normal, A = grain luma. It stacks on the
// forest layer (the array is contiguous), so it is only taken when layer 6 loaded; absent -> the shader keeps the dirt relief on the beach.
inline constexpr const char* kBeachSandSource = "data/terrain_layers/beach_sand_normal.tga";  // loads its .ktx2 sidecar
inline constexpr std::size_t kRequiredNormalLayers = 6;
inline int snowLayerBase = -1;   // MC2_SNOW_LOOK: where the loaded snow layers start in the detail-normal array; -1 = not loaded
inline bool snowMeltLayer = false;   // the melt-time map (snow_melt_map.h) lies behind them, at snowLayerBase + 3
template<class Layer, class Load, class Accept>
bool loadCookedNormals(std::span<Layer> out, bool grassModded, bool dirtModded, Load load, Accept accept) {
    bool alt = false;
    const std::size_t required = out.size() < kRequiredNormalLayers ? out.size() : kRequiredNormalLayers;
    for (std::size_t mat = 0; mat < required; ++mat) {
        const bool want = (mat == 1 && !grassModded) || (mat == 2 && !dirtModded);
        auto layer = want ? load(static_cast<int>(mat), true) : decltype(load(0, false)){};
        if (layer) alt = true;
        else layer = load(static_cast<int>(mat), false);
        if (!layer) return false;
        out[mat] = std::move(*layer);
    }
    bool forest = false;
    if (out.size() > kRequiredNormalLayers) {
        auto layer = load(static_cast<int>(kRequiredNormalLayers), true);
        if (layer) { out[kRequiredNormalLayers] = std::move(*layer); forest = true; }
    }
    bool beach = false;
    if (forest && out.size() > kRequiredNormalLayers + 1) {
        auto layer = load(static_cast<int>(kRequiredNormalLayers + 1), true);
        if (layer) { out[kRequiredNormalLayers + 1] = std::move(*layer); beach = true; }
    }
    // The three MC2_SNOW_LOOK layers (patch cover, crust, lumps), appended after main's when `out` has room. load() knows them by
    // the slots of `out` behind the sand; the shader learns where they landed from snowLayerBase, never from a fixed number.
    snowLayerBase = -1;
    snowMeltLayer = false;
    if (beach && out.size() > kRequiredNormalLayers + 4) {
        constexpr std::size_t first = kRequiredNormalLayers + 2;
        auto cover = load(static_cast<int>(first), true);
        auto crust = cover ? load(static_cast<int>(first + 1), true) : decltype(cover){};
        auto lumps = crust ? load(static_cast<int>(first + 2), true) : decltype(cover){};
        if (cover && crust && lumps) {
            out[first] = std::move(*cover); out[first + 1] = std::move(*crust); out[first + 2] = std::move(*lumps);
            if (out.size() > first + 3)
                if (auto melt = load(static_cast<int>(first + 3), true)) {
                    out[first + 3] = std::move(*melt);
                    if (accept(std::span<const Layer>(out.data(), first + 4))) { snowLayerBase = static_cast<int>(first); snowMeltLayer = true; return true; }
                }
            if (accept(std::span<const Layer>(out.data(), first + 3))) { snowLayerBase = static_cast<int>(first); return true; }
        }
    }
    if (beach && accept(std::span<const Layer>(out.data(), kRequiredNormalLayers + 2))) return true;
    if (forest && accept(std::span<const Layer>(out.data(), kRequiredNormalLayers + 1))) return true;
    if (accept(std::span<const Layer>(out.data(), required))) return true;
    if (!alt) return false;
    for (std::size_t mat = 1; mat <= 2 && mat < out.size(); ++mat) {
        auto own = load(static_cast<int>(mat), false);
        if (!own) return false;
        out[mat] = std::move(*own);
    }
    return accept(std::span<const Layer>(out.data(), required));
}
inline void copyDisplacementAlpha(std::span<const unsigned char> rgba,
                                  std::span<unsigned char> alpha) {
    for (std::size_t i = 0; i < alpha.size(); ++i) alpha[i] = rgba[i * 4 + 3];
}
}

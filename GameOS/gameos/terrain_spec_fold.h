#pragma once
// PERF-54 B F2 exact fold: the main-view terrain spec key folds the cement branch (useCement) and/or the shoreline branches
// (shorelineOn, shorelineHasMask) to 0 ONLY when no patch drawn this frame can read them. Pure and game-free so the decision is
// unit-tested; the island builds a SpecFoldMap once per field version and asks it about the frame's drawn patches.
//
// Conservative by construction (brief 153 MUST-FIX a): unknown data never folds.
//  - cement: any non-zero cement word in the patch's vertex rect, dilated for the neighbour / diagonal-connect reads
//    (terrain_tier1.frag cement block reads ctX+-1, ctY+-1) and the geomorph / edge-stitch coarser samples.
//  - shoreline: every shoreline-gated term in terrain_tier1.frag / terrain_tier1_baked.frag.slang / terrain_detail_clamp.slang
//    is bounded by the height above the water: seabed ripple depth > 0, sand aboveS < 8, mv_waterRun aboveWater < 48,
//    foam aboveWater < 1, wet/foam band aboveWater < 0.4 * reach, detail clamp run < reach, coast-dry mottle horiz < GM_COAST_DRY_WU
//    with horiz >= aboveW * 4/3 wherever the mottle is non-zero (slopeClean needs |n.z| > 0.80). The patch folds only when its
//    lowest drawn z (base heights, the 4x visual bake, minus the skirt pull-down) clears the water by more than all of them.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mdspan>
#include <span>
#include <vector>

namespace mc2::terrain {

// DRAFT: verify both terrain fragment shaders (GLSL + baked Slang) against these bounds; any new shoreline term must raise them.
inline constexpr float kShoreCoastDryWU = 400.0f;      // GM_COAST_DRY_WU (terrain_tier1.frag:132, baked .slang:134)
inline constexpr float kShoreMottleSlopeRatio = 4.0f / 3.0f; // min n.z / sin(slope) with slopeClean > 0 (|n.z| > 0.80)
inline constexpr float kShoreWaterRunWU = 0.4f * 120.0f; // mv_waterRun window for shorelineOn == 1 (frag:851)
inline constexpr float kShoreSandWU = 8.0f;              // sand band aboveS < 8 (frag:588)
inline constexpr float kShoreSafetyWU = 16.0f;           // DRAFT: slack for float / interpolation; lane may tighten after census

// Height above the water below which a shoreline-gated term can change the pixel.
inline float shoreAffectedHeight(float wetRun, float foamRun, float edgeJitter) {
    const float reach = std::max(wetRun, foamRun) + std::fabs(edgeJitter);
    float h = std::max({kShoreCoastDryWU / kShoreMottleSlopeRatio, kShoreWaterRunWU, kShoreSandWU, reach, 0.4f * reach});
    return h + kShoreSafetyWU;
}

struct SpecFoldMap {
    int32_t side = 0;                 // vertices per map edge (mapSide)
    int32_t block = 8;                // vertices per min-height block edge
    int32_t blocks = 0;               // blocks per edge
    bool cementKnown = false;         // cement words present and sized as whole mapSide^2 planes
    bool heightKnown = false;         // base heights present and sized mapSide^2
    bool visualKnown = false;         // 4x visual bake present (visualSide == (side-1)*4+1)
    std::vector<uint32_t> cementSat;  // (side+1)^2 summed-area table of "any plane non-zero" per vertex
    std::vector<float> blockMinZ;     // blocks^2: min over base + visual heights in the block (one-vertex overlap with neighbours)
    uint64_t cementVersion = UINT64_MAX, heightVersion = UINT64_MAX, visualVersion = UINT64_MAX;
};

// cementWords: every plane of mapSide^2 words the island uploads (cementBytes / 4 words); a size that is not a whole number of
// planes leaves cementKnown false. visual: visualSide^2 floats or null.
inline SpecFoldMap buildSpecFoldMap(int32_t side, std::span<const uint32_t> cementWords, std::span<const float> heights,
                                    const float* visual, int32_t visualSide) {
    SpecFoldMap m;
    if (side <= 1) return m;
    m.side = side;
    const size_t plane = static_cast<size_t>(side) * static_cast<size_t>(side);
    if (cementWords.size() >= plane && cementWords.size() % plane == 0) {
        m.cementKnown = true;
        const size_t planes = cementWords.size() / plane;
        const size_t w = static_cast<size_t>(side) + 1;
        m.cementSat.assign(w * w, 0u);
        for (int32_t y = 0; y < side; ++y) {
            uint32_t row = 0;
            for (int32_t x = 0; x < side; ++x) {
                bool any = false;
                for (size_t p = 0; p < planes && !any; ++p) any = cementWords[p * plane + static_cast<size_t>(x) + static_cast<size_t>(y) * side] != 0u;
                row += any ? 1u : 0u;
                m.cementSat[(y + 1) * w + (x + 1)] = m.cementSat[y * w + (x + 1)] + row;
            }
        }
    }
    if (heights.size() == plane) {
        m.heightKnown = true;
        m.blocks = (side - 1 + m.block - 1) / m.block;
        m.blockMinZ.assign(static_cast<size_t>(m.blocks) * m.blocks, std::numeric_limits<float>::infinity());
        m.visualKnown = visual && visualSide == (side - 1) * 4 + 1;
        for (int32_t by = 0; by < m.blocks; ++by)
            for (int32_t bx = 0; bx < m.blocks; ++bx) {
                float mn = std::numeric_limits<float>::infinity();
                const int32_t x0 = bx * m.block, y0 = by * m.block;
                const int32_t x1 = std::min(x0 + m.block, side - 1);
                const int32_t y1 = std::min(y0 + m.block, side - 1);
                for (int32_t y = y0; y <= y1; ++y)
                    for (int32_t x = x0; x <= x1; ++x) {
                        const float h = heights[static_cast<size_t>(x) + static_cast<size_t>(y) * side];
                        mn = std::isfinite(h) ? std::min(mn, h) : -std::numeric_limits<float>::infinity();
                    }
                if (m.visualKnown)
                    for (int32_t y = y0 * 4; y <= y1 * 4; ++y)
                        for (int32_t x = x0 * 4; x <= x1 * 4; ++x) {
                            const float h = visual[static_cast<size_t>(x) + static_cast<size_t>(y) * visualSide];
                            mn = std::isfinite(h) ? std::min(mn, h) : -std::numeric_limits<float>::infinity();
                        }
                m.blockMinZ[static_cast<size_t>(by) * m.blocks + bx] = mn;
            }
    }
    return m;
}

// One drawn patch in vertex space: [x0, x1] x [y0, y1] inclusive (blockOrigin .. blockOrigin + quadCount).
struct FoldPatch {
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int32_t lodStep = 1;
    int32_t visualMode = 0;  // != 0: displaced by the 4x visual bake
    float skirtDepth = 0.0f; // skirt strips pull the edge down by this many world units
};

// Cement words a patch's pixels can read: its rect dilated by the neighbour/diag read (1) and the coarser geomorph/stitch stride.
inline bool patchMayReadCement(const SpecFoldMap& m, const FoldPatch& p) {
    if (!m.cementKnown) return true;
    const int32_t pad = 1 + 2 * std::max(p.lodStep, 1);  // DRAFT: geomorph/edge-stitch reach; lane confirms against the vert shader
    const int32_t x0 = std::clamp(std::min(p.x0, p.x1) - pad, 0, m.side - 1);
    const int32_t x1 = std::clamp(std::max(p.x0, p.x1) + pad, 0, m.side - 1);
    const int32_t y0 = std::clamp(std::min(p.y0, p.y1) - pad, 0, m.side - 1);
    const int32_t y1 = std::clamp(std::max(p.y0, p.y1) + pad, 0, m.side - 1);
    const size_t w = static_cast<size_t>(m.side) + 1;
    const std::mdspan<const uint32_t, std::dextents<size_t, 2>> sat(m.cementSat.data(), w, w);  // [row, col]
    const uint32_t n = sat[y1 + 1, x1 + 1] - sat[y0, x1 + 1] - sat[y1 + 1, x0] + sat[y0, x0];
    return n != 0u;
}

inline bool patchMayReadShore(const SpecFoldMap& m, const FoldPatch& p, float waterElev, float affectedHeight) {
    if (!m.heightKnown || !std::isfinite(waterElev) || !std::isfinite(affectedHeight)) return true;
    if (p.visualMode != 0 && !m.visualKnown) return true;  // displaced by data we did not see
    const int32_t pad = 2 * std::max(p.lodStep, 1);
    const int32_t x0 = std::clamp(std::min(p.x0, p.x1) - pad, 0, m.side - 1);
    const int32_t x1 = std::clamp(std::max(p.x0, p.x1) + pad, 0, m.side - 1);
    const int32_t y0 = std::clamp(std::min(p.y0, p.y1) - pad, 0, m.side - 1);
    const int32_t y1 = std::clamp(std::max(p.y0, p.y1) + pad, 0, m.side - 1);
    const int32_t last = m.blocks - 1;
    float mn = std::numeric_limits<float>::infinity();
    for (int32_t by = std::min(y0 / m.block, last); by <= std::min(y1 / m.block, last); ++by)
        for (int32_t bx = std::min(x0 / m.block, last); bx <= std::min(x1 / m.block, last); ++bx)
            mn = std::min(mn, m.blockMinZ[static_cast<size_t>(by) * m.blocks + bx]);
    mn -= std::max(p.skirtDepth, 0.0f);
    return !(mn - waterElev > affectedHeight);  // NaN / -inf => may read
}

struct FrameFoldFlags {
    uint32_t patches = 0, cementPatches = 0, shorePatches = 0;
    bool anyCement() const { return cementPatches != 0; }
    bool anyShore() const { return shorePatches != 0; }
};

// OR over every patch drawn by the MAIN view this frame. Never optimistic: an unknown answer counts as "reads it".
inline FrameFoldFlags foldFlagsForFrame(const SpecFoldMap& m, std::span<const FoldPatch> drawn, float waterElev, float affectedHeight) {
    FrameFoldFlags f;
    for (const auto& p : drawn) {
        ++f.patches;
        f.cementPatches += patchMayReadCement(m, p) ? 1u : 0u;
        f.shorePatches += patchMayReadShore(m, p, waterElev, affectedHeight) ? 1u : 0u;
    }
    return f;
}

struct FoldChoice {
    bool cement = false;    // fold useCement to 0
    bool shoreline = false; // fold shorelineOn and shorelineHasMask to 0
    bool any() const { return cement || shoreline; }
};

// The main view only: reflection/planar targets keep their own key untouched (brief 153 MUST-FIX b). An empty frame never folds
// (nothing proves it safe and nothing gains from it).
inline FoldChoice chooseFold(const FrameFoldFlags& f, bool gateOn, bool mainView) {
    if (!gateOn || !mainView || f.patches == 0) return {};
    return {!f.anyCement(), !f.anyShore()};
}

// The key-side UBO copy only: the frame UBO the shaders read keeps its real values (a generic fallback on a spec miss then still
// renders cement/shoreline from the UBO, and with no drawn patch reading them both paths agree).
template<class Ubo> Ubo foldedKeyInputs(Ubo u, FoldChoice c) {
    if (c.cement) u.useCement = 0;
    if (c.shoreline) { u.shorelineOn = 0; u.shorelineHasMask = 0; }
    return u;
}

} // namespace mc2::terrain

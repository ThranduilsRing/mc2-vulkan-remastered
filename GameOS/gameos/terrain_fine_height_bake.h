// Terrain-owned filtered visual height field for the fragment's fine-normal fetch.
// terrain_tier1.frag evaluates cliffVisualHeight(p) 16 times per fragment; the value is camera independent,
// so it is baked once per bake version: out[(y + 1) * (V + 2) + (x + 1)] = cliffVisualHeight(raw, x, y) for
// x, y in -1..V (a one-cell apron; each tap clamps to the bake exactly like cliffRawHeight in the shader).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include "scanned_cliff.h"

namespace terrain_fine_height {
#include "../../shaders/vulkan/include/terrain_cliff_surface.glsl"

inline size_t apronCount(int side) { return static_cast<size_t>(side + 2) * static_cast<size_t>(side + 2); }

// terrain_hires_near_vs.slang reads the apron without a bounds test: its fine vertices are clamped to [0, (mapSide-1)*4]
// and cliffFineGrad steps one beyond, so the grid must be exactly (mapSide-1)*4+1 wide for every read to land in -1..side.
inline bool vertexReadsInsideApron(int mapSide, int visualSide) { return mapSide >= 2 && visualSide == (mapSide - 1) * 4 + 1; }

// `cliff`: the loaded scanned cliff, or null. Behind it the plane keeps the true height (mc2::cliff::trueGround).
inline void bake(const float* raw, int side, float* out, const mc2::cliff::Asset* cliff = nullptr) {
    const auto tap = [raw, side](int x, int y) {
        return raw[static_cast<size_t>(std::clamp(y, 0, side - 1)) * static_cast<size_t>(side) + static_cast<size_t>(std::clamp(x, 0, side - 1))];
    };
    for (int y = -1; y <= side; ++y)
        for (int x = -1; x <= side; ++x)
            *out++ = mc2::cliff::trueGround(cliff, x, y, side, cliffVisualHeight(tap, x, y), tap(x, y));
}

// Interior taps have all four neighbours in the filtered apron.
inline void bakeGradients(const float* filtered, int side, float* out) {
    const size_t stride = static_cast<size_t>(side + 2);
    for (int y = 0; y < side; ++y) {
        const float* row = filtered + (y + 1) * stride + 1;
        for (int x = 0; x < side; ++x, ++row) {
            *out++ = -(row[1] - row[-1]) / 64.0f;
            *out++ = (row[stride] - *(row - stride)) / 64.0f;
        }
    }
}
} // namespace terrain_fine_height

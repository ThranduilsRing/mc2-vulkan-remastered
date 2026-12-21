// PERF-03.3 S5: the shadow bake's object-map terrain mesh (world-space positions + indices) as a retained CPU mirror that a height edit patches in place.
// A crater changes a few hundred vertices; rebuilding the whole mesh (positions, a 2.4 M-entry index list, two fresh GPU buffers) cost 31-47 ms on the frame.
// patchObjectMesh() rewrites only the vertices whose height changed and the quads whose diagonal flipped, and reports the touched ranges so the caller
// uploads just those bytes. The patched mesh is byte-identical to buildObjectMesh() over the new heights (unit-tested).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "shadow_bake_math.h"
#include "terrain_diagonal.h"

namespace mc2shadow {

struct ObjectMesh {
    int side = 0;
    bool visual = false;
    std::vector<float> positions;   // side*side vertices, xyz
    std::vector<uint32_t> indices;  // (side-1)^2 quads, 6 indices each
};

struct ObjectMeshDelta {
    bool any = false;
    size_t vtxLo = 0, vtxHi = 0;    // changed vertex range [lo, hi)
    size_t quadLo = 0, quadHi = 0;  // changed quad range [lo, hi); empty when no diagonal flipped
    int rowLo = 0, rowHi = -1;      // terrain row boxes (rows y, y+1) to rebuild, inclusive
};

// Whether the quad at (ax, ay) uses the {v0,v1,v2,v0,v2,v3} split. `raw` is the visual bake's raw heights (empty when not visual).
inline bool objectQuadFirstSplit(bool visual, std::span<const float> raw, int side, int ax, int ay) {
    if (!visual) return (ax & 1) == (ay & 1);
    const size_t v0 = static_cast<size_t>(ax) + static_cast<size_t>(ay) * side, v1 = v0 + 1, v3 = v0 + static_cast<size_t>(side), v2 = v3 + 1;
    return !mc2terrain::quadSplitsTrBl(raw[v0], raw[v1], raw[v3], raw[v2]);
}

inline void writeObjectQuad(uint32_t* out, bool first, int side, int ax, int ay) {
    const uint32_t v0 = static_cast<uint32_t>(ax + ay * side), v1 = v0 + 1, v3 = v0 + static_cast<uint32_t>(side), v2 = v3 + 1;
    if (first) { out[0] = v0; out[1] = v1; out[2] = v2; out[3] = v0; out[4] = v2; out[5] = v3; }
    else       { out[0] = v0; out[1] = v1; out[2] = v3; out[3] = v1; out[4] = v2; out[5] = v3; }
}

inline void buildObjectMesh(ObjectMesh& m, std::span<const float> height, int side, float spacing, float halfMap, bool visual, std::span<const float> raw) {
    m.side = side;
    m.visual = visual;
    m.positions.assign(static_cast<size_t>(side) * side * 3, 0.0f);
    for (int ay = 0; ay < side; ++ay)
        for (int ax = 0; ax < side; ++ax) {
            const size_t v = static_cast<size_t>(ax) + static_cast<size_t>(ay) * side;
            m.positions[v * 3 + 0] = static_cast<float>(ax) * spacing - halfMap;
            m.positions[v * 3 + 1] = halfMap - static_cast<float>(ay) * spacing;
            m.positions[v * 3 + 2] = height[v];
        }
    m.indices.assign(static_cast<size_t>(side - 1) * (side - 1) * 6, 0u);
    for (int ay = 0; ay < side - 1; ++ay)
        for (int ax = 0; ax < side - 1; ++ax)
            writeObjectQuad(m.indices.data() + (static_cast<size_t>(ax) + static_cast<size_t>(ay) * (side - 1)) * 6, objectQuadFirstSplit(visual, raw, side, ax, ay), side, ax, ay);
}

// The light-space box of terrain row y (vertex rows y and y+1), as the full rebuild computed it.
inline void objectRowBounds(const ObjectMesh& m, int y, Vec3& lo, Vec3& hi) {
    lo = {1e30f, 1e30f, 1e30f};
    hi = {-1e30f, -1e30f, -1e30f};
    for (int row = y; row <= y + 1; ++row)
        for (int x = 0; x < m.side; ++x) {
            const size_t v = static_cast<size_t>(x + row * m.side) * 3;
            lo.x = (std::min)(lo.x, m.positions[v]); hi.x = (std::max)(hi.x, m.positions[v]);
            lo.y = (std::min)(lo.y, m.positions[v + 1]); hi.y = (std::max)(hi.y, m.positions[v + 1]);
            lo.z = (std::min)(lo.z, m.positions[v + 2]); hi.z = (std::max)(hi.z, m.positions[v + 2]);
        }
}

// Brings `m` (built for the same side/visual/spacing) to the new heights. Compares every vertex height and quad diagonal: exact without a patch list.
// `only` (vertex rect) limits the compare to where the heights can have changed; the caller guarantees nothing outside it did.
inline ObjectMeshDelta patchObjectMesh(ObjectMesh& m, std::span<const float> height, std::span<const float> raw, const TexelRect* only = nullptr) {
    ObjectMeshDelta d;
    const int side = m.side;
    const int vx0 = only ? (std::max)(0, only->x0) : 0, vx1 = only ? (std::min)(side - 1, only->x1) : side - 1;
    const int vy0 = only ? (std::max)(0, only->y0) : 0, vy1 = only ? (std::min)(side - 1, only->y1) : side - 1;
    size_t vLo = SIZE_MAX, vHi = 0;
    int rLo = side, rHi = -1;
    for (int ay = vy0; ay <= vy1; ++ay) {
        const size_t rowBase = static_cast<size_t>(ay) * side;
        bool rowChanged = false;
        for (int ax = vx0; ax <= vx1; ++ax) {
            const size_t v = rowBase + ax;
            if (m.positions[v * 3 + 2] == height[v]) continue;
            m.positions[v * 3 + 2] = height[v];
            vLo = (std::min)(vLo, v); vHi = (std::max)(vHi, v + 1);
            rowChanged = true;
        }
        if (rowChanged) { rLo = (std::min)(rLo, ay - 1); rHi = (std::max)(rHi, ay); }
    }
    size_t qLo = SIZE_MAX, qHi = 0;
    if (m.visual) {
        for (int ay = (std::max)(0, vy0 - 1); ay <= (std::min)(side - 2, vy1); ++ay)
            for (int ax = (std::max)(0, vx0 - 1); ax <= (std::min)(side - 2, vx1); ++ax) {
                const size_t q = static_cast<size_t>(ax) + static_cast<size_t>(ay) * (side - 1);
                uint32_t* out = m.indices.data() + q * 6;
                const bool first = objectQuadFirstSplit(true, raw, side, ax, ay);
                const bool wasFirst = out[2] == static_cast<uint32_t>(ax + ay * side) + 1u + static_cast<uint32_t>(side);
                if (first == wasFirst) continue;
                writeObjectQuad(out, first, side, ax, ay);
                qLo = (std::min)(qLo, q); qHi = (std::max)(qHi, q + 1);
            }
    }
    d.any = vHi > 0 || qHi > 0;
    if (vHi > 0) { d.vtxLo = vLo; d.vtxHi = vHi; d.rowLo = (std::max)(rLo, 0); d.rowHi = (std::min)(rHi, side - 2); }
    if (qHi > 0) { d.quadLo = qLo; d.quadHi = qHi; }
    return d;
}

}  // namespace mc2shadow

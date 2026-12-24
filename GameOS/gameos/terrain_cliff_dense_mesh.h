// terrain_cliff_dense_mesh.h -- TERRAIN-CLIFF-DISPLACE S1 (gate MC2_TERRAIN_CLIFF_DISPLACE): the dense LOD0 patch mesh (visualMode 3) that
// terrain_cliff_displace.slang pushes out along the macro normal on impassable cliffs. Render-only: sim, MOVE and collision heights never see it.
//
// Relief lives on 32 wu cells (reliefCells(): a flagged cliff quad with nothing to stand on). A coarse quad holding any such cell ("dense
// quad") has every fine cell split D x D (D = 4: 8 wu a vertex); the rest keep the fine mesh. A fine cell beside a dense one is fanned from its centre through the extra edge vertices, so the mesh has no
// T-junction inside the block, and every vertex lies on the fine surface with the fine mesh's own diagonal. The edge between a dense and a plain
// quad has foot distance 0 along it (no relief cell on the plain side), so the displaced side meets the plain side exactly.
//
// Vertex = int16 x, y in 1/D fine units. Bit 14 of x (kDenseTrBl) marks a vertex strictly inside a fine cell split along TR-BL (the shader needs
// the fine cell's diagonal only there; on cell edges both triangles agree). y holds the position in bits 0-9 and the foot distance (wu to the
// nearest 32 wu cell without relief, at most 63) in bits 10-15. Pure, header-only; doctest: tests/unit/test_terrain_cliff_dense_mesh.cpp.
#ifndef MC2_TERRAIN_CLIFF_DENSE_MESH_H
#define MC2_TERRAIN_CLIFF_DENSE_MESH_H

#include <algorithm>
#include <cstdlib>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace mc2terrain {

// Impassable-cliff flag of the coarse quad whose NW vertex is heights[i] (row-major, `side` wide). Terrain-only MOVE rule
// (EditorData_save.cpp): the largest rise along the quad's triangle edges over 128 * sin(45 deg).
inline bool cliffQuadFlag(const float* heights, uint32_t side, uint32_t x, uint32_t y) {
    const size_t i = static_cast<size_t>(y) * side + x;
    const float a = heights[i], b = heights[i + side];
    const float c = heights[i + side + 1], d = heights[i + 1];
    const float rise = ((x + y) & 1) == 0
        ? std::max({std::fabs(a - c), std::fabs(a - b), std::fabs(a - d)})
        : std::max({std::fabs(a - b), std::fabs(a - d), std::fabs(b - d)});
    return rise > 90.509668f;
}

// The relief amplitude a frame uploads: 0 unless the cliff rock height is bound (concreteDetail bit 2) and layer 2 of that rock array really
// varies (rockHasHeight; a mod rock with a constant alpha would swell every cliff evenly), and the dense meshes can draw (meshLive; else the
// fragment shader would drop the cliff POM depth on flat geometry).
inline float cliffDisplaceFrameAmp(float gateAmp, uint32_t concreteDetail, bool rockHasHeight, bool meshLive) {
    if (!meshLive || (concreteDetail & 2u) == 0 || !rockHasHeight) return 0.0f;
    return std::max(0.0f, gateAmp);
}

// True when the rock height (alpha of an RGBA8 image) is not constant: largest minus smallest alpha >= 8 (stock rock: standard deviation 0.185).
inline bool rockHeightVaries(std::span<const uint8_t> rgba) {
    unsigned lo = 255, hi = 0;
    for (size_t i = 3; i < rgba.size(); i += 4) { lo = std::min<unsigned>(lo, rgba[i]); hi = std::max<unsigned>(hi, rgba[i]); }
    return hi >= lo && hi - lo >= 8u;
}

// Keep-out cells (side x side bytes, side = 4 * quads, 1 = no relief): a quad whose ground something stands on (walkable MOVE cell, wall, gate, road,
// cement, building, turret) is blocked whole; a tree blocks the cells within 8 wu of its position (x, y in wu from the map's NW corner, +y south).
inline void keepOutQuad(std::span<uint8_t> cells, int side, int qx, int qy, uint8_t code = 1) {
    if (qx < 0 || qy < 0 || qx * 4 >= side || qy * 4 >= side) return;
    for (int y = qy * 4; y < qy * 4 + 4; ++y)
        for (int x = qx * 4; x < qx * 4 + 4; ++x) cells[static_cast<size_t>(y) * side + x] |= code;
}
inline void keepOutAll(std::span<uint8_t> cells) { std::fill(cells.begin(), cells.end(), uint8_t{1}); }   // the editor: no relief anywhere
inline void keepOutTree(std::span<uint8_t> cells, int side, float x, float y, uint8_t code = 1) {
    const float extent = static_cast<float>(side) * 32.0f;
    if (x + 8.0f < 0.0f || y + 8.0f < 0.0f || x - 8.0f >= extent || y - 8.0f >= extent) return;   // the 8 wu box misses the map: no cell
    const auto cellOf = [side](float v) { return std::clamp(static_cast<int>(std::floor(v / 32.0f)), 0, side - 1); };
    const int x0 = cellOf(x - 8.0f), x1 = cellOf(x + 8.0f), y0 = cellOf(y - 8.0f), y1 = cellOf(y + 8.0f);
    for (int cy = y0; cy <= y1; ++cy)
        for (int cx = x0; cx <= x1; ++cx) cells[static_cast<size_t>(cy) * side + cx] |= code;
}

// Relief cells: side x side 32 wu cells (side = 4 * quads); a cell has relief when its coarse quad is a flagged cliff and nothing keeps it out.
inline std::vector<uint8_t> reliefCells(std::span<const uint8_t> flags, std::span<const uint8_t> keepOut, int quads) {
    const int side = quads * 4;
    std::vector<uint8_t> cells(static_cast<size_t>(side) * side, 0);
    if (quads <= 0 || flags.size() != static_cast<size_t>(quads) * quads) return cells;
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const size_t i = static_cast<size_t>(y) * side + x;
            cells[i] = flags[static_cast<size_t>(y / 4) * quads + x / 4] != 0 && (keepOut.size() != cells.size() || keepOut[i] == 0) ? 1 : 0;
        }
    return cells;
}

// Distance in wu from (x, y) (wu from the map's NW corner, +y south) to the nearest cell without relief among the 3x3 cells around the point's
// cell (off the map counts as without relief), at most 63: 0 on a cell without relief and on its border. Global, so both sides of a block edge agree.
inline int cliffFootDistance(std::span<const uint8_t> cells, int side, float x, float y, int reach = 63) {
    const int cx = static_cast<int>(std::floor(x / 32.0f)), cy = static_cast<int>(std::floor(y / 32.0f));
    const int rad = std::max(1, (reach + 31) / 32);
    float best = static_cast<float>(reach);
    for (int ny = cy - rad; ny <= cy + rad; ++ny)
        for (int nx = cx - rad; nx <= cx + rad; ++nx) {
            const bool relief = nx >= 0 && ny >= 0 && nx < side && ny < side && cells[static_cast<size_t>(ny) * side + nx] != 0;
            if (relief) continue;
            const float dx = std::abs(x - std::clamp(x, 32.0f * nx, 32.0f * (nx + 1))), dy = std::abs(y - std::clamp(y, 32.0f * ny, 32.0f * (ny + 1)));
            best = std::min(best, std::sqrt(dx * dx + dy * dy));
        }
    return static_cast<int>(best + 0.5f);
}

// One block of the frame for the corner weights: coarse-quad origin and extent, whether it holds relief, and its own relief fraction f
// (1 - own morph, 0 when it is not an LOD0 mode-1 block or its dense mesh could not be made).
struct CliffBlock { int originX, originY, qcX, qcY; bool hasRelief; float f; };

// Per block: the four corner weights (NW, NE, SW, SE; 0-63). A grid corner takes the smallest f of the blocks that touch it and hold relief (1 if
// none), so the two blocks of a shared edge read the same two values: no crack, and a block that fades out takes the shared corners to 0.
inline std::vector<std::array<uint8_t, 4>> cliffCornerWeights(std::span<const CliffBlock> blocks) {
    const auto key = [](int x, int y) { return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(y); };
    std::unordered_map<uint64_t, float> corner;
    for (const CliffBlock& b : blocks) {
        if (!b.hasRelief) continue;
        for (int k = 0; k < 4; ++k) {
            const uint64_t c = key(b.originX + (k & 1) * b.qcX, b.originY + (k >> 1) * b.qcY);
            auto [it, fresh] = corner.try_emplace(c, b.f);
            auto& [ck, cv] = *it;
            if (!fresh) cv = std::min(cv, b.f);
        }
    }
    const auto q = [&](int x, int y) {
        const auto it = corner.find(key(x, y));
        const float f = it == corner.end() ? 1.0f : std::clamp(std::get<1>(*it), 0.0f, 1.0f);
        return static_cast<uint8_t>(f * 63.0f + 0.5f);
    };
    std::vector<std::array<uint8_t, 4>> out(blocks.size());
    for (size_t i = 0; i < blocks.size(); ++i) {
        const CliffBlock& b = blocks[i];
        out[i] = {q(b.originX, b.originY), q(b.originX + b.qcX, b.originY), q(b.originX, b.originY + b.qcY), q(b.originX + b.qcX, b.originY + b.qcY)};
    }
    return out;
}

// A block's own relief fraction from its own geomorph (0-255: 0 from 2 px of error up, 1 in the band just before it coarsens or just after it refines).
// It reaches 0 at morph 0.8, so it is exactly 0 on both sides of a level switch (the morph there is within 1% of distance of 1), and moves by at most
// 1.25 of the morph's own change.
inline float cliffOwnFraction(uint32_t ownMorph) {
    return std::clamp(1.0f - 1.25f * static_cast<float>(std::min<uint32_t>(ownMorph, 255u)) / 255.0f, 0.0f, 1.0f);
}

// The visualMode-3 word: bits 0-3 = 3, 4-7 = D, 8-31 = the four 6-bit corner weights (NW, NE, SW, SE).
inline int32_t packCliffWord(int D, int nw, int ne, int sw, int se) {
    return static_cast<int32_t>(3u | (static_cast<uint32_t>(D & 15) << 4) | (static_cast<uint32_t>(nw & 63) << 8) | (static_cast<uint32_t>(ne & 63) << 14)
                                | (static_cast<uint32_t>(sw & 63) << 20) | (static_cast<uint32_t>(se & 63) << 26));
}

// The relief ramp (wu of foot distance over which the relief rises; owner look r6 picked 126 over 24/63: no straight wall).
// Steepest slope of smoothstep(0, ramp, d) * amp is 1.5 * amp / ramp.
constexpr float cliffReliefMaxSlope(float amp, float rampWu) { return 1.5f * amp / rampWu; }
constexpr int kCliffReliefRampWu = 126;
// LOCKSTEP-MIRROR: the push limit of cliffDenseClip (terrain_cliff_displace.slang): the sideways move push * |n.xy| never passes the foot distance d.
constexpr float cliffPushLimit(float footWu, float nxyLen) { return footWu / (nxyLen > 0.001f ? nxyLen : 0.001f); }
// LOCKSTEP-MIRROR: crTerrainCliff (terrain_cliff_displace.slang) at one vertex: the four cell flags (0/1) mixed by smoothstep(frac) weights; the push weight is its square.
constexpr float cliffRockShare(float nw, float ne, float sw, float se, float fx, float fy) {
    const float sx = fx * fx * (3.0f - 2.0f * fx), sy = fy * fy * (3.0f - 2.0f * fy);
    const float top = nw + (ne - nw) * sx, bottom = sw + (se - sw) * sx;
    const float c = top + (bottom - top) * sy;
    return c * c;
}
// TRIAL (not committed): MC2_CLIFF_TRIAL_RAMP (wu, default kCliffReliefRampWu; above 63 the stored distance counts 2 wu a step) and MC2_CLIFF_TRIAL_HLIM (percent, 0 = off).
inline int cliffTrialEnv(const char* name, int dflt) { const char* v = std::getenv(name); return v ? std::atoi(v) : dflt; }
inline int cliffTrialRamp() { static const int v = std::clamp(cliffTrialEnv("MC2_CLIFF_TRIAL_RAMP", kCliffReliefRampWu), 1, 126); return v; }
inline int cliffTrialHlim() { static const int v = std::clamp(cliffTrialEnv("MC2_CLIFF_TRIAL_HLIM", 0), 0, 100); return v; }
inline int cliffTrialFine() { static const int v = cliffTrialEnv("MC2_CLIFF_TRIAL_FINE", 0); return v; }
inline int cliffTrialStep() { return cliffTrialRamp() > 63 ? 2 : 1; }
inline int cliffTrialWord() { return cliffTrialRamp() | (cliffTrialHlim() << 8); }

// The y word of a dense vertex: position (1/D fine units, at most 1023) and the foot distance (0-63).
constexpr int kDenseMaxPos = 1023;
constexpr int16_t packDenseY(int pos, int foot) { return static_cast<int16_t>(static_cast<uint16_t>((pos & 1023) | ((foot & 63) << 10))); }

constexpr int16_t kDenseTrBl = 0x4000;
constexpr int kDenseMaxVerts = 65535;   // UINT16 indices

struct DenseVertex { int16_t x, y; };
struct DenseMesh {
    std::vector<DenseVertex> verts;
    std::vector<uint16_t> indices;
    int D = 0;
};

// Builds the dense mesh of a qcX x qcY coarse-quad block. denseQuad(qx, qy) (block-local coarse quad) selects the quads to subdivide;
// splitTrBl(fx, fy) (block-local fine cell) is the fine mesh's diagonal for that cell; foot(x, y) (block-local lattice position, 1/D fine units)
// is the foot distance 0-63 stored in the vertex. D must be even (the fan centre is a lattice point).
// Empty when the vertex count would pass kDenseMaxVerts, a position passes kDenseMaxPos (or D is odd or below 2).
template <class DenseQuad, class SplitTrBl, class Foot>
std::optional<DenseMesh> buildCliffDenseMesh(int qcX, int qcY, int D, DenseQuad&& denseQuad, SplitTrBl&& splitTrBl, Foot&& foot) {
    if (qcX <= 0 || qcY <= 0 || D < 2 || (D & 1) != 0) return std::nullopt;
    const int nfx = qcX * 4, nfy = qcY * 4;
    const int lx = nfx * D + 1, ly = nfy * D + 1;
    if (static_cast<int64_t>(nfx) * D >= kDenseTrBl || nfx * D > kDenseMaxPos || nfy * D > kDenseMaxPos) return std::nullopt;
    const auto denseFine = [&](int fx, int fy) {
        return fx >= 0 && fy >= 0 && fx < nfx && fy < nfy && denseQuad(fx / 4, fy / 4);
    };
    std::vector<int32_t> slot(static_cast<size_t>(lx) * ly, -1);
    std::vector<DenseVertex> verts;
    std::vector<uint32_t> tri;
    bool over = false;
    // Block edges carry only fine-lattice vertices, so a neighbour block meets them with no T-junction whatever it draws (the fine mesh, or a
    // dense mesh whose facing cell is plain or dense): an edge vertex between two fine corners moves to the nearer one (the lower one at the
    // midpoint), which turns the sub-quads along the edge into fans from the cell corners; the collapsed triangles are dropped below.
    const auto snap = [D](int v) { return (v % D) < D / 2 ? v - v % D : v - v % D + D; };
    const auto vtx = [&](int x, int y, bool trbl) -> uint32_t {
        if ((x == 0 || x == lx - 1) && y % D != 0) { y = snap(y); trbl = false; }
        if ((y == 0 || y == ly - 1) && x % D != 0) { x = snap(x); trbl = false; }
        int32_t& s = slot[static_cast<size_t>(y) * lx + x];
        if (s < 0) {
            if (static_cast<int>(verts.size()) >= kDenseMaxVerts) { over = true; return 0; }
            s = static_cast<int32_t>(verts.size());
            verts.push_back({static_cast<int16_t>(x | (trbl ? kDenseTrBl : 0)), packDenseY(y, foot(x, y))});
        }
        return static_cast<uint32_t>(s);
    };
    for (int fy = 0; fy < nfy && !over; ++fy) {
        for (int fx = 0; fx < nfx && !over; ++fx) {
            const bool trbl = splitTrBl(fx, fy);
            const int x0 = fx * D, y0 = fy * D;
            if (denseFine(fx, fy)) {
                for (int b = 0; b < D; ++b) {
                    for (int a = 0; a < D; ++a) {
                        const auto in = [&](int x, int y) { return x > x0 && x < x0 + D && y > y0 && y < y0 + D && trbl; };
                        const int x = x0 + a, y = y0 + b;
                        const uint32_t tl = vtx(x, y, in(x, y)), tr = vtx(x + 1, y, in(x + 1, y));
                        const uint32_t bl = vtx(x, y + 1, in(x, y + 1)), br = vtx(x + 1, y + 1, in(x + 1, y + 1));
                        // Same winding and diagonal as the fine cell: its crease runs along the sub-quads' diagonals.
                        if (trbl) tri.insert(tri.end(), {tl, bl, tr, bl, br, tr});
                        else tri.insert(tri.end(), {tl, bl, br, tl, br, tr});
                    }
                }
                continue;
            }
            const bool n = denseFine(fx, fy - 1), s = denseFine(fx, fy + 1), w = denseFine(fx - 1, fy), e = denseFine(fx + 1, fy);
            const uint32_t tl = vtx(x0, y0, false), tr = vtx(x0 + D, y0, false);
            const uint32_t bl = vtx(x0, y0 + D, false), br = vtx(x0 + D, y0 + D, false);
            if (!n && !s && !w && !e) {
                if (trbl) tri.insert(tri.end(), {tl, bl, tr, bl, br, tr});
                else tri.insert(tri.end(), {tl, bl, br, tl, br, tr});
                continue;
            }
            // Fan from the cell centre (on both diagonals' midpoint) around tl -> bl -> br -> tr: each fan triangle stays inside one of the
            // fine cell's two planar triangles, so the surface is unchanged and the dense neighbour's edge vertices are shared.
            std::vector<uint32_t> ring;
            ring.push_back(tl);
            for (int k = 1; w && k < D; ++k) ring.push_back(vtx(x0, y0 + k, false));
            ring.push_back(bl);
            for (int k = 1; s && k < D; ++k) ring.push_back(vtx(x0 + k, y0 + D, false));
            ring.push_back(br);
            for (int k = D - 1; e && k > 0; --k) ring.push_back(vtx(x0 + D, y0 + k, false));
            ring.push_back(tr);
            for (int k = D - 1; n && k > 0; --k) ring.push_back(vtx(x0 + k, y0, false));
            const uint32_t c = vtx(x0 + D / 2, y0 + D / 2, trbl);
            for (size_t k = 0; k < ring.size(); ++k) tri.insert(tri.end(), {c, ring[k], ring[(k + 1) % ring.size()]});
        }
    }
    if (over) return std::nullopt;
    DenseMesh out;
    out.D = D;
    out.verts = std::move(verts);
    out.indices.reserve(tri.size());
    for (size_t t = 0; t + 2 < tri.size(); t += 3) {
        if (tri[t] == tri[t + 1] || tri[t + 1] == tri[t + 2] || tri[t] == tri[t + 2]) continue;   // collapsed by the edge snap
        out.indices.insert(out.indices.end(), {static_cast<uint16_t>(tri[t]), static_cast<uint16_t>(tri[t + 1]), static_cast<uint16_t>(tri[t + 2])});
    }
    return out;
}

// The foot distance is 0 everywhere (tests of the lattice alone).
template <class DenseQuad, class SplitTrBl>
std::optional<DenseMesh> buildCliffDenseMesh(int qcX, int qcY, int D, DenseQuad&& denseQuad, SplitTrBl&& splitTrBl) {
    return buildCliffDenseMesh(qcX, qcY, D, denseQuad, splitTrBl, [](int, int) { return 0; });
}

// D = 4, else D = 2 when D = 4 passes the UINT16 or position limit, else empty (draw the fine mesh).
template <class DenseQuad, class SplitTrBl, class Foot>
std::optional<DenseMesh> buildCliffDenseMeshFallback(int qcX, int qcY, DenseQuad&& denseQuad, SplitTrBl&& splitTrBl, Foot&& foot) {
    for (int D : {4, 2})
        if (auto m = buildCliffDenseMesh(qcX, qcY, D, denseQuad, splitTrBl, [&](int x, int y) { return foot(x, y, D); })) return m;
    return std::nullopt;
}

template <class DenseQuad, class SplitTrBl>
std::optional<DenseMesh> buildCliffDenseMeshFallback(int qcX, int qcY, DenseQuad&& denseQuad, SplitTrBl&& splitTrBl) {
    return buildCliffDenseMeshFallback(qcX, qcY, denseQuad, splitTrBl, [](int, int, int) { return 0; });
}

}  // namespace mc2terrain

#endif  // MC2_TERRAIN_CLIFF_DENSE_MESH_H

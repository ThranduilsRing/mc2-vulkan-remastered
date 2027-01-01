// vulkan_terrain_lean.h -- MC2_TERRAIN_LEAN: the ground in classes. Each class is the ground shader with some parts compiled out (spec constant 39);
// every coarse quad is drawn by the first class whose removed parts that quad provably cannot use, else by the full shader. Pure CPU logic over
// plain arrays, conservative (a margin around the quad, "not allowed" whenever data is missing). Nothing here knows Vulkan.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vk_terrain_detail::lean {

// The removable parts: the bits of spec constant 39. kTint (class picture) is not a part.
// No sea-bed class: the water's absorption uses the depth where the ray enters, not the bed's, so no bed depth alone hides a bed.
// There is no concrete bit: the cached ground's concrete weight is 1/255-rounded, not 0, on natural ground, so removing it changed pixels.
enum Part : uint32_t { kRaysStatic = 1, kRaysMover = 2, kForest = 4, kShore = 16, kSteep = 32, kAll = 55, kTint = 64 };
// The lean classes in priority order (what each removes). Index 0 of every per-class array is the full shader.
// Two sets. With ray-traced sun shadows the ray parts are the dear ones and go first. Without them (no ray hardware, or the option off) no quad
// can prove it needs no mover term, so the classes keep those parts (one map read) and still drop the rest; else every quad would draw full.
using Classes = std::array<uint32_t, 2>;
inline constexpr uint32_t kRays = kRaysStatic | kRaysMover;
inline constexpr Classes kClassesRayed{kAll, kAll & ~kShore}, kClassesRayless{kAll & ~kRays, kAll & ~kRays & ~kShore};
inline constexpr const Classes& classes(bool rayed) { return rayed ? kClassesRayed : kClassesRayless; }
inline constexpr uint32_t kClassCount = static_cast<uint32_t>(kClassesRayed.size()) + 1;

inline uint8_t classOf(uint32_t allowed, bool rayed) {
    const Classes& set = classes(rayed);
    for (uint32_t c = 0; c < set.size(); ++c)
        if ((set[c] & ~allowed) == 0) return static_cast<uint8_t>(c + 1);
    return 0;
}

// Mover shadows are known (the ground may drop its mover terms) only when the ray scene lists every mover box and the raster mover map has no caster.
inline bool leanMoversKnown(bool rectsKnown, bool rasterCasters) { return rectsKnown && !rasterCasters; }

// The ground rectangle {x0, y0, x1, y1} a caster box can shadow: the box grown by the ray reach (cap, less when it is low) and 16 wu.
// cap: the ray length, 512 wu for static props, 2048 for movers (kSunMoverRayReach).
inline std::array<float, 4> reachRect(float x0, float y0, float x1, float y1, float zTop, float floorZ, float rise, float cap = 512.0f) {
    const float reach = std::min(cap, std::max(0.0f, zTop - floorZ) / rise) + 16.0f;
    return {x0 - reach, y0 - reach, x1 + reach, y1 + reach};
}

// The mesh a patch's copied indices came from. A new map (or a height rebake) keeps block origins, sizes and index counts but splits its quads along
// other diagonals: a copy kept by count alone draws the old map's triangles over the new depth, and the EQUAL test leaves striped holes.
struct MeshCopy {
    uint64_t build = 0; uint32_t count = 0;
    bool of(uint64_t meshBuild, uint32_t meshCount) const { return build == meshBuild && count == meshCount; }
};

struct Inputs {
    const float* heights = nullptr; int side = 0; float halfMap = 0.0f;   // one height per vertex, row = vertex y
    const float* visual = nullptr; int visSide = 0;                         // the 4x bake (optional), (side-1)*4+1 per axis
    float waterZ = 0.0f, shoreBand = 0.0f; bool shoreOn = false;            // z < waterZ + shoreBand is shore / sea
    float maxGradient = 0.5f;                                               // rise/run; nz >= 0.894 below it (the shader's cliff terms are 0 from 0.85)
};

// What quad (qx, qy) allows from the ground data alone (casters and trees are stamped on top by block()).
inline uint32_t allowedByGround(int qx, int qy, const Inputs& in) {
    if (!in.heights || in.side < 2) return 0;
    constexpr int kMargin = 1;   // vertices around the quad: filter footprints, the normals' taps, visual displacement
    const int x0 = std::max(qx - kMargin, 0), y0 = std::max(qy - kMargin, 0);
    const int x1 = std::min(qx + 1 + kMargin, in.side - 1), y1 = std::min(qy + 1 + kMargin, in.side - 1);
    uint32_t a = kAll;
    float zmin = 1e30f, gx = 0.0f, gy = 0.0f;   // largest x and y steps: together an upper bound of the slope, diagonals included
    const auto scan = [&](const float* h, int side, int k, float step) {
        const int ex = std::min(x1 * k, side - 1), ey = std::min(y1 * k, side - 1);
        for (int y = y0 * k; y <= ey; ++y)
            for (int x = x0 * k; x <= ex; ++x) {
                const float z = h[static_cast<size_t>(y) * side + x];
                zmin = std::min(zmin, z);
                if (x < ex) gx = std::max(gx, std::abs(h[static_cast<size_t>(y) * side + x + 1] - z) / step);
                if (y < ey) gy = std::max(gy, std::abs(h[static_cast<size_t>(y + 1) * side + x] - z) / step);
            }
    };
    scan(in.heights, in.side, 1, 128.0f);
    if (in.visual && in.visSide == (in.side - 1) * 4 + 1) scan(in.visual, in.visSide, 4, 32.0f);
    // Under the water line the shore part also dims cement and roads (seaCover), with the shore effects off too.
    if (zmin < in.waterZ + (in.shoreOn ? in.shoreBand : 0.0f)) a &= ~kShore;
    if (std::hypot(gx, gy) > in.maxGradient) a &= ~kSteep;
    return a;
}

// Take `bit` away from every quad of the patch (w x h quads from map quad ox, oy) that the world rectangle touches. quads = side - 1 per axis.
inline void block(std::vector<uint8_t>& allowed, int ox, int oy, int w, int h, int quads, float halfMap, float x0, float y0, float x1, float y1, uint32_t bit) {
    const auto cell = [&](float v) { return std::clamp(static_cast<int>(std::floor(v / 128.0f)), 0, quads - 1); };
    const int xa = std::max(cell(x0 + halfMap) - ox, 0), xb = std::min(cell(x1 + halfMap) - ox, w - 1);
    for (int y = std::max(cell(halfMap - y1) - oy, 0); y <= std::min(cell(halfMap - y0) - oy, h - 1); ++y)
        for (int x = xa; x <= xb; ++x) allowed[static_cast<size_t>(y) * w + x] &= static_cast<uint8_t>(~bit);
}

// What the casters leave allowed, one byte per map quad (quads x quads): the forest splat and the sun rays of the trees, the rays of the
// static props. A function of the caster set only, so it is stamped once when that set changes and then only read: first the map's own trees
// (treeMask, which changes with them alone), then on a copy the ray scene's boxes (addCasters).
inline void treeMask(std::vector<uint8_t>& out, int quads, float halfMap, const std::vector<float>& treeXY) {
    out.assign(static_cast<size_t>(quads) * quads, kAll);
    const auto take = [&](float x0, float y0, float x1, float y1, uint32_t bit) { block(out, 0, 0, quads, quads, quads, halfMap, x0, y0, x1, y1, bit); };
    for (size_t t = 0; t + 1 < treeXY.size(); t += 2) {
        const float x = treeXY[t], y = treeXY[t + 1];
        constexpr float kMask = 140.0f, kSun = 512.0f + 70.0f + 16.0f;   // the forest splat plus texels; a tree's ray reach
        take(x - kMask, y - kMask, x + kMask, y + kMask, kForest);
        take(x - kSun, y - kSun, x + kSun, y + kSun, kRaysStatic);
    }
}
inline void addCasters(std::vector<uint8_t>& out, int quads, float halfMap, const std::vector<std::array<float, 4>>& statics) {
    for (const auto& r : statics) block(out, 0, 0, quads, quads, quads, halfMap, r[0], r[1], r[2], r[3], kRaysStatic);
}

// True when the two masks differ on a quad of the patch (w x h quads from map quad ox, oy). Quads off the map have no caster bit to differ.
inline bool windowDiffers(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int quads, int ox, int oy, int w, int h) {
    if (a.size() != b.size()) return true;
    const int xa = std::max(ox, 0), xb = std::min(ox + w, quads), ya = std::max(oy, 0), yb = std::min(oy + h, quads);
    for (int y = ya; y < yb && xa < xb; ++y) {
        const auto row = a.begin() + static_cast<size_t>(y) * quads;
        if (!std::equal(row + xa, row + xb, b.begin() + static_cast<size_t>(y) * quads + xa)) return true;
    }
    return false;
}

}  // namespace vk_terrain_detail::lean

// shadow_bake_math.h -- the geometry of the static shadow bake: the mask layout, the sun basis, the per-tile caster window and the caster reach.
//
// WHAT: pure CPU math (no Vulkan, no engine state) shared by the bake (vulkan_shadow_bake.cpp), its doctest and the later dirty-tile work. World is MC2
// (x east, y north, z up). The mask covers the terrain grid, vertex 0 to vertex side-1 on both axes; its row 0 is the north edge, as the terrain shader's
// grid coordinate g = ((x + halfMap) / 128, (halfMap - y) / 128) has it.
// WHY: the window and the reach decide which casters a tile sees and how much of a shadow fits; getting them wrong cuts shadows at tile seams. Kept here so
// a doctest pins them without a GPU.
#pragma once
#include <span>
#include <vector>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include "../../shaders/include/terrain_cliff_math.hglsl"

namespace mc2shadow {

struct Vec3 { float x = 0.0f, y = 0.0f, z = 0.0f; };

inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline Vec3 normalized(Vec3 v) {
    const float l = std::sqrt(dot(v, v));
    return l > 1e-12f ? Vec3{v.x / l, v.y / l, v.z / l} : Vec3{0.0f, 0.0f, 1.0f};
}

// The art constants of the bake (owner ruling D2, 2026-10-21): the sun's angular radius, which sets every penumbra, and the long-shadow fade.
inline constexpr float kSunAngularRadiusDeg = 1.5f;   // calibrated on the owner views: 2.0 washed the night tree streaks out
// The terrain's own shadow is a wide, low ridge, not a sharp caster: its cone is this many times the sun's (soft gradients, as pre-T15 had).
inline constexpr float kTerrainConeScale = 2.5f;
inline constexpr float kFadeStartWorld = 0.0f;   // the fade ramps from contact ...
inline constexpr float kFadeEndWorld = 480.0f;   // ... to full at this blocker distance along the ray (pre-T15 80; at the 15 deg night clamp a
                                                 // canopy sits 150+ wu up its ray and the PCSS penumbra already lightens a thin
                                                 // canopy, so the fade waits for building-scale distances)
inline constexpr float kFadeMax = 0.65f;          // the pre-T15 MC2_SHADOW_DIST_FADE_MAX
inline constexpr float kWorldUnitsPerVertex = 128.0f;

// Tiling: each tile resolves 512^2 mask texels and computes an apron around them, so the blurred fade and the 3x3 resolve read real neighbours.
inline constexpr int kTileTexels = 512;
inline constexpr int kTileApron = 32;
inline constexpr int kRegionTexels = kTileTexels + 2 * kTileApron;
// The transient caster window: light-space texels of this size, at most this many on a side (the texel grows when a window would not fit).
inline constexpr float kWindowTexelWorld = 0.5f;
inline constexpr int kWindowMaxTexels = 4096;

// The mask: `texels` on a side, square, covering `span` world units from (originX, originYNorth) east and south.
struct MaskLayout {
    int texels = 0;
    float texelWorld = 0.0f;
    float originX = 0.0f;       // world x of the west edge
    float originYNorth = 0.0f;  // world y of the north edge
    float span = 0.0f;
    int tilesPerSide = 0;
};

// d = max(target, span / cap), with the texel count rounded up to whole tiles (the texel then shrinks a little). An empty layout for a map without terrain.
inline MaskLayout maskLayout(int mapSide, float halfMap, float targetTexelWorld, int capTexels) {
    MaskLayout m;
    if (mapSide < 2 || targetTexelWorld <= 0.0f || capTexels < kTileTexels) return m;
    m.span = static_cast<float>(mapSide - 1) * kWorldUnitsPerVertex;
    const float d = (std::max)(targetTexelWorld, m.span / static_cast<float>(capTexels));
    int n = static_cast<int>(std::ceil(m.span / d));
    n = ((n + kTileTexels - 1) / kTileTexels) * kTileTexels;
    n = (std::min)(n, (capTexels / kTileTexels) * kTileTexels);
    m.texels = n;
    m.tilesPerSide = n / kTileTexels;
    m.texelWorld = m.span / static_cast<float>(n);
    m.originX = -halfMap;
    m.originYNorth = halfMap;
    return m;
}

// The toward-sun direction with its altitude raised to at least `minAltDeg` (azimuth kept): the same clamp the shadow matrices take
// (mc2ClampShadowSunAltitude), written for the toward-sun vector. A zero or negative minimum leaves the sun as it is.
inline Vec3 clampSunAltitude(Vec3 towardSun, float minAltDeg) {
    Vec3 l = normalized(towardSun);
    if (minAltDeg <= 0.0f) return l;
    const float minUp = std::sin(minAltDeg * 0.01745329252f);
    if (l.z >= minUp) return l;
    const float horiz = std::sqrt(l.x * l.x + l.y * l.y);
    const float ch = std::sqrt((std::max)(1.0f - minUp * minUp, 0.0f));
    if (horiz > 1e-6f) return {l.x / horiz * ch, l.y / horiz * ch, minUp};
    return {ch, 0.0f, minUp};
}

// The light-space basis: `right` and `up` span the plane the window is rasterised on, `toward` points at the sun. Light depth d = dot(p, toward) grows
// toward the sun, so along one sun ray the caster has the larger d and d(caster) - d(receiver) is the distance between them.
struct LightBasis { Vec3 right, up, toward; };
inline LightBasis lightBasis(Vec3 towardSun) {
    LightBasis b;
    b.toward = normalized(towardSun);
    Vec3 hint = std::fabs(b.toward.z) > 0.9f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
    b.right = normalized(cross(hint, b.toward));
    b.up = cross(b.toward, b.right);
    return b;
}
inline Vec3 toLight(const LightBasis& b, Vec3 p) { return {dot(p, b.right), dot(p, b.up), dot(p, b.toward)}; }

// How far (horizontally) a caster of height h above the ground throws its shadow: h * cot(altitude).
inline float reachWorld(float casterHeight, Vec3 towardSun) {
    const Vec3 l = normalized(towardSun);
    const float horiz = std::sqrt(l.x * l.x + l.y * l.y);
    return l.z > 1e-6f ? (std::max)(casterHeight, 0.0f) * horiz / l.z : 0.0f;
}
// The penumbra half-width (in light space) a blocker `rayDistance` away along the sun ray gives.
inline float penumbraWorld(float rayDistance, float tanTheta) { return (std::max)(rayDistance, 0.0f) * tanTheta; }

struct Rect {
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    bool overlaps(const Rect& o) const { return x0 <= o.x1 && o.x0 <= x1 && y0 <= o.y1 && o.y0 <= y1; }
};

// The world-XY rectangle tile (tx, ty) computes, apron included (x0 west, y0 south).
inline Rect tileRegionWorld(const MaskLayout& m, int tx, int ty) {
    const float d = m.texelWorld;
    const float west = m.originX + static_cast<float>(tx * kTileTexels - kTileApron) * d;
    const float north = m.originYNorth - static_cast<float>(ty * kTileTexels - kTileApron) * d;
    const float size = static_cast<float>(kRegionTexels) * d;
    return {west, north - size, west + size, north};
}

// The ground footprint (world XY) whose shadow a caster box can touch: the box swept down-sun to `groundZ`, grown by the widest penumbra it can make
// there. It is what a dirty rect starts from when the caster changes (P5) and what bins a caster to tiles.
inline Rect shadowFootprint(Vec3 boxMin, Vec3 boxMax, Vec3 towardSun, float groundZ, float tanTheta) {
    const Vec3 l = normalized(towardSun);
    const float drop = (std::max)(boxMax.z - groundZ, 0.0f);
    const float kx = l.z > 1e-6f ? l.x / l.z : 0.0f, ky = l.z > 1e-6f ? l.y / l.z : 0.0f;
    // The top of the box lands -drop * k away from where it stands (shadows fall away from the sun).
    Rect r{boxMin.x, boxMin.y, boxMax.x, boxMax.y};
    r.x0 = (std::min)(r.x0, boxMin.x - drop * kx); r.x1 = (std::max)(r.x1, boxMax.x - drop * kx);
    r.y0 = (std::min)(r.y0, boxMin.y - drop * ky); r.y1 = (std::max)(r.y1, boxMax.y - drop * ky);
    const float rayDistance = l.z > 1e-6f ? drop / l.z : 0.0f;
    const float pen = penumbraWorld(rayDistance, tanTheta) / (std::max)(l.z, 0.05f);   // a penumbra lies stretched along the ground by 1/sin(altitude)
    return {r.x0 - pen, r.y0 - pen, r.x1 + pen, r.y1 + pen};
}

// The light-space window of a tile: the receivers of the region (x/y rect, heights hMin..hMax) projected onto the light plane, grown by the widest blocker
// search a caster topping out at `casterTopZ` asks for, on a grid of `texelWorld` (snapped, so neighbouring tiles sample the same texels). d range: from
// below the lowest receiver to above the highest caster.
struct Window {
    Rect needed;
    float lx0 = 0.0f, ly0 = 0.0f, lx1 = 0.0f, ly1 = 0.0f;
    float dMin = 0.0f, dMax = 1.0f;
    int texels = 0;
    float texelWorld = 0.0f;
};
inline Window casterWindow(const LightBasis& b, Rect region, float hMin, float hMax, float casterTopZ, float tanTheta, int maxTexels = kWindowMaxTexels) {
    Window w;
    float lx0 = 1e30f, ly0 = 1e30f, lx1 = -1e30f, ly1 = -1e30f, d0 = 1e30f, d1 = -1e30f;
    for (int c = 0; c < 8; ++c) {
        const Vec3 p{(c & 1) ? region.x1 : region.x0, (c & 2) ? region.y1 : region.y0, (c & 4) ? hMax : hMin};
        const Vec3 q = toLight(b, p);
        lx0 = (std::min)(lx0, q.x); lx1 = (std::max)(lx1, q.x);
        ly0 = (std::min)(ly0, q.y); ly1 = (std::max)(ly1, q.y);
        d0 = (std::min)(d0, q.z); d1 = (std::max)(d1, q.z);
    }
    const float top = (std::max)(casterTopZ, hMax);
    const float sinAlt = (std::max)(b.toward.z, 0.05f);
    const float maxRay = (top - hMin) / sinAlt;
    const float margin = 2.0f * penumbraWorld(maxRay, tanTheta) + 4.0f;
    lx0 -= margin; ly0 -= margin; lx1 += margin; ly1 += margin;
    w.needed = {lx0, ly0, lx1, ly1};
    const float extent = (std::max)(lx1 - lx0, ly1 - ly0);
    w.texelWorld = (std::max)(kWindowTexelWorld, extent / static_cast<float>(maxTexels - 2));
    // Snap the origin to the texel grid so the overlapping aprons of two tiles see identical texels.
    w.lx0 = std::floor(lx0 / w.texelWorld) * w.texelWorld;
    w.ly0 = std::floor(ly0 / w.texelWorld) * w.texelWorld;
    // Always the full window: the raster grid is then the same texel grid in every tile.
    w.texels = maxTexels;
    w.lx1 = w.lx0 + static_cast<float>(w.texels) * w.texelWorld;
    w.ly1 = w.ly0 + static_cast<float>(w.texels) * w.texelWorld;
    // A caster that shadows a receiver sits on its ray at most maxRay toward the sun from it; d grows toward the sun.
    w.dMin = d0 - 2.0f;
    w.dMax = (std::max)(d1 + maxRay, w.dMin + 1.0f) + 2.0f;
    return w;
}

// Bounds for every gather/bilinear tap in shadow_bake_pcss, without changing the raster grid.
inline Rect neededWindowRect(const Window& w, float maxRay, float tanTheta, float maskTexel) {
    const float shortRay = (std::min)(maxRay, 150.0f);
    const float filter = (std::max)({maxRay * tanTheta, shortRay * (3.0f - shortRay / 100.0f) * tanTheta, 0.75f * maskTexel});
    const float search = (std::max)(maxRay * tanTheta, 1.5f * w.texelWorld);
    const float extra = (std::max)(0.0f, (std::max)(filter, search) - (2.0f * maxRay * tanTheta + 4.0f)) + w.texelWorld;
    return {w.needed.x0 - extra, w.needed.y0 - extra, w.needed.x1 + extra, w.needed.y1 + extra};
}

// World -> window clip, column-major (out[c * 4 + r]), as a GLSL mat4 multiplies a column vector: x, y in [-1, 1] over the window, z in [0, 1] with 0 at
// dMax (nearest the sun), so a LESS depth test keeps the caster closest to the sun.
inline void windowMatrix(const LightBasis& b, const Window& w, float out[16]) {
    const float sx = 2.0f / (w.lx1 - w.lx0), sy = 2.0f / (w.ly1 - w.ly0);
    const float sz = 1.0f / (w.dMax - w.dMin);
    const float row[3][4] = {
        {b.right.x * sx, b.right.y * sx, b.right.z * sx, -(w.lx0 + w.lx1) / (w.lx1 - w.lx0)},
        {b.up.x * sy, b.up.y * sy, b.up.z * sy, -(w.ly0 + w.ly1) / (w.ly1 - w.ly0)},
        {-b.toward.x * sz, -b.toward.y * sz, -b.toward.z * sz, w.dMax * sz},
    };
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 3; ++r) out[c * 4 + r] = row[r][c];
        out[c * 4 + 3] = c == 3 ? 1.0f : 0.0f;
    }
}
inline Vec3 applyMatrix(const float m[16], Vec3 p) {
    return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13], m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
}

// A caster's light-space bounds (lx, ly, d) from its world box; it can shadow the window's receivers only when its x/y bounds meet the window and its
// top reaches above the window's lowest receiver.
struct LightBox { float lx0, ly0, lx1, ly1, d0, d1; };
inline LightBox lightBox(const LightBasis& b, Vec3 boxMin, Vec3 boxMax) {
    LightBox r{1e30f, 1e30f, -1e30f, -1e30f, 1e30f, -1e30f};
    for (int c = 0; c < 8; ++c) {
        const Vec3 q = toLight(b, {(c & 1) ? boxMax.x : boxMin.x, (c & 2) ? boxMax.y : boxMin.y, (c & 4) ? boxMax.z : boxMin.z});
        r.lx0 = (std::min)(r.lx0, q.x); r.lx1 = (std::max)(r.lx1, q.x);
        r.ly0 = (std::min)(r.ly0, q.y); r.ly1 = (std::max)(r.ly1, q.y);
        r.d0 = (std::min)(r.d0, q.z); r.d1 = (std::max)(r.d1, q.z);
    }
    return r;
}
inline bool casterInWindow(const LightBox& c, const Window& w) {
    return c.lx0 <= w.lx1 && w.lx0 <= c.lx1 && c.ly0 <= w.ly1 && w.ly0 <= c.ly1 && c.d1 >= w.dMin;
}

struct HeightRange { float min = 1e30f, max = -1e30f; };
inline HeightRange regionHeights(Rect r, std::span<const float> grid, int side, float spacing, float halfMap, float water) {
    HeightRange out;
    const int x0 = std::clamp(static_cast<int>(std::floor((r.x0 + halfMap) / spacing)) - 1, 0, side - 1);
    const int x1 = std::clamp(static_cast<int>(std::ceil((r.x1 + halfMap) / spacing)) + 1, 0, side - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor((halfMap - r.y1) / spacing)) - 1, 0, side - 1);
    const int y1 = std::clamp(static_cast<int>(std::ceil((halfMap - r.y0) / spacing)) + 1, 0, side - 1);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const float h = (std::max)(grid[static_cast<size_t>(y) * side + x], water);
            out.min = (std::min)(out.min, h); out.max = (std::max)(out.max, h);
        }
    return out;
}

struct RegionCasterTest { Window window; Rect receivers; HeightRange heights; };
inline RegionCasterTest regionCasterTest(const LightBasis& basis, Rect r, HeightRange h, float casterTop, float tanT,
                                         float maskTexel, int windowSide = kWindowMaxTexels) {
    auto window = casterWindow(basis, r, h.min, h.max, casterTop, tanT, windowSide);
    const float ray = ((std::max)(casterTop, h.max) - h.min) / (std::max)(basis.toward.z, 0.05f);
    window.needed = neededWindowRect(window, ray, tanT, maskTexel);
    const float pad = (2.0f * penumbraWorld(ray, tanT) + 4.0f + window.texelWorld) / (std::max)(basis.toward.z, 0.05f);
    return {window, {r.x0 - pad, r.y0 - pad, r.x1 + pad, r.y1 + pad}, h};
}

struct CasterBounds { Vec3 lo, hi; LightBox light; bool accepted = true; };
inline CasterBounds makeCasterBounds(const LightBasis& basis, Vec3 lo, Vec3 hi, bool accepted = true) {
    return {lo, hi, lightBox(basis, lo, hi), accepted};
}
inline bool casterInRegionWindow(const LightBox& box, const RegionCasterTest& test) {
    return casterInWindow(box, test.window) && test.window.needed.overlaps({box.lx0, box.ly0, box.lx1, box.ly1});
}
inline bool casterReachesRegion(const CasterBounds& c, const RegionCasterTest& test, Vec3 sun) {
    return c.accepted && casterInRegionWindow(c.light, test) &&
        c.hi.z >= test.heights.min && test.receivers.overlaps(shadowFootprint(c.lo, c.hi, sun, test.heights.min, 0.0f));
}

// planRegion's search ceiling also includes casters outside the needed scissor, even excluded trees.
inline float regionCasterTop(const RegionCasterTest& test, std::span<const CasterBounds> casters) {
    float top = test.heights.max;
    for (const auto& c : casters) if (casterInWindow(c.light, test.window)) top = (std::max)(top, c.hi.z);
    return top;
}

// 64-bit FNV-1a, the bake key's hash.
inline uint64_t fnv1a(const void* data, size_t bytes, uint64_t h = 1469598103934665603ull) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < bytes; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

// A fast content hash for large arrays (heights, geometry): eight bytes a step, then FNV over the tail.
inline uint64_t hashWords(const void* data, size_t bytes, uint64_t h = 1469598103934665603ull) {
    const auto* p = static_cast<const uint8_t*>(data);
    h ^= bytes;
    size_t i = 0;
    for (; i + 8 <= bytes; i += 8) {
        uint64_t w = 0;
        for (int k = 0; k < 8; ++k) w |= static_cast<uint64_t>(p[i + static_cast<size_t>(k)]) << (8 * k);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    return fnv1a(p + i, bytes - i, h);
}

// Retain endpoints and sample the visual surface without copying its full 4x grid (store mip maxima may trail the fine grid).
inline float visualCliffHeight(std::span<const float> source, int side, int x, int y) {
    const auto at = [&](int dx, int dy) {
        return source[static_cast<size_t>(std::clamp(y + dy, 0, side - 1)) * side + std::clamp(x + dx, 0, side - 1)];
    };
    // Exactly the taps and steepness test in terrain_cliff_surface.glsl.
    const float c = at(0, 0), n = at(0, -2), s = at(0, 2), e = at(2, 0), w = at(-2, 0);
    const float rise = (std::max)({std::abs(n - c), std::abs(s - c), std::abs(e - c), std::abs(w - c)});
    if (rise <= 24.0f) return c;
    return cliffFilteredHeight(c, n + s + e + w, at(-2, -2) + at(2, -2) + at(-2, 2) + at(2, 2), rise);
}

// Fills out[] (side*side, side = min(sourceSide, maskTexels+1)) for the texels in [x0,x1]x[y0,y1]; the one place the sampling arithmetic lives.
inline void maskHeightRows(std::span<float> out, std::span<const float> source, int sourceSide, int side, bool visual, std::span<const float> coarse,
                           float blend, int x0, int y0, int x1, int y1) {
    const double scale = static_cast<double>(sourceSide - 1) / (side - 1);
    const auto at = [&](int x, int y) {
        if (!visual) return source[static_cast<size_t>(y) * sourceSide + x];
        const float fine = visualCliffHeight(source, sourceSide, x, y);
        if (coarse.empty()) return fine;
        // Match hiresNearHeight's coarse blend and exact two-cell map-border fade.
        const int cs = (sourceSide - 1) / 4 + 1;
        const int cx = (std::min)(x / 4, cs - 2), cy = (std::min)(y / 4, cs - 2);
        const float u = static_cast<float>(x - cx * 4) * 0.25f, v = static_cast<float>(y - cy * 4) * 0.25f;
        const size_t i = static_cast<size_t>(cy) * cs + cx;
        const float a = coarse[i], b = coarse[i + 1], c = coarse[i + cs], d = coarse[i + cs + 1];
        const float hc = v >= u ? a + (d - c) * u + (c - a) * v : a + (b - a) * u + (d - b) * v;
        const int edge = (std::min)({x, y, sourceSide - 1 - x, sourceSide - 1 - y});
        return hc + (fine - hc) * std::clamp(blend, 0.0f, 1.0f) * std::clamp(static_cast<float>(edge) * 0.125f, 0.0f, 1.0f);
    };
    for (int y = y0; y <= y1; ++y) {
        const double gy = y * scale;
        const int iy = (std::min)(static_cast<int>(gy), sourceSide - 2);
        const float fy = static_cast<float>(gy - iy);
        for (int x = x0; x <= x1; ++x) {
            const double gx = x * scale;
            const int ix = (std::min)(static_cast<int>(gx), sourceSide - 2);
            const float fx = static_cast<float>(gx - ix);
            const float h00 = at(ix, iy), h10 = at(ix + 1, iy), h01 = at(ix, iy + 1), h11 = at(ix + 1, iy + 1);
            const float a = h00 + fx * (h10 - h00);
            const float b = h01 + fx * (h11 - h01);
            out[static_cast<size_t>(y) * side + x] = a + fy * (b - a);
        }
    }
}

inline std::vector<float> maskHeightGrid(std::span<const float> source, int sourceSide, int maskTexels, bool visual = false,
                                       std::span<const float> coarse = {}, float blend = 1.0f) {
    if (sourceSide < 2 || source.size() < static_cast<size_t>(sourceSide) * sourceSide || maskTexels < 1) return {};
    const int side = (std::min)(sourceSide, maskTexels + 1);
    std::vector<float> out(static_cast<size_t>(side) * side);
    maskHeightRows(out, source, sourceSide, side, visual, coarse, blend, 0, 0, side - 1, side - 1);
    return out;
}

// Full-resolution grid (side == sourceSide) only: the texels a coarse height patch [px0,px1]x[py0,py1] can change, as a clamped texel rect.
// A visual texel reads its source within 2 (cliff taps) and the coarse cell it sits in (4 texels), so 4 texels of margin cover both.
struct TexelRect { int x0, y0, x1, y1; };
inline TexelRect heightPatchTexels(int px0, int py0, int px1, int py1, int side, bool visual) {
    const int scale = visual ? 4 : 1, margin = visual ? 4 : 0;
    return {(std::max)(0, px0 * scale - margin), (std::max)(0, py0 * scale - margin), (std::min)(side - 1, px1 * scale + margin),
            (std::min)(side - 1, py1 * scale + margin)};
}

// Recomputes just `r` of a grid previously produced by maskHeightGrid(source, sourceSide, sourceSide - 1, ...); bit-identical to a full recompute
// when only the coarse patch behind `r` changed since.
inline void maskHeightRegion(std::vector<float>& grid, std::span<const float> source, int sourceSide, bool visual, std::span<const float> coarse,
                             float blend, const TexelRect& r) {
    if (grid.size() < static_cast<size_t>(sourceSide) * sourceSide || r.x1 < r.x0 || r.y1 < r.y0) return;
    maskHeightRows(grid, source, sourceSide, sourceSide, visual, coarse, blend, r.x0, r.y0, r.x1, r.y1);
}

// Which coarse height edits a cached derivation has seen. The store hands each patch out once and counts them (patchSerial); the region path is
// only exact when every patch since the last full compute was claimed here, otherwise the caller recomputes in full.
struct HeightEditTracker {
    uint64_t baseSerial = 0, claimed = 0;
    bool any = false;
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
    void add(int px0, int py0, int px1, int py1) {
        ++claimed;
        x0 = any ? (std::min)(x0, px0) : px0; y0 = any ? (std::min)(y0, py0) : py0;
        x1 = any ? (std::max)(x1, px1) : px1; y1 = any ? (std::max)(y1, py1) : py1;
        any = true;
    }
    bool exactFor(uint64_t serial) const { return serial - baseSerial == claimed; }
    void reset(uint64_t serial) { baseSerial = serial; claimed = 0; any = false; }
};

// Terrain-edit invalidation. A patch's shadow reach covers the heights it had BEFORE the edit as well as the ones it has now:
// lowering a ridge must clear the shadow the old ridge cast. `scale` is fine-grid vertices per coarse vertex (1 or 4).
inline float heightPatchOldTop(std::span<const float> grid, int gridSide, int scale, int x0, int y0, int x1, int y1) {
    float top = -1e30f;
    if (gridSide < 1 || grid.size() < static_cast<size_t>(gridSide) * static_cast<size_t>(gridSide)) return top;
    const int fx0 = (std::max)(0, x0 * scale), fy0 = (std::max)(0, y0 * scale);
    const int fx1 = (std::min)(gridSide - 1, x1 * scale), fy1 = (std::min)(gridSide - 1, y1 * scale);
    for (int y = fy0; y <= fy1; ++y)
        for (int x = fx0; x <= fx1; ++x) top = (std::max)(top, grid[static_cast<size_t>(x) + static_cast<size_t>(y) * gridSide]);
    return top;
}

// Height patches are consumed destructively from the field store; the tree-free bake gets its own copy from the normal bake.
struct ShadowHeightPatch { int x0, y0, x1, y1; uint64_t serial; };
template <class P>
std::vector<ShadowHeightPatch> stampHeightPatches(const std::vector<P>& patches, uint64_t lastSerial) {
    std::vector<ShadowHeightPatch> out;
    uint64_t serial = lastSerial - patches.size();
    for (const auto& p : patches) out.push_back({p.x0, p.y0, p.x1, p.y1, ++serial});
    return out;
}
template <class P>
void discardIncludedChanges(std::vector<P>& changes, uint64_t through) {
    std::erase_if(changes, [through](const auto& change) { return change.serial <= through; });
}

template <class P, class Take>
std::vector<P> claimHeightPatches(bool treeFree, std::vector<P>& ownMirror, std::vector<P>* otherMirror, Take take) {
    std::vector<P> out;
    if (treeFree) { out.swap(ownMirror); return out; }
    out = take();
    if (otherMirror) otherMirror->insert(otherMirror->end(), out.begin(), out.end());
    return out;
}

// A failed bake is not published as done: the same inputs are asked again after a backoff.
inline constexpr uint64_t kBakeRetryEpochs = 300;
struct BakeRetryGate {
    uint64_t key = 0, objectKey = 0, retryEpoch = 0;
    bool failed = false;
    bool blocked(uint64_t k, uint64_t o, uint64_t epoch) const { return failed && k == key && o == objectKey && epoch < retryEpoch; }
    void fail(uint64_t k, uint64_t o, uint64_t epoch) { failed = true; key = k; objectKey = o; retryEpoch = epoch + kBakeRetryEpochs; }
    void clear() { failed = false; }
};

// What the foliage casters were baked with: 0 not applicable (no casters, or no alpha array on this map), 1 opaque fallback, 2 alpha-tested.
// It is a bake-key input, so alpha arriving after the wait limit replaces the opaque fallback.
inline uint32_t bakeAlphaMode(bool hasCasters, bool alphaReady, bool alphaAbsent) {
    if (!hasCasters || alphaAbsent) return 0;
    return alphaReady ? 2u : 1u;
}

// alphaReady is a per-frame fact (texture residency can drop the array for a frame); the key must not follow it down or the whole shadow map rebakes
// on every flip. The mode a map has reached is held until the map changes; it only rises.
inline uint32_t holdAlphaMode(uint32_t held, uint32_t now) { return now > held ? now : held; }
// A held alpha-tested key must never be paired with an opaque bake. While the array is down, a map whose alpha-keyed bake is already
// published keeps it (no new bake) until the array returns, so the shadow recovers instead of latching the opaque fallback.
inline bool deferBakeForAlpha(uint32_t held, bool hasCasters, bool alphaReady, bool alphaAbsent, bool bakePublished) {
    return bakePublished && held == 2u && hasCasters && !alphaAbsent && !alphaReady;
}
// Cold bake (nothing published yet): deferring would leave the map unshadowed, so it bakes the opaque fallback, but under the honest opaque key
// (the mode of this frame), never under the alpha key the map merely reached; the alpha array returning then replaces it.
inline uint32_t keyAlphaMode(uint32_t held, uint32_t now, bool bakePublished) { return (!bakePublished && now < held) ? now : held; }

// A dirty batch shares the transients until its parity slot's fence is waited: one full ring of frames, not two.
inline uint64_t incRetireEpochs(uint32_t framesInFlight) { return framesInFlight < 2u ? 2u : framesInFlight; }

// A parked shadow island serves a request unless it is a 1x1 consumer placeholder and the request wants a real map.
inline bool parkedShadowIslandServes(int parkedSize, bool placeholder, int requested) {
    return parkedSize <= requested && (!placeholder || parkedSize == requested);
}

}  // namespace mc2shadow

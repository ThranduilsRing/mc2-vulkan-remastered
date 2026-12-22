#pragma once
// MODDING-11.3 terrain deformation, first slice (toy only): an impact-crater height stamp for the 4x visual height bake.
//
// The crater profile is ported from glsl-studies terrain/lib/11_impact_crater.glsl `height()`:
// Credits: https://github.com/gokayfem/glsl-studies/blob/main/credit.md#shader-terrain-lib-11-impact-crater
// MIT, (c) 2026 Gokay Aydogan, @bda440a. Hash: David Hoskins, "Hash without Sine" (MIT). Notices: release/notices/THIRD_PARTY_NOTICES.md.
// Kept: the noisy elliptical rim, the bowl with its three slump terraces, the uplifted rim edge, inner-wall benches, the ejecta apron
// with its rays, the rubble cells and the wall ridges. Dropped (scenery, not crater): the oblique wash scour, the far mesas and the
// regional undulation. Added: a taper to exactly zero by r = 2.6 (the stamp is compact), zero-mean surface grain, a per-crater seed,
// and band limiting: every noise term whose cell is under four bake samples fades to its mean (under two it is gone), so a crater
// sampled at 32 wu does not alias.
//
// Units: the study works in metres with a 255 m rim radius and a 72 m deep floor. A stamp of radius R and depth D maps 255 study
// metres onto R world units and 72 study metres onto D world units. The stamp only writes the visual bake (the surface the
// terrain draws); it never moves the sim height field (Terrain::setVertexHeight), so pathing, LOS and unit Z are untouched.
//
// CPU only (the bake is a CPU array the island uploads), so there is no Slang twin; tests/unit/test_terrain_deform_stamp.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace mc2deform {

struct Crater {
    float cx = 0.0f, cy = 0.0f;   // world x, y of the centre
    float radius = 0.0f;          // rim radius R, world units
    float depth = 0.0f;           // floor depth D below the surrounding ground, world units
    float amount = 1.0f;          // 0 = no crater, 1 = full crater (a forming clip ramps it)
    uint32_t seed = 0;            // 0 = the study's own noise; other values shift every noise lookup
};

namespace study {

constexpr float kRimStudy = 255.0f;      // study rim radius (m)
constexpr float kDepthStudy = 72.0f;     // study floor depth (m)
constexpr float kRimMaxStudy = 281.0f;   // largest rim denominator: 255 + 21 * .5 + 12 + 7 * .5
constexpr float kTaperLo = 2.0f, kTaperHi = 2.6f;   // rim radii over which the stamp fades to zero

inline float sat(float x) { return std::clamp(x, 0.0f, 1.0f); }
inline float sq(float x) { return x * x; }
inline float band(float a, float b, float x) { const float t = sat((x - a) / (b - a)); return t * t * (3.0f - 2.0f * t); }
inline float fract(float x) { return x - std::floor(x); }
inline float mix(float a, float b, float t) { return a + (b - a) * t; }

// Hoskins hash13 on vec2, exactly as the study writes it.
inline float hash(float px, float py) {
    float ax = fract(px * 0.1031f), ay = fract(py * 0.1030f), az = fract(px * 0.0973f);
    const float d = ax * (ay + 33.33f) + ay * (az + 33.33f) + az * (ax + 33.33f);
    ax += d; ay += d; az += d;
    return fract((ax + ay) * az);
}

inline float noise(float px, float py) {
    const float ix = std::floor(px), iy = std::floor(py);
    float fx = px - ix, fy = py - iy;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    return mix(mix(hash(ix, iy), hash(ix + 1.0f, iy), fx), mix(hash(ix, iy + 1.0f), hash(ix + 1.0f, iy + 1.0f), fx), fy);
}

// How much of a noise term with `cellsPerMetre` survives sampling every `sampleStudy` study metres: 1 when a cell spans four or more
// samples, 0 when it spans two or fewer.
inline float keep(float cellsPerMetre, float sampleStudy) { return 1.0f - band(0.25f, 0.5f, cellsPerMetre * sampleStudy); }

// A faded term is replaced by its mean (0.5 for the value noise), so the band limit does not shift the surface.
inline float noiseL(float px, float py, float cellsPerMetre, float sampleStudy) {
    const float k = keep(cellsPerMetre, sampleStudy);
    return k > 0.0f ? mix(0.5f, noise(px, py), k) : 0.5f;
}

// fb(p * f): four octaves, R = mat2(.8, .6, -.6, .8) (column-major: R * p = (.8x - .6y, .6x + .8y)).
inline float fb(float px, float py, float f, float s) {
    const float qx = px * f, qy = py * f;
    const float rx = 0.8f * qx - 0.6f * qy, ry = 0.6f * qx + 0.8f * qy;
    return 0.54f * noiseL(qx, qy, f, s)
         + 0.27f * noiseL(rx * 2.03f + 17.0f, ry * 2.03f + 17.0f, f * 2.03f, s)
         + 0.13f * noiseL(qx * 4.19f - 8.0f, qy * 4.19f - 8.0f, f * 4.19f, s)
         + 0.06f * noiseL(rx * 8.37f, ry * 8.37f, f * 8.37f, s);
}
inline float ridge(float px, float py, float f, float s) { return 1.0f - std::fabs(2.0f * fb(px, py, f, s) - 1.0f); }

// The study's 2x2 jittered Voronoi: (nearest distance, second - nearest, nearest cell's hash).
struct Cell { float nearest, gap, id; };
inline Cell cells(float px, float py) {
    const float bx = std::floor(px), by = std::floor(py), fx = px - bx, fy = py - by;
    float a = 8.0f, c = 9.0f, k = 0.0f;
    for (int j = 0; j <= 1; ++j)
        for (int i = 0; i <= 1; ++i) {
            const float ox = static_cast<float>(i) - (fx <= 0.5f ? 1.0f : 0.0f), oy = static_cast<float>(j) - (fy <= 0.5f ? 1.0f : 0.0f);   // vec2(i,j) - step(f, .5)
            const float idx = bx + ox, idy = by + oy;
            const float h = hash(idx, idy);
            const float vx = ox + 0.14f + 0.72f * h - fx, vy = oy + 0.14f + 0.72f * hash(idx + 37.0f, idy + 37.0f) - fy;
            const float d = vx * vx + vy * vy;
            if (d < a) { c = a; a = d; k = h; }
            else c = std::min(c, d);
        }
    return {std::sqrt(a), std::sqrt(c) - std::sqrt(a), k};
}

struct Noise {
    float px = 0.0f, py = 0.0f;   // seed offset for lookups on p
    float dx = 0.0f, dy = 0.0f;   // seed offset for lookups on dir
    float s = 0.0f;               // study metres per bake sample (band limit)
};
inline Noise seeded(uint32_t seed, float sampleStudy) {
    Noise n;
    if (seed != 0) {
        const float a = hash(static_cast<float>(seed) * 1.618f, 7.0f), b = hash(3.0f, static_cast<float>(seed) * 2.414f);
        n.px = 4096.0f * a; n.py = 4096.0f * b;
        n.dx = 64.0f * b; n.dy = 64.0f * a;
    }
    n.s = sampleStudy;
    return n;
}

// rim(): elliptical rim radius with angular noise; returns r (1 on the rim) and dir.x.
inline void rim(float px, float py, const Noise& z, float& r, float& dirX) {
    const float ax = px, ay = py * 1.14f;
    const float len = std::sqrt(ax * ax + ay * ay);
    const float inv = 1.0f / std::max(len, 0.01f);
    const float dx = ax * inv, dy = ay * inv;
    // Angular cells at the rim are kRimStudy / freq metres long.
    const float n1 = noiseL(dx * 3.6f + 6.0f + z.dx, dy * 3.6f + 6.0f + z.dy, 3.6f / kRimStudy, z.s);
    const float n2 = noiseL(dx * 9.2f - 3.0f + z.dx, dy * 9.2f - 3.0f + z.dy, 9.2f / kRimStudy, z.s);
    r = len / (kRimStudy + 21.0f * (n1 - 0.5f) + 12.0f * dy + 7.0f * (n2 - 0.5f));
    dirX = dx;
}

inline float rays(float px, float py, float len, const Noise& z) {
    const float inv = 1.0f / std::max(0.1f, len);
    return 0.12f + 0.88f * sq(noiseL(px * inv * 10.4f + 4.0f + z.dx, py * inv * 10.4f + 4.0f + z.dy, 10.4f / std::max(len, 1.0f), z.s));
}

// The study's height(p) minus the scenery terms, in study metres; 0 at and beyond r = 2.6 (taper).
inline float height(float px, float py, const Noise& z) {
    float r = 0.0f, kY = 0.0f;
    rim(px, py, z, r, kY);
    if (r >= kTaperHi) return 0.0f;
    const float len = std::sqrt(px * px + py * py);
    const float inv = 1.0f / std::max(0.01f, len);
    const float dx = px * inv, dy = py * inv;
    const float qx = px + z.px, qy = py + z.py;   // seeded lookups on p
    const float blocks = noiseL(qx * 0.023f, qy * 0.023f, 0.023f, z.s);
    const float edge = 40.0f + 13.0f * kY + 11.0f * blocks;
    const float lenA = std::max(len, 1.0f);
    const float slump = 0.11f * noiseL(dx * 4.9f + z.dx, dy * 4.9f + z.dy, 4.9f / lenA, z.s)
                      + 0.04f * noiseL(dx * 16.0f + z.dx, dy * 16.0f + z.dy, 16.0f / lenA, z.s) - 0.066f;
    const float collapse = band(-0.35f, 0.55f, dx - 0.64f * dy);
    const float u = r + slump + collapse * 0.075f * std::sin(5.0f * dy + 9.0f * r);
    // Flat breccia floor, three slump terraces, crisp uplifted rim.
    float bowl = -72.0f + 11.0f * band(0.34f, 0.56f, u) + 31.0f * band(0.54f, 0.74f, u) + 22.0f * band(0.76f, 0.89f, u)
               + edge * band(0.86f, 0.99f, r);
    // Rock benches on the upper inner wall (their spacing is ~33 m of wall).
    const float innerWall = band(0.62f, 0.86f, r) * (1.0f - band(0.97f, 1.04f, r));
    bowl += innerWall * (2.6f * keep(0.03f, z.s) * std::sin(bowl * 0.32f + 1.4f * noiseL(qx * 0.03f, qy * 0.03f, 0.03f, z.s))
                         + 3.2f * ridge(qx, qy, 0.065f, z.s));
    const float ray = rays(px, py, len, z), outside = std::max(r - 1.0f, 0.0f);
    const float fall = std::exp(-outside * (3.5f - 1.05f * kY));
    const float apron = (edge - 8.0f) * fall + (20.0f + 11.0f * kY) * ray * outside * std::exp(-1.65f * outside);
    const float wall = band(0.44f, 0.88f, r) * (1.0f - band(0.99f, 1.46f, r));
    const float h = mix(bowl, apron, band(0.968f, 1.037f, r));
    // Overturned rim and ejecta megablocks (6.2 m cells).
    float rubble = 0.0f;
    const float keepRubble = keep(1.0f / 6.2f, z.s);
    if (r > 0.72f && keepRubble > 0.0f) {
        const Cell c = cells(qx / 6.2f, qy / 6.2f);
        const float facet = band(0.04f, 0.34f, c.gap) * (1.0f - band(0.08f, 0.44f, c.nearest));
        rubble = keepRubble * facet * (0.6f + 2.8f * c.id) * ray * fall * band(0.72f, 0.99f, r);
    }
    const float total = h + 5.5f * ray * fall * band(1.0f, 1.21f, r) + rubble
                      + wall * (4.6f * ridge(qx, qy, 0.085f, z.s) + 3.6f * blocks)
                      + 1.4f * (fb(qx, qy, 0.34f, z.s) - 0.5f);   // zero-mean surface grain
    return total * (1.0f - band(kTaperLo, kTaperHi, r));
}

}  // namespace study

// World units beyond which a crater changes nothing (the taper ends at r = 2.6 on the widest rim).
inline float reach(const Crater& c) { return study::kTaperHi * study::kRimMaxStudy / study::kRimStudy * c.radius; }

// Height offset (world units) the crater adds at world (x, y), for a bake sampled every `sampleWu` world units.
inline float offset(const Crater& c, float x, float y, float sampleWu) {
    if (c.amount <= 0.0f || c.radius <= 0.0f) return 0.0f;
    const float toStudy = study::kRimStudy / c.radius;
    const float dx = x - c.cx, dy = y - c.cy;
    if (dx * dx + dy * dy >= study::sq(reach(c))) return 0.0f;
    const study::Noise z = study::seeded(c.seed, sampleWu * toStudy);
    return std::min(c.amount, 1.0f) * (c.depth / study::kDepthStudy) * study::height(dx * toStudy, dy * toStudy, z);
}

// A grid's sample rectangle (inclusive); empty when x1 < x0.
struct Rect {
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
    bool empty() const { return x1 < x0 || y1 < y0; }
};

// Adds the crater to a side x side row-major height grid whose sample (i, j) sits at world (originX + i * spacing,
// originY - j * spacing): MC2 rows run north to south (the toy and the visual bake both lay out this way). Returns the samples
// written; the rest of the grid is not touched. amount <= 0 writes nothing.
inline Rect stamp(float* grid, int side, float originX, float originY, float spacing, const Crater& c) {
    Rect rc;
    if (!grid || side <= 0 || spacing <= 0.0f || c.amount <= 0.0f || c.radius <= 0.0f) return rc;
    const float rr = reach(c);
    if (!std::isfinite(rr) || !std::isfinite(c.cx) || !std::isfinite(c.cy) || !std::isfinite(originX) || !std::isfinite(originY)) return rc;
    // Clamp in float before the int conversion: a huge coordinate must not overflow it.
    const float top = static_cast<float>(side - 1);
    const auto cell = [&](float v) { return static_cast<int>(std::clamp(v, 0.0f, top)); };
    rc.x0 = cell(std::floor((c.cx - rr - originX) / spacing));
    rc.x1 = cell(std::ceil((c.cx + rr - originX) / spacing));
    rc.y0 = cell(std::floor((originY - (c.cy + rr)) / spacing));
    rc.y1 = cell(std::ceil((originY - (c.cy - rr)) / spacing));
    if (c.cx + rr < originX || c.cx - rr > originX + top * spacing || c.cy + rr < originY - top * spacing || c.cy - rr > originY) return Rect{};
    if (rc.empty()) return Rect{};
    for (int j = rc.y0; j <= rc.y1; ++j)
        for (int i = rc.x0; i <= rc.x1; ++i)
            grid[static_cast<size_t>(j) * static_cast<size_t>(side) + static_cast<size_t>(i)] += offset(c, originX + static_cast<float>(i) * spacing, originY - static_cast<float>(j) * spacing, spacing);
    return rc;
}

// The 4x visual bake of a coarse mapSide^2 height grid, (mapSide - 1) * 4 + 1 a side, on the same two triangles per cell the
// hi-res terrain vertex shader interpolates (shaders/vulkan/include/terrain_hires_near_vs.slang hiresSurfaceHeight: v >= u takes
// h00, h01, h11), so an unstamped bake draws the coarse surface.
inline int fineSide(int mapSide) { return mapSide > 1 ? (mapSide - 1) * 4 + 1 : 0; }
inline void fineFromCoarse(const float* coarse, int mapSide, float* fine) {
    const int V = fineSide(mapSide);
    for (int fy = 0; fy < V; ++fy)
        for (int fx = 0; fx < V; ++fx) {
            const int cx = std::clamp(fx / 4, 0, mapSide - 2), cy = std::clamp(fy / 4, 0, mapSide - 2);
            const float u = static_cast<float>(fx - cx * 4) * 0.25f, v = static_cast<float>(fy - cy * 4) * 0.25f;
            const auto h = [&](int x, int y) { return coarse[static_cast<size_t>(y) * static_cast<size_t>(mapSide) + static_cast<size_t>(x)]; };
            const float h00 = h(cx, cy), h10 = h(cx + 1, cy), h01 = h(cx, cy + 1), h11 = h(cx + 1, cy + 1);
            fine[static_cast<size_t>(fy) * static_cast<size_t>(V) + static_cast<size_t>(fx)] = (v >= u) ? h00 + (h11 - h01) * u + (h01 - h00) * v
                                                                 : h00 + (h10 - h00) * u + (h11 - h10) * v;
        }
}

// "crater:X,Y,R[,D[,SEED]]" (world units; D defaults to the study's 72/255 of R). nullopt on anything else.
inline std::optional<Crater> parseCrater(std::string_view view) {
    constexpr std::string_view kPrefix = "crater:";
    if (view.substr(0, kPrefix.size()) != kPrefix) return std::nullopt;
    const std::string text(view);   // strtof needs a terminated string
    const char* p = text.c_str() + kPrefix.size();
    float v[5] = {0, 0, 0, 0, 0};
    int count = 0;
    while (count < 5) {
        char* end = nullptr;
        v[count] = std::strtof(p, &end);
        if (end == p) return std::nullopt;
        ++count;
        p = end;
        if (*p == '\0') break;
        if (*p != ',' || count == 5) return std::nullopt;   // a comma after the fifth value (trailing or a sixth) is malformed
        ++p;
    }
    if (*p != '\0' || count < 3 || !(v[2] > 0.0f)) return std::nullopt;
    constexpr float kMaxWorld = 1.0e6f;   // far beyond any map; keeps every later float and int conversion in range
    for (int i = 0; i < std::min(count, 4); ++i) if (!std::isfinite(v[i]) || std::fabs(v[i]) > kMaxWorld) return std::nullopt;
    Crater c;
    c.cx = v[0]; c.cy = v[1]; c.radius = v[2];
    c.depth = count >= 4 ? v[3] : c.radius * study::kDepthStudy / study::kRimStudy;
    if (count == 5) {   // an integer a float holds exactly (<= 2^24), so the seed is never silently rounded
        if (!(v[4] >= 0.0f) || v[4] > 16777216.0f || v[4] != std::floor(v[4])) return std::nullopt;
        c.seed = static_cast<uint32_t>(v[4]);
    }
    if (!(c.depth >= 0.0f)) return std::nullopt;
    return c;
}

}  // namespace mc2deform

// TERRAIN-STONES (MC2_TERRAIN_STONES): our own 14 small stones (three levels) and where they lie. Drawing only: nothing here
// is read by the simulation, collision or saves. Deterministic by world position; the game's random numbers are not used.
// World units: 5 = 1 m.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "../include/terrain_clutter_world.h"
#include "terrain_diagonal.h"

namespace mc2::stones {
inline constexpr int kMaxMeshes = 64, kLods = 3;   // meshes of one set, levels of one mesh
inline constexpr float kRegion = 256.0f;
struct Vertex { float p[3], u; float n[3], v; };
// pick: the stone in the low 8 bits, above them the buried share of the size in thousandths.
struct Instance { float x, y, z, size, yaw, nx, ny; uint32_t pick; };
struct Mesh { uint32_t first = 0, count = 0; float top = 0; uint32_t pad = 0; };
static_assert(sizeof(Vertex) == 32 && sizeof(Instance) == 32 && sizeof(Mesh) == 16);
struct Region { float cx, cy, cz, radius, maxSize; uint32_t first, count; };
struct Field { std::vector<Instance> instances; std::vector<Region> regions; };

// The pack: "STN1", mesh count, vertices, atlas words; count*3 meshes (mesh by mesh: near, mid, far); vertices; the atlas
// (1024 and its mips). A vertex: position in widths (origin 30 % of the height above the lowest point), u, normal, v.
inline bool loadPack(const std::string& path, std::vector<Vertex>& verts, std::vector<Mesh>& meshes, std::vector<uint32_t>& atlas) {
    constexpr uint32_t kAtlasWords = 1398101;   // 1024 x 1024 and its mips
    std::ifstream in(path, std::ios::binary);
    uint32_t head[4] = {};
    if (!in.read(reinterpret_cast<char*>(head), sizeof(head)) || head[0] != 0x314e5453u || head[1] < 1 || head[1] > uint32_t(kMaxMeshes)) return false;
    if (head[2] > 200000u || head[3] != kAtlasWords) return false;
    meshes.assign(size_t(head[1]) * kLods, {});
    in.read(reinterpret_cast<char*>(meshes.data()), std::streamsize(meshes.size() * sizeof(Mesh)));
    verts.resize(head[2]);
    in.read(reinterpret_cast<char*>(verts.data()), std::streamsize(verts.size() * sizeof(Vertex)));
    atlas.resize(head[3]);
    in.read(reinterpret_cast<char*>(atlas.data()), std::streamsize(atlas.size() * 4));
    if (!in) return false;
    for (const Mesh& m : meshes)
        if (uint64_t(m.first) + m.count > verts.size()) return false;
    return true;
}

// Built at load from each mesh's far level: its outermost points joined to 8 triangles (a little wider, to cover the same
// ground), for stones of a few pixels.
inline void coarse(std::vector<Vertex>& verts, const std::vector<Mesh>& meshes, std::vector<Mesh>& tiny) {
    tiny.clear();
    for (size_t m = 0; m + 2 < meshes.size(); m += kLods) {
        const Mesh& src = meshes[m + 2];
        Vertex tip[6] = {};
        for (int d = 0; d < 6 && src.count; ++d) {
            const int axis = d / 2;
            const float sign = d & 1 ? -1.0f : 1.0f;
            tip[d] = verts[src.first];
            for (uint32_t i = src.first; i < src.first + src.count; ++i)
                if (verts[i].p[axis] * sign > tip[d].p[axis] * sign) tip[d] = verts[i];
            if (axis < 2) { tip[d].p[0] *= 1.12f; tip[d].p[1] *= 1.12f; }
        }
        // The side points stand near half height: left at the widest point of the mesh they lie under the ground line.
        for (int d = 0; d < 4; ++d) tip[d].p[2] = std::max(tip[d].p[2], 0.55f * tip[4].p[2]);
        tiny.push_back({static_cast<uint32_t>(verts.size()), 24, src.top, 0});
        for (int f = 0; f < 8; ++f) {
            verts.push_back(tip[f & 1]);
            verts.push_back(tip[2 + ((f >> 1) & 1)]);
            verts.push_back(tip[4 + ((f >> 2) & 1)]);
        }
    }
}

// What a stone does to the ground beside it, drawn as fans round its own outline (the widest point above the origin in each
// direction): first the contact (all round, thin), then the shadow, which the vertex shader draws out away from the sun. p: outline
// point and the stone's top; u: 0 in the middle, 1 on the outline; v: 0 contact, 1 shadow. Far stones have the shadow alone.
inline void feet(std::vector<Vertex>& verts, const std::vector<Mesh>& meshes, std::vector<Mesh>& full, std::vector<Mesh>& distant) {
    full.clear(); distant.clear();
    for (size_t m = 0; m + 2 < meshes.size(); m += kLods) {
        const Mesh src = meshes[m + 2];
        const auto fans = [&](int sides, int from) {
            std::vector<float> reach(size_t(sides), 0.05f);
            for (int k = 0; k < sides; ++k) {
                const float a = 6.2831853f * float(k) / float(sides), x = std::cos(a), y = std::sin(a);
                for (uint32_t i = src.first; i < src.first + src.count; ++i)
                    if (verts[i].p[2] >= 0) reach[size_t(k)] = std::max(reach[size_t(k)], verts[i].p[0] * x + verts[i].p[1] * y);
            }
            const Mesh made{static_cast<uint32_t>(verts.size()), uint32_t(3 * sides * (2 - from)), src.top, 0};
            for (int part = from; part < 2; ++part)
                for (int k = 0; k < sides; ++k) {
                    verts.push_back({{0, 0, src.top}, 0, {0, 0, 1}, float(part)});
                    for (const int c : {k, (k + 1) % sides}) {
                        const float a = 6.2831853f * float(c) / float(sides);
                        verts.push_back({{std::cos(a) * reach[size_t(c)], std::sin(a) * reach[size_t(c)], src.top}, 1, {0, 0, 1}, float(part)});
                    }
                }
            return made;
        };
        full.push_back(fans(12, 0));
        distant.push_back(fans(8, 1));
    }
}

inline float hashXY(int x, int y) {
    uint32_t h = static_cast<uint32_t>(x) * 0x8da6b343u ^ static_cast<uint32_t>(y) * 0xd8163841u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return static_cast<float>(h >> 8) / 16777216.0f;
}
inline float noise(float px, float py) {
    const float ix = std::floor(px), iy = std::floor(py);
    float fx = px - ix, fy = py - iy;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    const int x = static_cast<int>(ix), y = static_cast<int>(iy);
    const float a = hashXY(x, y) + (hashXY(x + 1, y) - hashXY(x, y)) * fx, b = hashXY(x, y + 1) + (hashXY(x + 1, y + 1) - hashXY(x, y + 1)) * fx;
    return a + (b - a) * fy;
}
inline float step01(float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); }
// 0 = no pebbles here, 1 = the middle of a drift.
inline float drift(float x, float y) {
    const float qx = x + 70 * noise(x / 110 + 7.3f, y / 110 + 7.3f), qy = y + 70 * noise(x / 110 + 19.1f, y / 110 + 19.1f);
    const float rx = 0.8f * qx + 0.6f * qy, ry = -0.6f * qx + 0.8f * qy;
    const float a = 0.64f * noise(rx / 210, ry / 85) + 0.36f * noise(qx / 47, qy / 47);
    return step01(0.44f, 0.68f, a) * (0.12f + 0.88f * step01(0.28f, 0.60f, noise(x / 520 + 3.7f, y / 520 + 3.7f)));
}

struct Land {
    const float* h = nullptr;   // side * side heights, row 0 north
    int side = 0;
    float spacing = 128, half = 6400, water = -1e9f;
    const uint8_t* weights = nullptr;   // grass, dirt, snow, hard surface per texel
    int w = 0, hgt = 0;
    float left = 0, top = 0, inv = 0;
    float at(float x, float y) const {
        const float fx = std::clamp((x + half) / spacing, 0.0f, float(side - 1) - 0.001f), fy = std::clamp((half - y) / spacing, 0.0f, float(side - 1) - 0.001f);
        const int i = int(fx), j = int(fy);
        const float u = fx - float(i), v = fy - float(j);
        // On the drawn triangle, not the smooth patch between the corners: on a steep quad a stone would float above it.
        const float* p = h + j * side + i;
        const float tl = p[0], tr = p[1], bl = p[side], br = p[side + 1];
        if (spacing < 64.0f && mc2terrain::quadSplitsTrBl(tl, tr, bl, br))   // only the baked fine surface picks its diagonal
            return u + v <= 1 ? tl + (tr - tl) * u + (bl - tl) * v : br + (bl - br) * (1 - u) + (tr - br) * (1 - v);
        return v >= u ? tl + (br - bl) * u + (bl - tl) * v : tl + (tr - tl) * u + (br - tr) * v;
    }
    // How far the ground here stands above the chord of a coarser patch (far levels of detail cut a crest off like that).
    float sag(float x, float y) const {
        float worst = 0;
        for (const float step : {128.0f, 256.0f}) {
            const float x0 = std::floor((x + half) / step) * step - half, y0 = half - std::floor((half - y) / step) * step;
            const float u = (x - x0) / step, v = (y0 - y) / step;
            const float a = at(x0, y0) + (at(x0 + step, y0) - at(x0, y0)) * u, b = at(x0, y0 - step) + (at(x0 + step, y0 - step) - at(x0, y0 - step)) * u;
            worst = std::max(worst, at(x, y) - (a + (b - a) * v));
        }
        return worst;
    }
    void normal(float x, float y, float (&n)[3]) const {
        n[0] = at(x - 16, y) - at(x + 16, y); n[1] = at(x, y - 16) - at(x, y + 16); n[2] = 32;
        const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (float& c : n) c /= l;
    }
    struct Ground { float grass = 0.6f, dirt = 0.3f, snow = 0, hard = 0, rock = 0.1f; bool inside = true; };
    Ground ground(float x, float y) const {
        Ground g;
        if (!weights) return g;
        const float u = (x - left) * inv, v = (top - y) * inv;
        if (!(u >= 0 && v >= 0 && u < 1 && v < 1)) { g.inside = false; return g; }
        const uint8_t* m = weights + 4 * (size_t(int(v * float(hgt))) * size_t(w) + size_t(int(u * float(w))));
        g.grass = m[0] / 255.0f; g.dirt = m[1] / 255.0f; g.snow = m[2] / 255.0f; g.hard = m[3] / 255.0f;
        g.rock = std::max(0.0f, 1.0f - g.grass - g.dirt - g.snow - g.hard);
        return g;
    }
};

// Nothing on concrete, roads, runways, pads or objective places (with a margin: wider round a runway), nothing on painted
// hard surface, nothing under or against a model.
inline bool keptOut(const Land& g, const mc2::clutter::World& world, float x, float y, float r, const std::vector<const mc2::clutter::Site*>& close) {
    using namespace mc2::clutter;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            if (world.at(x + float(i) * (r + 14), y + float(j) * (r + 14)) & (kPaved | kKeepClear | kAsphalt | kRunway)) return true;
            if (world.at(x + float(i) * 90, y + float(j) * 90) & kRunway) return true;
            if (g.ground(x + float(i) * (r + 10), y + float(j) * (r + 10)).hard > 0.10f) return true;
        }
    for (const Site* sp : close) {
        const Site& s = *sp;
        if (std::hypot(x - s.x, y - s.y) > 400) continue;
        if (s.hull.size() >= 6) {
            float out = -1e9f;
            const size_t n = s.hull.size() / 2;
            for (size_t i = 0; i < n; ++i) {
                const float ax = s.hull[2 * i], ay = s.hull[2 * i + 1], bx = s.hull[2 * ((i + 1) % n)], by = s.hull[2 * ((i + 1) % n) + 1];
                const float l = std::max(std::hypot(bx - ax, by - ay), 1e-3f);
                out = std::max(out, ((by - ay) * (x - ax) - (bx - ax) * (y - ay)) / l);
            }
            if (out < r + 6) return true;
        } else if (std::hypot(x - s.x, y - s.y) < std::max(s.hx, s.hy) + r + 4) return true;
    }
    return false;
}

// Three kinds: pebbles (.1 to .3 m) in dense drifts with bare stretches; stones (.3 to 1.2 m) singly and in threes at slope
// feet, on shores, at rock slopes and forest edges; rocks (1.2 to 2.5 m) only where nobody can walk.
inline Field place(const Land& g, const mc2::clutter::World& world, const std::vector<Mesh>& meshes) {
    using mc2::clutter::Site;
    const int across = static_cast<int>(std::ceil(2 * g.half / kRegion));
    const size_t regions = size_t(across) * size_t(across);
    // Two sets of bins (pebbles, larger ones) so that a far region of pebbles is skipped whole.
    std::vector<std::vector<Instance>> bins(regions * 4);   // bins by size, so that a far region of small pieces is skipped whole
    constexpr float kTile = 512.0f;
    const int tiles = static_cast<int>(std::ceil(2 * g.half / kTile));
    std::vector<std::vector<const Site*>> solid(size_t(tiles) * size_t(tiles));
    std::vector<std::vector<const Site*>> trees(size_t(tiles) * size_t(tiles));
    const auto tileOf = [&](float v) { return std::clamp(int((v + g.half) / kTile), 0, tiles - 1); };
    for (const Site& s : world.sites) {
        if (s.type == 4) continue;   // stones may lie by rock objects
        auto& to = s.type == 0 ? trees : solid;
        const int tx = tileOf(s.x), ty = tileOf(s.y);
        for (int j = std::max(ty - 1, 0); j <= std::min(ty + 1, tiles - 1); ++j)
            for (int i = std::max(tx - 1, 0); i <= std::min(tx + 1, tiles - 1); ++i) to[size_t(j) * size_t(tiles) + size_t(i)].push_back(&s);
    }
    const auto tile = [&](float x, float y) { return size_t(tileOf(y)) * size_t(tiles) + size_t(tileOf(x)); };
    uint32_t state = 1;
    const auto seed = [&](int a, int b) { state = static_cast<uint32_t>(hashXY(a, b) * 16777216.0f) * 2654435761u + 1u; };
    const auto next = [&] { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return float(state >> 8) / 16777216.0f; };
    // One piece at (px, py). size is its width. False where it may not lie.
    const auto put = [&](float px, float py, float size, bool pebble, float steepest) {
        if (std::max(std::fabs(px), std::fabs(py)) > g.half - 200) return false;
        const float z = g.at(px, py);
        if (z < g.water + 2 || g.sag(px, py) > 4.0f) return false;   // on a sharp crest it would float at a distance
        float n[3];
        g.normal(px, py, n);
        if (n[2] < steepest) return false;
        if (keptOut(g, world, px, py, 0.6f * size, solid[tile(px, py)])) return false;
        const uint32_t count = uint32_t(meshes.size() / kLods), stone = std::min(uint32_t(next() * float(count)), count - 1);
        const float top = meshes[stone * kLods].top;   // height above the mesh origin per width, 30 % of the whole lies under it
        const float buried = 0.30f + (pebble ? 0.25f : 0.20f) * next();
        float extra = top * (1.0f - (1.0f - buried) / 0.7f);
        // Nothing over half a metre where anything can walk.
        bool walk = false;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i) walk = walk || (world.at(px + float(i) * size, py + float(j) * size) & mc2::clutter::kWalkable) != 0;
        if (walk && size * (top - extra) > 2.5f) {   // bury it deeper first, shrink only what is still too high
            extra = std::min(top - 2.5f / size, 0.75f * top);
            if (size * (top - extra) > 2.5f) size = 2.5f / std::max(top - extra, 0.05f);
        }
        const int rx = std::clamp(int((px + g.half) / kRegion), 0, across - 1), ry = std::clamp(int((py + g.half) / kRegion), 0, across - 1);
        bins[size_t(ry) * size_t(across) + size_t(rx) + (size < 0.95f ? 2 * regions : size < 2.2f ? 0 : size < 5.0f ? regions : 3 * regions)].push_back(
            {px, py, z - extra * size, size, next() * 6.2831853f, n[0], n[1], stone | (uint32_t(std::max(extra, 0.0f) * 1000.0f) << 8)});
        return true;
    };
    const auto rise = [&](float x, float y, float d, float z) {   // how high the ground stands close by
        return std::max({g.at(x - d, y), g.at(x + d, y), g.at(x, y - d), g.at(x, y + d)}) - z;
    };

    // Drifts of 8 to 20 m with many stones, long empty stretches and single stones between: one to three rocks (.8 to 2 m) lead,
    // stones (.3 to .8 m) lie round them, pebbles spread further and a loose gravel skirt (.03 to .2 m) thins out round all.
    // Where: scree under rock faces, feet of slopes, shores, gullies, rock and bare dry earth.
    constexpr float kGroupCell = 56.0f;
    for (int cy = 0; cy < static_cast<int>(2 * g.half / kGroupCell); ++cy)
        for (int cx = 0; cx < static_cast<int>(2 * g.half / kGroupCell); ++cx) {
            seed(cx - 2203, cy + 6151);
            const float x = -g.half + (float(cx) + next()) * kGroupCell, y = -g.half + (float(cy) + next()) * kGroupCell;
            const Land::Ground m = g.ground(x, y);
            if (!m.inside || m.hard > 0.05f || m.snow > 0.5f) continue;
            float gn[3];
            g.normal(x, y, gn);
            const float z = g.at(x, y);
            const float scree = gn[2] > 0.78f ? step01(32.0f, 70.0f, rise(x, y, 90, z)) : 0.0f;
            const float foot = gn[2] > 0.88f ? step01(14.0f, 45.0f, rise(x, y, 100, z)) : 0.0f;
            const float shore = 1.0f - step01(10.0f, 34.0f, z - g.water);
            const float rocky = std::max(step01(0.15f, 0.55f, m.rock), step01(0.03f, 0.12f, 1.0f - gn[2]));
            const float around = 0.25f * (g.at(x - 96, y) + g.at(x + 96, y) + g.at(x, y - 96) + g.at(x, y + 96));
            const float gully = step01(5.0f, 18.0f, around - z);
            const float dry = step01(0.30f, 0.80f, m.dirt + m.rock);
            int beside = 0;
            bool under = false;
            for (const Site* s : trees[tile(x, y)]) {
                const float d = std::hypot(x - s->x, y - s->y);
                if (d < 140) ++beside;
                under = under || d < 30;
            }
            const float edge = !under && beside >= 2 && beside <= 9 ? 1.0f : 0.0f;
            const float favour = std::max({scree, foot, shore, gully, 0.8f * rocky, 0.6f * dry, 0.35f * edge});
            const float patch = step01(0.47f, 0.64f, 0.62f * noise(x / 330 + 5.0f, y / 330 + 5.0f) + 0.38f * noise(x / 130 + 41.0f, y / 130 + 41.0f));
            const float lump = step01(0.20f, 0.60f, noise(x / 250 + 9.0f, y / 250 + 9.0f));   // some drifts large, long stretches empty
            const float strength = std::max(scree, std::min(patch * std::min(0.55f + favour, 1.0f) * 1.5f * lump, 1.0f));
            const bool driftHere = strength > 0.30f && next() < (scree > 0.5f ? 0.95f : 0.35f + strength);
            if (!driftHere) {   // a single stone, rarely
                if (next() < 0.015f + 0.04f * favour && m.snow <= 0.15f) put(x, y, 2.5f + 4.0f * next() * next(), false, 0.70f);
                continue;
            }
            if (m.snow > 0.15f && next() < 0.7f) continue;
            // A drift lies along the contour.
            const float slope = std::hypot(gn[0], gn[1]);
            const float any = next() * 6.2831853f;
            const float ax = slope > 0.02f ? -gn[1] / slope : std::cos(any), ay = slope > 0.02f ? gn[0] / slope : std::sin(any);
            const auto spread = [&](float along, float across2, float& px, float& py) {
                const float a = (next() + next() - 1) * along, b = (next() + next() - 1) * across2;
                px = x + ax * a - ay * b; py = y + ay * a + ax * b;
            };
            float px, py;
            const int leads = static_cast<int>(strength * 2.4f + next());
            for (int t = 0; t < leads; ++t) {
                const float u = next();
                spread(22, 11, px, py);
                put(px, py, 4.5f + 9.0f * u * strength, false, 0.70f);
            }
            const int stones = 2 + static_cast<int>(strength * strength * (26 + 20 * next()));
            for (int t = 0; t < stones; ++t) {
                const float u = next();
                spread(36, 16, px, py);
                put(px, py, 2.0f + 2.8f * u * u, false, 0.70f);
            }
            const int pebbles = 4 + static_cast<int>(strength * strength * (26 + 20 * next()));
            for (int t = 0; t < pebbles; ++t) {
                const float u = next();
                spread(44, 20, px, py);
                put(px, py, 0.9f + 1.2f * u * u, true, 0.72f);
            }
            const int gravel = 8 + static_cast<int>(strength * strength * 70);
            for (int t = 0; t < gravel; ++t) {
                const float u = next();
                spread(40, 20, px, py);
                put(px, py, 0.2f + 0.7f * u * u, true, 0.72f);
            }
        }

    // The band along the shore, just above the water.
    constexpr float kShoreCell = 22.0f;
    for (int cy = 0; cy < static_cast<int>(2 * g.half / kShoreCell); ++cy)
        for (int cx = 0; cx < static_cast<int>(2 * g.half / kShoreCell); ++cx) {
            seed(cx + 6007, cy + 1009);
            const float x = -g.half + (float(cx) + next()) * kShoreCell, y = -g.half + (float(cy) + next()) * kShoreCell;
            const float z = g.at(x, y);
            if (z < g.water + 2 || z > g.water + 26) continue;
            const Land::Ground m = g.ground(x, y);
            if (!m.inside || m.hard > 0.05f || m.snow > 0.5f || noise(x / 140 + 31.0f, y / 140 + 31.0f) < 0.30f) continue;
            const int count = 3 + static_cast<int>(next() * 8);
            for (int t = 0; t < count; ++t) {
                const float u = next(), px = x + (next() - 0.5f) * kShoreCell, py = y + (next() - 0.5f) * kShoreCell;
                put(px, py, t == 0 ? 3.0f + 5.0f * u * u : 0.8f + 2.2f * u * u, t != 0, 0.70f);
            }
        }

    // Rocks, only where nobody can walk: at the foot of cliffs and on rock slopes.
    constexpr float kRockCell = 80.0f;
    for (int cy = 0; cy < static_cast<int>(2 * g.half / kRockCell); ++cy)
        for (int cx = 0; cx < static_cast<int>(2 * g.half / kRockCell); ++cx) {
            seed(cx + 811, cy + 3571);
            const float x = -g.half + (float(cx) + next()) * kRockCell, y = -g.half + (float(cy) + next()) * kRockCell;
            const Land::Ground m = g.ground(x, y);
            if (!m.inside || m.hard > 0.02f || m.snow > 0.5f) continue;
            float gn[3];
            g.normal(x, y, gn);
            const bool rocky = gn[2] < 0.92f || m.rock > 0.3f || rise(x, y, 100, g.at(x, y)) > 40.0f;
            if (!rocky || next() > 0.45f) continue;
            const int count = 1 + static_cast<int>(next() * 3);
            float lead = 0;
            for (int t = 0; t < count; ++t) {
                const float u = next();
                const float size = t == 0 ? 7.0f + 6.0f * u * u : lead * (0.35f + 0.3f * u);
                if (t == 0) lead = size;
                const float a = next() * 6.2831853f, r = t == 0 ? 0.0f : lead * (0.6f + 0.4f * next());
                const float px = x + r * std::cos(a), py = y + r * std::sin(a);
                bool walk = false;
                for (int j = -1; j <= 1; ++j)
                    for (int i = -1; i <= 1; ++i) walk = walk || (world.at(px + float(i) * size, py + float(j) * size) & mc2::clutter::kWalkable) != 0;
                if (!walk) put(px, py, size, false, 0.62f);
            }
        }

    Field f;
    for (const auto& b : bins) {
        if (b.empty()) continue;
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f}, biggest = 0;
        for (const Instance& in : b) {
            const float p[3] = {in.x, in.y, in.z};
            for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
            biggest = std::max(biggest, in.size);
        }
        const float r = 0.5f * std::hypot(std::hypot(hi[0] - lo[0], hi[1] - lo[1]), hi[2] - lo[2]) + 16;
        f.regions.push_back({(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2, r, biggest, uint32_t(f.instances.size()), uint32_t(b.size())});
        f.instances.insert(f.instances.end(), b.begin(), b.end());
    }
    return f;
}

// The mesh sets the one stones pass draws: each with its own pack (meshes and atlas) and its own list of places. A further
// set is one more row. own: 0 = the colour of the ground under it (stones), 1 = the colour of its own atlas.
struct Set {
    const char* pack;
    float own;
    Field (*place)(const Land&, const mc2::clutter::World&, const std::vector<Mesh>&);
};
inline const Set kSets[] = {
    {"data/terrain_stones/stones.pak", 0.0f, place},
};
inline constexpr int kSetCount = int(sizeof(kSets) / sizeof(kSets[0]));
}  // namespace mc2::stones

// airfield_wear_table.h -- edge distance of mc2_01's concrete and roads, built on the main thread from the hard-surface field
// (cement words + road art, the same data the ground is drawn from). Read by the ground shader (appended to the cement-word
// buffer) and by CPU placement (grass, rubble): call airfieldTable() once on the main thread, then airfieldAt() anywhere.
// Switch MC2_AIRFIELD_WORN, default on (off on weak cards). Drawing only.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

#include "../../RenderCore/AirfieldWear.h"
#include "../../RenderCore/TreeCanopy.h"   // canopy::currentMission
#include "../../mclib/mapdata.h"
#include "../../mclib/terrain.h"
#include "Gates/ground_looks.h"
#include "gos_terrain_indirect.h"
#include "terrain_field_store.h"

namespace mc2airfield {

// The mission being played, set by Mission::init and Mission::load. Not the command line's `missionName`: a campaign or a
// loaded game does not set that one.
inline bool g_isAirfieldMission = false;
inline void setMission(std::string_view name) {
    name = name.substr(name.find_last_of("/\\") + 1);
    name = name.substr(0, name.find('.'));
    g_isAirfieldMission = false;
    for (int i = 0; i < static_cast<int>(std::size(kAwMissions)); ++i)
        if (const std::string_view stem = kAwMissions[i]; name.size() == stem.size() &&
            std::equal(name.begin(), name.end(), stem.begin(), [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; })) {
            g_isAirfieldMission = true;
            g_awSite = i;
        }
}

inline bool active() {
    return mc2::options::wornLook() && g_isAirfieldMission;   // wornLook: the switch, and off on weak cards unless asked for
}

// The outlines on the ground of the mission's buildings, fences and wrecks (world x y, four corners), filled at mission load
// by code/airfield_footprints.h.
struct Footprint { float p[4][2]; };
inline std::vector<Footprint> g_footprints;
struct TreeSpot { float x, y; };
inline std::vector<TreeSpot> g_trees;   // their roots break the concrete
inline uint32_t g_footVersion = 0;

struct Table {
    std::vector<uint32_t> words;   // AW_NX x AW_NY, see awCornerDist / awCornerWall
    std::vector<uint8_t> runway;   // AW_NX x AW_NY, 1 = runway tile (no blades)
    std::vector<uint32_t> trees;   // AW_NX x AW_NY, four corner bytes: how much tree roots are at work there
    uint64_t version = 0;          // the cement-word and footprint versions it was built from
};
inline Table g_table;

// Main thread, once the mission's cement words are in the field store; rebuilt when they change.
inline const Table& airfieldTable() {
    const mc2terrain::TerrainFieldStore* store = gos_TerrainFieldStore();
    const uint64_t version = store ? store->cementVersion() : 0;
    const uint64_t key = version + (static_cast<uint64_t>(g_footVersion) << 40);
    if (version == 0 || g_table.version == key || !Terrain::mapData) return g_table;
    const int w = AW_NX + 1, h = AW_NY + 1;
    std::vector<float> d(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            d[static_cast<size_t>(y) * w + x] =
                gos_terrain_indirect::HardSurfaceCoverage(AW_X0 + x * AW_CELL, AW_Y0 + y * AW_CELL) > 0.5f ? 1e4f : 0.0f;
    // close holes and one-tile notches (up to 32 wu): the coverage has square gaps that showed as square holes of earth.
    // Two cells out, then two cells back in; an outline that is straight or bulges keeps its place.
    for (const float grow : {1e4f, 0.0f}) {
        for (int pass = 0; pass < 2; ++pass) {
            const std::vector<float> was = d;
            for (int y = 1; y < h - 1; ++y)
                for (int x = 1; x < w - 1; ++x) {
                    const size_t at = static_cast<size_t>(y) * w + x;
                    for (int oy = -1; oy <= 1; ++oy)
                        for (int ox = -1; ox <= 1; ++ox)
                            if (was[at + oy * w + ox] == grow) d[at] = grow;
                }
        }
    }
    // Other missions than mc2_01: only the wide pads are worn. What is narrower than 13 cells (104 wu) is a country road and keeps its asphalt: six cells in,
    // then six out again, square like the pads. mc2_01's roads belong to its airfield.
    std::vector<uint8_t> pad(d.size(), 1);
    if (g_awSite != 0) {
        for (size_t i = 0; i < d.size(); ++i) pad[i] = d[i] > 0.0f;
        for (const uint8_t spread : {uint8_t{0}, uint8_t{1}})
            for (int pass = 0; pass < 12; ++pass) {   // one cell along x, then one along y, six times
                const std::vector<uint8_t> was = pad;
                const int step = pass & 1 ? w : 1;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x) {
                        const size_t at = static_cast<size_t>(y) * w + x;
                        const bool lo = pass & 1 ? y > 0 : x > 0, hi = pass & 1 ? y + 1 < h : x + 1 < w;
                        if ((lo && was[at - step] == spread) || (hi && was[at + step] == spread)) pad[at] = spread;
                    }
            }
    }
    // two-pass chamfer distance to the nearest point that is not hard surface
    const auto relax = [&](int x, int y, int ox, int oy, float step) {
        if (x + ox < 0 || y + oy < 0 || x + ox >= w || y + oy >= h) return;
        float& v = d[static_cast<size_t>(y) * w + x];
        v = std::min(v, d[static_cast<size_t>(y + oy) * w + x + ox] + step);
    };
    const float kA = AW_CELL, kD = AW_CELL * 1.41421356f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            relax(x, y, -1, 0, kA); relax(x, y, 0, -1, kA); relax(x, y, -1, -1, kD); relax(x, y, 1, -1, kD);
        }
    for (int y = h - 1; y >= 0; --y)
        for (int x = w - 1; x >= 0; --x) {
            relax(x, y, 1, 0, kA); relax(x, y, 0, 1, kA); relax(x, y, 1, 1, kD); relax(x, y, -1, 1, kD);
        }
    const float half = Terrain::halfVerticesMapSide * Terrain::worldUnitsPerVertex;
    const auto runway = [&](float wx, float wy) {
        const long col = static_cast<long>((wx + half) / Terrain::worldUnitsPerVertex);
        const long row = static_cast<long>((half - wy) / Terrain::worldUnitsPerVertex);
        if (row < 0 || col < 0 || row >= Terrain::realVerticesMapSide - 1 || col >= Terrain::realVerticesMapSide - 1) return false;
        Overlays kind = INVALID_OVERLAY;
        DWORD offset = 0;
        Terrain::mapData->getOverlay(row, col, kind, offset);
        return kind == RUNWAY;
    };
    // Tree strength at the corner points: full within 9 m of a trunk, gone by 22 m. Only there is the concrete badly broken.
    std::vector<float> tree(d.size(), 0.0f);
    for (const TreeSpot& t : g_trees) {
        const int x0 = std::max(0, static_cast<int>((t.x - 112.0f - AW_X0) / AW_CELL)), x1 = std::min(w - 1, static_cast<int>((t.x + 112.0f - AW_X0) / AW_CELL) + 1);
        const int y0 = std::max(0, static_cast<int>((t.y - 112.0f - AW_Y0) / AW_CELL)), y1 = std::min(h - 1, static_cast<int>((t.y + 112.0f - AW_Y0) / AW_CELL) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float r = std::hypot(AW_X0 + x * AW_CELL - t.x, AW_Y0 + y * AW_CELL - t.y);
                float& v = tree[static_cast<size_t>(y) * w + x];
                v = std::max(v, std::clamp((110.0f - r) / 65.0f, 0.0f, 1.0f));
            }
    }
    {   // where roots reach the concrete at all (one line in the log)
        int n = 0; float sx = 0.0f, sy = 0.0f, best = 0.0f;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t at = static_cast<size_t>(y) * w + x;
                if (tree[at] > 0.3f && d[at] > 8.0f) { ++n; sx += AW_X0 + x * AW_CELL; sy += AW_Y0 + y * AW_CELL; best = std::max(best, tree[at]); }
            }
        fprintf(stderr, "[AIRFIELD] roots: corners=%d strongest=%.2f middle %.0f %.0f\n", n, best, n ? sx / n : 0.0f, n ? sy / n : 0.0f);
    }
    g_table.trees.assign(static_cast<size_t>(AW_NX) * AW_NY, 0);
    for (int y = 0; y < AW_NY; ++y)
        for (int x = 0; x < AW_NX; ++x)
            for (int k = 0; k < 4; ++k)
                g_table.trees[static_cast<size_t>(y) * AW_NX + x] |=
                    static_cast<uint32_t>(tree[static_cast<size_t>(y + (k >> 1)) * w + x + (k & 1)] * 255.0f + 0.5f) << (8 * k);
    // distance to the nearest building, fence or wreck outline (15 = none near), at the same corner points
    std::vector<float> wall(d.size(), 15.0f);
    for (const Footprint& f : g_footprints) {
        float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
        for (int k = 0; k < 4; ++k)
            for (int a = 0; a < 2; ++a) { lo[a] = std::min(lo[a], f.p[k][a]); hi[a] = std::max(hi[a], f.p[k][a]); }
        const int x0 = std::max(0, static_cast<int>((lo[0] - 16.0f - AW_X0) / AW_CELL)), x1 = std::min(w - 1, static_cast<int>((hi[0] + 16.0f - AW_X0) / AW_CELL) + 1);
        const int y0 = std::max(0, static_cast<int>((lo[1] - 16.0f - AW_Y0) / AW_CELL)), y1 = std::min(h - 1, static_cast<int>((hi[1] + 16.0f - AW_Y0) / AW_CELL) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float px = AW_X0 + x * AW_CELL, py = AW_Y0 + y * AW_CELL;
                float left = -1e9f, right = -1e9f;   // largest signed distance past an edge, for either winding
                for (int k = 0; k < 4; ++k) {
                    const float ax = f.p[k][0], ay = f.p[k][1], bx = f.p[(k + 1) & 3][0], by = f.p[(k + 1) & 3][1];
                    const float s = ((by - ay) * (px - ax) - (bx - ax) * (py - ay)) / std::max(std::hypot(bx - ax, by - ay), 1e-3f);
                    left = std::max(left, s); right = std::max(right, -s);
                }
                float& v = wall[static_cast<size_t>(y) * w + x];
                const float out = std::min(left, right);   // < 0 inside the outline: nothing is painted deep inside a thing
                if (out > -4.0f) v = std::min(v, std::max(0.0f, out));
            }
    }
    g_table.words.assign(static_cast<size_t>(AW_NX) * AW_NY, 0);
    g_table.runway.assign(static_cast<size_t>(AW_NX) * AW_NY, 0);
    for (int y = 0; y < AW_NY; ++y)
        for (int x = 0; x < AW_NX; ++x) {
            const size_t corner = static_cast<size_t>(y) * w + x;
            if (!pad[corner] && !pad[corner + 1] && !pad[corner + w] && !pad[corner + w + 1]) continue;   // word 0: no worn paving here
            uint32_t word = 0;
            for (int k = 0; k < 4; ++k) {
                const size_t at = static_cast<size_t>(y + (k >> 1)) * w + x + (k & 1);
                // the sample just outside counts as the edge: half a cell less inside
                const uint32_t edge = static_cast<uint32_t>(std::clamp((d[at] - 0.5f * AW_CELL) * 0.5f, 0.0f, 15.0f) + 0.5f);
                const uint32_t foot = static_cast<uint32_t>(std::clamp(wall[at], 0.0f, 15.0f) + 0.5f);
                word |= (edge | (foot << 4)) << (8 * k);
            }
            if (runway(AW_X0 + (x + 0.5f) * AW_CELL, AW_Y0 + (y + 0.5f) * AW_CELL)) g_table.runway[static_cast<size_t>(y) * AW_NX + x] = 1;
            g_table.words[static_cast<size_t>(y) * AW_NX + x] = word;
        }
    g_table.version = key;
    {   // where the runway really lies (world box of its cells), for the painted crosses
        float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
        for (int y = 0; y < AW_NY; ++y)
            for (int x = 0; x < AW_NX; ++x)
                if (g_table.runway[static_cast<size_t>(y) * AW_NX + x]) {
                    const float p[2] = {AW_X0 + (x + 0.5f) * AW_CELL, AW_Y0 + (y + 0.5f) * AW_CELL};
                    for (int a = 0; a < 2; ++a) { lo[a] = std::min(lo[a], p[a]); hi[a] = std::max(hi[a], p[a]); }
                }
        fprintf(stderr, "[AIRFIELD] runway x %.0f..%.0f y %.0f..%.0f\n", lo[0], hi[0], lo[1], hi[1]);
        for (float wy = lo[1] + 4.0f; wy < hi[1]; wy += 64.0f) {
            int n = 0; float a = 1e9f, b = -1e9f;
            for (float wx = lo[0]; wx <= hi[0]; wx += 8.0f)
                if (runway(wx, wy)) { ++n; a = std::min(a, wx); b = std::max(b, wx); }
            fprintf(stderr, "[AIRFIELD] runway row y=%.0f cells=%d x %.0f..%.0f\n", wy, n, a, b);
        }
    }
    return g_table;
}

// Edge distance and runway flag at a world point; false off the table. Reads the built table only.
inline bool edgeAt(float wx, float wy, float& dist, float& noGrass) {
    const float px = (wx - AW_X0) / AW_CELL, py = (wy - AW_Y0) / AW_CELL;
    if (!(px >= 0.0f && py >= 0.0f && px < AW_NX && py < AW_NY) || g_table.words.empty()) return false;
    const int x = static_cast<int>(px), y = static_cast<int>(py);
    const uint32_t word = g_table.words[static_cast<size_t>(y) * AW_NX + x];
    dist = awCornerDist(word, px - x, py - y);
    noGrass = g_table.runway[static_cast<size_t>(y) * AW_NX + x] ? 1.0f : 0.0f;
    return true;
}

// The whole mask at a world point, walls included; all zero off the airfield and off the hard surface. .grass is high in
// joints, cracks and at edges (also in the runway's joints) and near 0 on open surface.
inline AirfieldWear airfieldAt(float wx, float wy) {
    float dist = 0.0f, noGrass = 0.0f;
    if (!edgeAt(wx, wy, dist, noGrass)) return AirfieldWear{};
    const float px = (wx - AW_X0) / AW_CELL, py = (wy - AW_Y0) / AW_CELL;
    const uint32_t word = g_table.words[static_cast<size_t>(py) * AW_NX + static_cast<size_t>(px)];
    const float tree = awCornerTree(g_table.trees[static_cast<size_t>(py) * AW_NX + static_cast<size_t>(px)], px - std::floor(px), py - std::floor(py));
    return awWall(awEval(wx, wy, dist, noGrass, tree), wx, wy, awCornerWall(word, px - std::floor(px), py - std::floor(py)));
}
}

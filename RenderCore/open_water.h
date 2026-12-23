#pragma once
// 1091 (owner 12-22): waves and foam only where the open sea reaches the map edge; lakes, rivers and ponds are still.
// One value 0..1 per map vertex, built at map load from the heights and the water level: 0 on still water, 1 on the open sea, falling
// smoothly to 0 up an inlet, a channel or a river narrower than about 300 wu. The water and ground shaders multiply the surf by it
// (shaders/vulkan/include/shore_surf.slang ssOpenSea). Pure: the same map gives the same field, in integer steps, on every machine.
#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace mc2::openwater {

constexpr int kCellWu = 128;          // world units between two map vertices
constexpr int kCoreCells2 = 4;        // squared vertex distance to the nearest land: from 2 cells (256 wu) on, water is wide
constexpr int kReachWu = 384;         // the wide water's own shore, up to here from it, is full open sea (a pit or a corner inlet one step past it too)
constexpr int kFadeWu = 768;          // then the sea fades out over this run into a narrow channel or up a river
constexpr float kOpenShare = 0.75f;   // open sea: the longest unbroken stretch of map edge a body covers is >= 75 % of one map side
constexpr float kLogShare = 0.004f;   // bodies of at least 0.4 % of the map are named in the log line
constexpr int kPondCells = 4;         // a body of at most this many vertices is a pit or a crater, no lake: it takes the water around it
constexpr int kPondNearCells = 5;     // ... when it lies this close (vertices, either axis) to an open body's water; farther inland it is a still pond

struct Body {
    int cells = 0;       // vertices below the water level
    int edgeRun = 0;     // longest unbroken run of map-edge vertices, walking round the edge
    float edgeShare = 0; // edgeRun in map sides (side - 1 vertices): 0 .. 4
    bool open = false;   // the verdict (the rule, or the map's override)
};

struct Field {
    std::vector<float> value;   // side * side, x + y * side like the heights
    std::vector<Body> bodies;   // largest first
};

// override: -1 = the rule, 0 = every body is still, 1 = every body is open sea ([Water] OpenSea in the map's .fit).
inline Field build(std::span<const float> heights, int side, float waterLevel, int override = -1) {
    Field out;
    if (side < 2 || heights.size() < static_cast<size_t>(side) * side) return out;
    const size_t n = static_cast<size_t>(side) * side;
    out.value.assign(n, 0.0f);
    std::vector<int> label(n, -1);
    auto wet = [&](size_t i) { return heights[i] < waterLevel; };
    // Bodies: 8-connected vertices below the water level (the drawn ground joins water across a quad's diagonal too).
    std::vector<size_t> queue;
    queue.reserve(n);
    std::vector<Body> found;
    for (size_t s = 0; s < n; ++s) {
        if (!wet(s) || label[s] >= 0) continue;
        const int id = static_cast<int>(found.size());
        Body b;
        queue.assign(1, s);
        label[s] = id;
        for (size_t q = 0; q < queue.size(); ++q) {
            const size_t i = queue[q];
            ++b.cells;
            const int x = static_cast<int>(i % side), y = static_cast<int>(i / side);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int ax = x + dx, ay = y + dy;
                    if ((dx | dy) == 0 || ax < 0 || ay < 0 || ax >= side || ay >= side) continue;
                    const size_t j = static_cast<size_t>(ax) + static_cast<size_t>(ay) * side;
                    if (wet(j) && label[j] < 0) { label[j] = id; queue.push_back(j); }
                }
        }
        found.push_back(b);
    }
    // The edge ring, clockwise from the north-west corner: 4 * (side - 1) vertices.
    std::vector<int> ring;
    ring.reserve(4 * (side - 1));
    for (int x = 0; x < side - 1; ++x) ring.push_back(label[x]);
    for (int y = 0; y < side - 1; ++y) ring.push_back(label[(side - 1) + static_cast<size_t>(y) * side]);
    for (int x = side - 1; x > 0; --x) ring.push_back(label[x + static_cast<size_t>(side - 1) * side]);
    for (int y = side - 1; y > 0; --y) ring.push_back(label[static_cast<size_t>(y) * side]);
    const int ringLen = static_cast<int>(ring.size());
    for (int id = 0; id < static_cast<int>(found.size()); ++id) {
        int start = -1;   // a vertex of the ring that is not this body, so no run is cut in two where the walk begins
        for (int i = 0; i < ringLen && start < 0; ++i) if (ring[i] != id) start = i;
        int best = 0, run = 0;
        if (start < 0) best = ringLen;
        else for (int i = 1; i <= ringLen; ++i) {
            run = ring[(start + i) % ringLen] == id ? run + 1 : 0;
            best = std::max(best, run);
        }
        Body& b = found[id];
        b.edgeRun = best;
        b.edgeShare = static_cast<float>(best) / static_cast<float>(side - 1);
        b.open = override >= 0 ? override != 0 : b.edgeShare >= kOpenShare;
    }
    // Wide water of the open bodies: 2 cells or more from any land (the map edge is no land, the sea goes on past it).
    constexpr int kFar = 1 << 30;
    std::vector<int> dist(n, kFar);
    auto landNear = [&](int x, int y) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx * dx + dy * dy >= kCoreCells2) continue;
                const int ax = x + dx, ay = y + dy;
                if (ax < 0 || ay < 0 || ax >= side || ay >= side) continue;
                if (!wet(static_cast<size_t>(ax) + static_cast<size_t>(ay) * side)) return true;
            }
        return false;
    };
    for (size_t i = 0; i < n; ++i)
        if (label[i] >= 0 && found[label[i]].open && !landNear(static_cast<int>(i % side), static_cast<int>(i / side))) dist[i] = 0;
    // Distance from the wide water through the body (8 neighbours, 128 / 181 wu), by repeated sweeps: the grid is small.
    for (bool changed = true; changed;) {
        changed = false;
        for (int pass = 0; pass < 2; ++pass)
            for (int k = 0; k < static_cast<int>(n); ++k) {
                const size_t i = pass == 0 ? static_cast<size_t>(k) : n - 1 - k;
                if (label[i] < 0 || !found[label[i]].open) continue;
                const int x = static_cast<int>(i % side), y = static_cast<int>(i / side);
                int d = dist[i];
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int ax = x + dx, ay = y + dy;
                        if ((dx | dy) == 0 || ax < 0 || ay < 0 || ax >= side || ay >= side) continue;
                        const size_t j = static_cast<size_t>(ax) + static_cast<size_t>(ay) * side;
                        if (label[j] != label[i] || dist[j] == kFar) continue;
                        d = std::min(d, dist[j] + (dx != 0 && dy != 0 ? 181 : kCellWu));
                    }
                changed = changed || d != dist[i];   // d never grows: it starts at dist[i]
                dist[i] = d;
            }
    }
    auto fade = [](int d) {
        if (d <= kReachWu) return 1.0f;
        if (d >= kReachWu + kFadeWu) return 0.0f;
        const float t = static_cast<float>(d - kReachWu) / static_cast<float>(kFadeWu);
        return 1.0f - t * t * (3.0f - 2.0f * t);
    };
    for (size_t i = 0; i < n; ++i)
        if (label[i] >= 0 && dist[i] != kFar) out.value[i] = fade(dist[i]);
    // Land: the value of the nearest water vertex (the lowest of equally near ones), so the beach of a lake beside the sea stays still.
    // No reach limit: the surf marks the ground by its height alone (shore_surf.slang ssGround), however far a flat beach runs inland.
    // Distance through the land as above (128 / 181 wu), by repeated sweeps; (distance, value) only ever falls, so it ends.
    // A pit or a crater (kPondCells) next to the open sea (kPondNearCells) is no water here: it and its beach take the value of the real water around them, so a beach vertex
    // dug below the plane, or a basin the drawn ground lifts (terrain_visual_smooth.h fillShallowPonds), never stills an open coast.
    std::vector<char> pit(found.size(), 0);
    for (size_t i = 0; i < n; ++i) {
        if (label[i] < 0 || found[label[i]].cells > kPondCells || pit[label[i]]) continue;
        const int x = static_cast<int>(i % side), y = static_cast<int>(i / side);
        for (int ay = std::max(0, y - kPondNearCells); ay <= std::min(side - 1, y + kPondNearCells) && !pit[label[i]]; ++ay)
            for (int ax = std::max(0, x - kPondNearCells); ax <= std::min(side - 1, x + kPondNearCells); ++ax) {
                const int l = label[static_cast<size_t>(ax) + static_cast<size_t>(ay) * side];
                if (l >= 0 && found[l].open && found[l].cells > kPondCells) { pit[label[i]] = 1; break; }
            }
    }
    auto water = [&](size_t i) { return label[i] >= 0 && !pit[label[i]]; };
    std::vector<int> landD(n, kFar);
    for (size_t i = 0; i < n; ++i)
        if (water(i)) landD[i] = 0;
    for (bool changed = true; changed;) {
        changed = false;
        for (int pass = 0; pass < 2; ++pass)
            for (int k = 0; k < static_cast<int>(n); ++k) {
                const size_t i = pass == 0 ? static_cast<size_t>(k) : n - 1 - k;
                if (water(i)) continue;
                const int x = static_cast<int>(i % side), y = static_cast<int>(i / side);
                int d = landD[i];
                float v = out.value[i];
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int ax = x + dx, ay = y + dy;
                        if ((dx | dy) == 0 || ax < 0 || ay < 0 || ax >= side || ay >= side) continue;
                        const size_t j = static_cast<size_t>(ax) + static_cast<size_t>(ay) * side;
                        if (landD[j] == kFar) continue;
                        const int dj = landD[j] + (dx != 0 && dy != 0 ? 181 : kCellWu);
                        if (dj < d || (dj == d && out.value[j] < v)) { d = dj; v = out.value[j]; }
                    }
                changed = changed || d != landD[i] || v != out.value[i];
                landD[i] = d;
                out.value[i] = v;
            }
    }
    std::stable_sort(found.begin(), found.end(), [](const Body& a, const Body& b) { return a.cells > b.cells; });
    out.bodies = std::move(found);
    return out;
}

// The log line: every body of at least 0.4 % of the map, with its size, edge stretch and verdict.
inline std::string describe(const Field& f, int side, int override) {
    std::string s = "side=" + std::to_string(side) + (override < 0 ? " rule" : override ? " OpenSea=1" : " OpenSea=0");
    const double all = static_cast<double>(side) * side;
    for (const Body& b : f.bodies) {
        if (b.cells < kLogShare * all) continue;
        const int size10 = static_cast<int>(1000.0 * b.cells / all + 0.5), edge = static_cast<int>(100.0f * b.edgeShare + 0.5f);
        s += " | " + std::to_string(size10 / 10) + "." + std::to_string(size10 % 10) + "% edge " + std::to_string(edge) + "% "
           + (b.open ? "open sea" : "still");
    }
    return s;
}

}   // namespace mc2::openwater

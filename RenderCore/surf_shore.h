// The coast as the surf feels it, one record per vertex of the fine height grid (32 wu), built at map load and at every change of the terrain.
// Real waves turn toward the beach in shallow water. So the swell's phase near a coast follows a soft, wide picture of that coast: bays, notches,
// sand heads and every ripple of the shoreline smaller than a few hundred wu are blurred out of it. It is no distance to the shoreline: no crest
// repeats its shape (owner: no lines parallel to every shore, no rings). Read by shaders/vulkan/include/shore_surf.slang (ssShore).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <queue>
#include <span>
#include <utility>
#include <vector>

namespace mc2::surfshore {

struct Shore {
    float phase = 0;           // wave periods by which the swell arrives later here
    float dirX = 0, dirY = 0;  // toward the land, wide view; shorter than 1 where the coast has no clear side
    float climb = 0;           // height (wu) the water must rise ABOVE the ground here before it can get here: 0 on an open beach, more behind a ridge
};
static_assert(sizeof(Shore) == 16);

constexpr float kCell = 32.0f;
constexpr float kWaveWu = 114.0f;     // length of the main swell: shore_surf.slang SS_K0
constexpr float kBlurWu = 190.0f;     // half width of each of the three passes that soften the coast
constexpr float kAlongWu = 1400.0f;   // along a coast the arrival drifts over this length ...
constexpr float kAlongPeriods = 1.1f; // ... by this much at most, so a crest does not reach the whole coast in one stroke
constexpr float kFloodWu = 9.0f;      // no wave climbs higher
constexpr float kClimbMax = 20.0f;

// Squared distance (cells) to the nearest cell whose entry is 0 (Felzenszwalb and Huttenlocher, one row or column at a time).
inline void distanceRow(std::vector<float>& f, std::vector<float>& out, std::vector<int>& v, std::vector<float>& z) {
    const int n = static_cast<int>(f.size());
    int k = 0;
    v[0] = 0; z[0] = -1e20f; z[1] = 1e20f;
    for (int q = 1; q < n; ++q) {
        const auto cross = [&](int p) {
            const auto a = static_cast<float>(q), b = static_cast<float>(p);
            return ((f[q] + a * a) - (f[p] + b * b)) / (2.0f * (a - b));
        };
        float s = cross(v[k]);
        while (s <= z[k]) s = cross(v[--k]);
        v[++k] = q; z[k] = s; z[k + 1] = 1e20f;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < static_cast<float>(q)) ++k;
        const auto d = static_cast<float>(q - v[k]);
        out[q] = d * d + f[v[k]];
    }
}
inline std::vector<float> distanceTo(const std::vector<char>& target, int side) {
    constexpr float kFar = 1.0e8f;
    std::vector<float> g(target.size()), f(side), out(side), z(static_cast<size_t>(side) + 1);
    std::vector<int> v(side);
    for (size_t i = 0; i < g.size(); ++i) g[i] = target[i] ? 0.0f : kFar;
    for (int x = 0; x < side; ++x) {
        for (int y = 0; y < side; ++y) f[y] = g[static_cast<size_t>(y) * side + x];
        distanceRow(f, out, v, z);
        for (int y = 0; y < side; ++y) g[static_cast<size_t>(y) * side + x] = out[y];
    }
    for (int y = 0; y < side; ++y) {
        std::copy_n(g.begin() + static_cast<ptrdiff_t>(y) * side, side, f.begin());
        distanceRow(f, out, v, z);
        for (int x = 0; x < side; ++x) g[static_cast<size_t>(y) * side + x] = std::sqrt(out[x]);
    }
    return g;
}
// Three box passes: nearly a Gaussian, the same cost for every width. The edge value goes on past the map.
inline void soften(std::vector<float>& f, int side, int half) {
    std::vector<float> line(side), sum(static_cast<size_t>(side) + 1);
    const auto pass = [&](size_t first, size_t step) {
        for (int i = 0; i < side; ++i) line[i] = f[first + step * i];
        sum[0] = 0;
        for (int i = 0; i < side; ++i) sum[i + 1] = sum[i] + (line[i] - line[0]);
        const float last = line[side - 1] - line[0];
        for (int i = 0; i < side; ++i) {
            const int a = std::clamp(i - half, 0, side - 1), b = std::clamp(i + half, 0, side - 1);
            const float past = static_cast<float>(i + half - b) * last;   // before the first cell the offset is 0
            f[first + step * i] = line[0] + (sum[b + 1] - sum[a] + past) / static_cast<float>(2 * half + 1);
        }
    };
    for (int k = 0; k < 3; ++k) {
        for (int y = 0; y < side; ++y) pass(static_cast<size_t>(y) * side, 1);
        for (int x = 0; x < side; ++x) pass(static_cast<size_t>(x), static_cast<size_t>(side));
    }
}
// Smooth noise 0..1 for the drift along the coast.
inline float drift(float x, float y) {
    const auto hash = [](float a, float b) { const float s = std::sin(a * 12.9898f + b * 78.233f) * 43758.547f; return s - std::floor(s); };
    const float ix = std::floor(x), iy = std::floor(y);
    const auto ease = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const float u = ease(x - ix), v = ease(y - iy);
    const float a = hash(ix, iy), b = hash(ix + 1, iy), c = hash(ix, iy + 1), d = hash(ix + 1, iy + 1);
    return (a + (b - a) * u) * (1 - v) + (c + (d - c) * u) * v;
}

// heights: side x side, row 0 north, vertex (i, j) at (i * 32 - halfMap, halfMap - j * 32). Pure: the same heights give the same coast.
inline std::vector<Shore> build(std::span<const float> heights, int side, float sea, float halfMap) {
    std::vector<Shore> out(heights.size());
    const size_t n = heights.size();
    if (side < 2 || n != static_cast<size_t>(side) * side) return out;
    std::vector<char> wet(n), dry(n);
    size_t water = 0;
    for (size_t i = 0; i < n; ++i) { wet[i] = heights[i] < sea; dry[i] = !wet[i]; water += wet[i]; }
    if (water == 0 || water == n) return out;
    const auto toWater = distanceTo(wet, side), toLand = distanceTo(dry, side);

    std::vector<float> coast(n);   // wu, below 0 at sea, above 0 on land
    for (size_t i = 0; i < n; ++i) coast[i] = kCell * std::clamp(wet[i] ? 0.5f - toLand[i] : toWater[i] - 0.5f, -60.0f, 60.0f);
    soften(coast, side, static_cast<int>(kBlurWu / kCell + 0.5f));
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const size_t i = static_cast<size_t>(y) * side + x;
            const auto inside = [&](int k) { return std::clamp(k, 0, side - 1); };
            const int x0 = inside(x - 1), x1 = inside(x + 1), y0 = inside(y - 1), y1 = inside(y + 1);
            const auto at = [&](int cx, int cy) { return coast[static_cast<size_t>(cy) * side + cx]; };
            Shore& s = out[i];
            s.dirX = (at(x1, y) - at(x0, y)) / (kCell * static_cast<float>(x1 - x0));
            s.dirY = (at(x, y0) - at(x, y1)) / (kCell * static_cast<float>(y1 - y0));
            const float wx = static_cast<float>(x) * kCell - halfMap, wy = halfMap - static_cast<float>(y) * kCell;
            s.phase = coast[i] / kWaveWu + kAlongPeriods * drift(wx / kAlongWu + 31.7f, wy / kAlongWu + 12.3f);
        }

    // On land a wave is timed as at the waterline below: how far it climbs is the sheet's business. A beach with its own arrival left pools of the
    // last sheet above bare sand. Each dry place takes the mean of its neighbours nearer to the water, nearest places first.
    std::vector<int> inland;
    for (size_t i = 0; i < n; ++i)
        if (dry[i] && toWater[i] < 12.0f) inland.push_back(static_cast<int>(i));
    std::ranges::sort(inland, [&](int a, int b) { return std::pair(toWater[a], a) < std::pair(toWater[b], b); });
    for (const int i : inland) {
        const int x = i % side, y = i / side;
        float sum = 0, weight = 0;
        for (int cy = std::max(y - 1, 0); cy <= std::min(y + 1, side - 1); ++cy)
            for (int cx = std::max(x - 1, 0); cx <= std::min(x + 1, side - 1); ++cx) {
                const int j = cy * side + cx;
                const float nearer = toWater[i] - toWater[j];
                if (nearer <= 0) continue;
                sum += nearer * out[j].phase; weight += nearer;
            }
        if (weight > 0) out[i].phase = sum / weight;
    }

    // How high the sea must stand to reach a dry place: the lowest pass on any way there. A long way over flat sand costs height too.
    using Step = std::pair<float, int>;
    std::priority_queue<Step, std::vector<Step>, std::greater<>> open;
    std::vector<float> level(n, 1.0e9f);
    for (size_t i = 0; i < n; ++i)
        if (wet[i] && toLand[i] < 1.5f) { level[i] = 0.0f; open.emplace(0.0f, static_cast<int>(i)); }
    while (!open.empty()) {
        const auto [at, i] = open.top(); open.pop();
        if (at > level[i]) continue;
        const int x = i % side, y = i / side;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int cx = x + dx, cy = y + dy;
                if ((dx | dy) == 0 || cx < 0 || cy < 0 || cx >= side || cy >= side) continue;
                const int j = cy * side + cx;
                if (wet[j]) continue;
                const float need = std::max(at, heights[j] - sea);
                if (need >= kFloodWu || need >= level[j]) continue;
                level[j] = need;
                open.emplace(need, j);
            }
    }
    for (size_t i = 0; i < n; ++i) {
        if (wet[i]) continue;
        const float up = heights[i] - sea;
        const float longWay = 0.03f * std::max(kCell * (toWater[i] - 0.5f) - 70.0f, 0.0f);
        out[i].climb = up >= kFloodWu ? 0.0f : std::clamp(std::clamp(level[i] - up, 0.0f, kClimbMax) + longWay, 0.0f, kClimbMax);  // unreachable: level stays 1e9
    }
    return out;
}

}   // namespace mc2::surfshore

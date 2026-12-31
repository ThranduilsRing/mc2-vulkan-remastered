// snow_melt_map.h -- when each spot of a snowed slab melts, as a tileable map (GroundRockLook 262144; drawing only).
// Every cell melts on its own after a time set by its snow depth (smooth uneven noise), and sooner when a cell beside it
// is already bare. So bare places start at thin spots, grow from their edges and join: rounded bays, islands, bridges.
// The times are then spread evenly over 0..1, so "bare where time < s" leaves the share s bare.
// Made at mission start (512 cells, well under a tenth of a second); deterministic, nothing random at run time.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <queue>
#include <utility>
#include <vector>

namespace mc2::terrain {

inline constexpr float kSnowMeltTileWu = 220.0f;   // the shader lays the map at this size (terrain_snow_slab.slang)
inline constexpr float kSnowMeltSlope = 0.08f;     // G and B: change of the time per wu, this range around 0.5

inline constexpr int kSnowMeltCells = 384;

// The simulation: melt time and its slopes, three bytes a cell, kSnowMeltCells square.
inline std::vector<uint8_t> snowMeltCells() {
    constexpr int n = kSnowMeltCells;
    const auto wrap = [](int v, int m) { return ((v % m) + m) % m; };
    const auto lattice = [&](int x, int y, int period, int seed) {
        uint32_t h = static_cast<uint32_t>(wrap(x, period)) * 73856093u ^ static_cast<uint32_t>(wrap(y, period)) * 19349663u ^
                     static_cast<uint32_t>(seed) * 83492791u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<float>(h >> 24) / 255.0f;
    };
    const auto noise = [&](int cx, int cy, int period, int seed) {   // periodic value noise, `period` cells a tile
        const float px = static_cast<float>(cx) * period / n, py = static_cast<float>(cy) * period / n;
        const int x = static_cast<int>(px), y = static_cast<int>(py);
        float fx = px - x, fy = py - y;
        fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
        return std::lerp(std::lerp(lattice(x, y, period, seed), lattice(x + 1, y, period, seed), fx),
                         std::lerp(lattice(x, y + 1, period, seed), lattice(x + 1, y + 1, period, seed), fx), fy);
    };
    std::vector<float> time(static_cast<size_t>(n) * n), drag(time.size());
    using Cell = std::pair<float, int>;
    std::priority_queue<Cell, std::vector<Cell>, std::greater<Cell>> front;
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        const int i = y * n + x;
        // depth: hollows and heaps of about 9, 4 and 1.7 m in a 50 m tile
        time[i] = 1.6f * (0.45f * noise(x, y, 4, 1) + 0.27f * noise(x, y, 9, 2) + 0.17f * noise(x, y, 23, 3) + 0.11f * noise(x, y, 57, 6));
        drag[i] = 0.35f + 0.6f * noise(x, y, 17, 4) + 0.9f * noise(x, y, 47, 5);   // the front does not run evenly
        front.emplace(time[i], i);
    }
    constexpr float perCell = 1.9f / n;   // time the front needs from one cell to the next
    while (!front.empty()) {
        const auto [t, i] = front.top(); front.pop();
        if (t > time[i]) continue;
        const int x = i % n, y = i / n;
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            if (!dx && !dy) continue;
            const int j = wrap(y + dy, n) * n + wrap(x + dx, n);
            const float next = t + perCell * drag[j] * (dx && dy ? 1.41421f : 1.0f);
            if (next < time[j]) { time[j] = next; front.emplace(next, j); }
        }
    }
    std::vector<int> order(time.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return time[a] != time[b] ? time[a] < time[b] : a < b; });
    for (size_t r = 0; r < order.size(); ++r) time[order[r]] = (static_cast<float>(r) + 0.5f) / order.size();
    for (int pass = 0; pass < 2; ++pass) {   // round off the cell steps
        std::vector<float> soft(time.size());
        for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
            float sum = 0;
            for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) sum += time[wrap(y + dy, n) * n + wrap(x + dx, n)];
            soft[y * n + x] = sum / 9.0f;
        }
        time.swap(soft);
    }
    // Slopes at the simulation's own size, then all three channels stretched to the layer's size.
    const auto byte = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    std::vector<uint8_t> coarse(time.size() * 3);
    const float perWu = n / (2.0f * kSnowMeltTileWu) / kSnowMeltSlope;
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        const size_t i = static_cast<size_t>(y) * n + x;
        coarse[3*i] = byte(time[i]);
        coarse[3*i+1] = byte(0.5f + (time[static_cast<size_t>(y) * n + wrap(x + 1, n)] - time[static_cast<size_t>(y) * n + wrap(x - 1, n)]) * perWu);
        coarse[3*i+2] = byte(0.5f + (time[static_cast<size_t>(wrap(y + 1, n)) * n + x] - time[static_cast<size_t>(wrap(y - 1, n)) * n + x]) * perWu);
    }
    return coarse;
}

// RGBA8, side x side from snowMeltCells(): R = melt time, G and B = its slope along u and v, A = 255.
inline std::vector<uint8_t> snowMeltMap(const std::vector<uint8_t>& coarse, int side) {
    constexpr int n = kSnowMeltCells;
    const auto wrap = [](int v, int m) { return ((v % m) + m) % m; };
    struct Tap { int a, b, f; };   // the two cells beside a layer texel and the second one's weight in 256ths
    std::vector<Tap> taps(static_cast<size_t>(side));
    for (int x = 0; x < side; ++x) {
        const float p = (x + 0.5f) * n / side - 0.5f, low = std::floor(p);
        taps[x] = {wrap(static_cast<int>(low), n), wrap(static_cast<int>(low) + 1, n), static_cast<int>((p - low) * 256.0f)};
    }
    std::vector<uint8_t> out(static_cast<size_t>(side) * side * 4);
    for (int y = 0; y < side; ++y) {
        const uint8_t* top = &coarse[static_cast<size_t>(taps[y].a) * n * 3];
        const uint8_t* bottom = &coarse[static_cast<size_t>(taps[y].b) * n * 3];
        for (int x = 0; x < side; ++x) {
            const Tap t = taps[x];
            uint8_t* p = &out[(static_cast<size_t>(y) * side + x) * 4];
            for (int c = 0; c < 3; ++c) {
                const int upper = top[t.a * 3 + c] * (256 - t.f) + top[t.b * 3 + c] * t.f;
                const int lower = bottom[t.a * 3 + c] * (256 - t.f) + bottom[t.b * 3 + c] * t.f;
                p[c] = static_cast<uint8_t>((upper * (256 - taps[y].f) + lower * taps[y].f + 32768) >> 16);
            }
            p[3] = 255;
        }
    }
    return out;
}

// The map with its mip levels (box filtered), largest first. Run beside the layer loads, so the load only copies it.
inline std::vector<std::vector<uint8_t>> snowMeltChain(int side, int mips) {
    std::vector<std::vector<uint8_t>> chain;
    std::vector<uint8_t> level = snowMeltMap(snowMeltCells(), side);
    for (int mip = 0; mip < mips; ++mip, side = side > 1 ? side / 2 : 1) {
        const int half = side > 1 ? side / 2 : 1;
        std::vector<uint8_t> next(static_cast<size_t>(half) * half * 4);
        for (int y = 0; y < half; ++y) for (int x = 0; x < half; ++x) for (int c = 0; c < 4; ++c) {
            const auto texel = [&](int px, int py) { return static_cast<int>(level[(static_cast<size_t>(py < side ? py : side - 1) * side + (px < side ? px : side - 1)) * 4 + c]); };
            next[(static_cast<size_t>(y) * half + x) * 4 + c] = static_cast<uint8_t>((texel(2 * x, 2 * y) + texel(2 * x + 1, 2 * y) + texel(2 * x, 2 * y + 1) + texel(2 * x + 1, 2 * y + 1) + 2) / 4);
        }
        chain.push_back(std::move(level));
        level = std::move(next);
    }
    return chain;
}

}  // namespace mc2::terrain

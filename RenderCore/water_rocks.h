#pragma once
// WATER-SHORE-REDO 958: where rocks and wrecks stand in the water. Pure geometry, no engine types: a static prop's world-space triangles
// in, one circle per connected piece that crosses the water plane out. One prop mesh is often several boulders, so a circle per prop is wrong.

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstdint>
#include <numeric>
#include <span>
#include <vector>

namespace mc2::waterrocks {
constexpr float kMinRadius = 1.5f;    // wu; a smaller piece makes no visible ring
constexpr float kMaxRadius = 60.0f;   // a larger piece is a building or a quay, not a rock

struct Circle { float x = 0, y = 0, radius = 0; };

// positions: MC2 world space (x east, y north, z up); triangles: index triples into it. Pieces are found by shared vertices, welded by
// position (1/16 wu), because a mesh splits its vertices along texture seams and hard edges. Appends to out.
inline void waterlineCircles(std::span<const std::array<float, 3>> positions, std::span<const uint32_t> triangles, float waterZ,
                             std::vector<Circle>& out) {
    const size_t count = positions.size();
    if (count == 0 || triangles.size() < 3 || !std::isfinite(waterZ)) return;
    // Weld: sort by the quantized position; equal neighbours share the first one's index.
    using Key = std::array<int32_t, 3>;
    struct Keyed { Key at{}; uint32_t vertex = 0; auto operator<=>(const Keyed&) const = default; };
    std::vector<Keyed> keyed(count);
    for (size_t i = 0; i < count; ++i) {
        for (size_t a = 0; a < 3; ++a) {
            const float v = positions[i][a];
            if (!std::isfinite(v) || std::abs(v) > 1.0e6f) return;
            keyed[i].at[a] = static_cast<int32_t>(std::lround(v * 16.0f));
        }
        keyed[i].vertex = static_cast<uint32_t>(i);
    }
    std::ranges::sort(keyed);
    std::vector<uint32_t> parent(count);
    std::iota(parent.begin(), parent.end(), 0u);
    for (size_t i = 1; i < count; ++i)
        if (keyed[i].at == keyed[i - 1].at) parent[keyed[i].vertex] = parent[keyed[i - 1].vertex];
    const auto root = [&parent](uint32_t v) {
        while (parent[v] != v) { parent[v] = parent[parent[v]]; v = parent[v]; }
        return v;
    };
    for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
        if (triangles[t] >= count || triangles[t + 1] >= count || triangles[t + 2] >= count) return;
        const uint32_t a = root(triangles[t]);
        parent[root(triangles[t + 1])] = a;
        parent[root(triangles[t + 2])] = a;
    }
    // Each crossing triangle gives one piece of the waterline. Weighted by length, so a finely cut side counts no more than a coarse one.
    struct Segment { uint32_t piece; float ax, ay, bx, by, length; };
    std::vector<Segment> segments;
    for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
        std::array<std::array<float, 2>, 2> cut{};
        int cuts = 0;
        for (size_t e = 0; e < 3 && cuts < 2; ++e) {
            const auto& p = positions[triangles[t + e]];
            const auto& q = positions[triangles[t + (e + 1) % 3]];
            if ((p[2] < waterZ) == (q[2] < waterZ)) continue;
            const float f = (waterZ - p[2]) / (q[2] - p[2]);
            cut[static_cast<size_t>(cuts++)] = {p[0] + (q[0] - p[0]) * f, p[1] + (q[1] - p[1]) * f};
        }
        if (cuts != 2) continue;
        const float length = std::hypot(cut[1][0] - cut[0][0], cut[1][1] - cut[0][1]);
        if (length > 1.0e-4f) segments.push_back({root(triangles[t]), cut[0][0], cut[0][1], cut[1][0], cut[1][1], length});
    }
    std::ranges::stable_sort(segments, {}, &Segment::piece);
    for (size_t begin = 0; begin < segments.size();) {
        size_t end = begin;
        double sx = 0, sy = 0, sum = 0;
        for (; end < segments.size() && segments[end].piece == segments[begin].piece; ++end) {
            const Segment& s = segments[end];
            sx += 0.5 * s.length * (static_cast<double>(s.ax) + s.bx);
            sy += 0.5 * s.length * (static_cast<double>(s.ay) + s.by);
            sum += s.length;
        }
        const float cx = static_cast<float>(sx / sum), cy = static_cast<float>(sy / sum);
        double distance = 0;   // Simpson over each segment: ends and middle
        for (size_t i = begin; i < end; ++i) {
            const Segment& s = segments[i];
            distance += s.length * (std::hypot(s.ax - cx, s.ay - cy) + std::hypot(s.bx - cx, s.by - cy)
                                    + 4.0f * std::hypot(0.5f * (s.ax + s.bx) - cx, 0.5f * (s.ay + s.by) - cy)) / 6.0f;
        }
        const float radius = static_cast<float>(distance / sum);
        if (radius >= kMinRadius && radius <= kMaxRadius) out.push_back({cx, cy, radius});
        begin = end;
    }
}

// Drops every circle from `first` on whose centre lies inside a larger one of the same prop: inner faces and bolted-on parts are not rocks.
inline void dropContained(std::vector<Circle>& circles, size_t first) {
    if (first >= circles.size()) return;
    const auto from = circles.begin() + static_cast<std::ptrdiff_t>(first);
    std::ranges::stable_sort(from, circles.end(), std::ranges::greater{}, &Circle::radius);
    size_t kept = first;
    for (size_t i = first; i < circles.size(); ++i) {
        const Circle c = circles[i];
        bool inside = false;
        for (size_t k = first; k < kept && !inside; ++k)
            inside = std::hypot(c.x - circles[k].x, c.y - circles[k].y) < 0.8f * circles[k].radius;
        if (!inside) circles[kept++] = c;
    }
    circles.resize(kept);
}
} // namespace mc2::waterrocks

#pragma once
// WATER-SHORE-REDO 958: where rocks and wrecks stand in the water. Pure geometry, no engine types: a static prop's world-space triangles
// in, one circle per connected piece that crosses the water plane out. One prop mesh is often several boulders, so a circle per prop is wrong.

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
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

// A foundation reaches below the water level under dry ground too: only a piece on wet ground stands in water. Many maps have their water just
// under flat, dry ground, with thousands of such pieces: without ground under water on the tile or next to it there is no water here.
// height: side * side terrain heights, 128 wu apart, row 0 in the north.
inline bool groundIsWet(std::span<const float> height, int mapSide, float halfMap, const Circle& c, float water) {
    if (mapSide < 2) return true;
    const size_t side = static_cast<size_t>(mapSide);
    if (height.size() < side * side) return true;
    const float last = static_cast<float>(side - 1) - 0.001f;
    const float gx = std::clamp((c.x + halfMap) / 128.0f, 0.0f, last), gy = std::clamp((halfMap - c.y) / 128.0f, 0.0f, last);
    const size_t x = static_cast<size_t>(gx), y = static_cast<size_t>(gy);
    const float fx = gx - static_cast<float>(x), fy = gy - static_cast<float>(y);
    const auto h = [&](size_t col, size_t row) { return height[row * side + col]; };
    const float top = h(x, y) + (h(x + 1, y) - h(x, y)) * fx;
    const float bottom = h(x, y + 1) + (h(x + 1, y + 1) - h(x, y + 1)) * fx;
    if (!(top + (bottom - top) * fy < water + 2.0f)) return false;
    for (size_t row = y > 0 ? y - 1 : 0; row <= std::min(y + 2, side - 1); ++row)
        for (size_t col = x > 0 ? x - 1 : 0; col <= std::min(x + 2, side - 1); ++col)
            if (h(col, row) < water) return true;
    return false;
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

// The circles on show and how much of each there is (0..1). The foam of a prop that falls or is cleared away goes over kFadeSeconds, a new one's
// comes as slowly. A circle stays only when nothing of it moved, so a changed prop fades from its old outline to its new one.
class Shown {
public:
    static constexpr float kFadeSeconds = 1.5f;
    struct Item { Circle circle; float keep = 0; bool stays = false; };

    // atOnce: the first list of a mission, there from the start.
    void set(std::span<const Circle> circles, bool atOnce) {
        if (atOnce) items_.clear();
        for (Item& item : items_) item.stays = false;
        for (const Circle& c : circles) {
            const auto same = std::ranges::find_if(items_, [&c](const Item& i) {
                return !i.stays && i.circle.x == c.x && i.circle.y == c.y && i.circle.radius == c.radius; });
            if (same != items_.end()) same->stays = true;
            else items_.push_back({c, atOnce ? 1.0f : 0.0f, true});
        }
    }
    void advance(float now) {
        if (!std::isfinite(now)) return;
        const float step = now > time_ ? std::min((now - time_) / kFadeSeconds, 1.0f) : 0.0f;   // the clock of a loaded game may go back
        time_ = now;
        for (Item& item : items_) item.keep = std::clamp(item.keep + (item.stays ? step : -step), 0.0f, 1.0f);
        std::erase_if(items_, [](const Item& i) { return !i.stays && i.keep <= 0.0f; });
    }
    void clear() { items_.clear(); }
    std::span<const Item> items() const { return items_; }

private:
    std::vector<Item> items_;
    float time_ = 0;
};

// ---- the prop meshes the circles are cut from ----
// The mission's shared vertex and index block. A packet names its triangles by firstIndex, indexCount and baseVertex.
struct PropMesh {
    std::span<const std::byte> vertices;   // position (three floats) at offset 0 of every vertex
    size_t stride = 0;
    std::span<const uint32_t> indices;

    size_t vertexCount() const { return stride < 3 * sizeof(float) ? 0 : vertices.size() / stride; }
    std::array<float, 3> position(size_t v) const {
        std::array<float, 3> p{};
        std::memcpy(p.data(), vertices.data() + v * stride, sizeof(p));
        return p;
    }
    template <class Packet> std::span<const uint32_t> of(const Packet& packet) const {
        if (static_cast<uint64_t>(packet.firstIndex) + packet.indexCount > indices.size()) return {};
        return indices.subspan(packet.firstIndex, packet.indexCount);
    }
};

// One prop type's local box and the vertex range it uses.
struct TypeBox { std::array<float, 3> lo{}, hi{}; uint32_t firstVertex = 0, lastVertex = 0; bool known = false, valid = false; };

template <class Packet> TypeBox measureType(const PropMesh& mesh, std::span<const Packet> packets) {
    TypeBox box;
    box.known = true;
    box.lo.fill(std::numeric_limits<float>::max()); box.hi.fill(-std::numeric_limits<float>::max());
    box.firstVertex = std::numeric_limits<uint32_t>::max();
    const size_t count = mesh.vertexCount();
    for (const Packet& packet : packets) {
        for (const uint32_t index : mesh.of(packet)) {
            const uint64_t v = static_cast<uint64_t>(packet.baseVertex) + index;
            if (v >= count) { box.valid = false; return box; }
            const auto p = mesh.position(static_cast<size_t>(v));
            for (size_t a = 0; a < 3; ++a) { box.lo[a] = std::min(box.lo[a], p[a]); box.hi[a] = std::max(box.hi[a], p[a]); }
            box.firstVertex = std::min(box.firstVertex, static_cast<uint32_t>(v));
            box.lastVertex = std::max(box.lastVertex, static_cast<uint32_t>(v));
            box.valid = true;
        }
    }
    return box;
}

// The type's vertices, each once and moved by toWorld, and its triangles. False, with nothing gathered, when a vertex lies outside the
// box's range: then the box was measured on other geometry.
template <class Packet, class ToWorld>
bool gatherType(const PropMesh& mesh, std::span<const Packet> packets, const TypeBox& box, const ToWorld& toWorld, std::vector<uint32_t>& slot,
                std::vector<std::array<float, 3>>& positions, std::vector<uint32_t>& triangles) {
    constexpr uint32_t kUnset = std::numeric_limits<uint32_t>::max();
    positions.clear(); triangles.clear();
    if (!box.valid || box.lastVertex < box.firstVertex || box.lastVertex >= mesh.vertexCount()) return false;
    slot.assign(static_cast<size_t>(box.lastVertex - box.firstVertex) + 1, kUnset);
    for (const Packet& packet : packets) {
        for (const uint32_t index : mesh.of(packet)) {
            const uint64_t v = static_cast<uint64_t>(packet.baseVertex) + index;
            if (v < box.firstVertex || v > box.lastVertex) { positions.clear(); triangles.clear(); return false; }
            uint32_t& at = slot[static_cast<size_t>(v - box.firstVertex)];
            if (at == kUnset) {
                at = static_cast<uint32_t>(positions.size());
                positions.push_back(toWorld(mesh.position(static_cast<size_t>(v))));
            }
            triangles.push_back(at);
        }
    }
    return true;
}

// The boxes of one finalized geometry. Geometry is told apart by its number, never by its address or size: the next map's block can get
// the freed one's address and be just as large.
class TypeBoxes {
    std::vector<TypeBox> boxes_;
    uint64_t generation_ = 0;   // 0 = none yet

public:
    // True when this is other geometry than last time; then every box is measured again.
    bool begin(uint64_t generation, size_t typeCount) {
        const bool changed = generation != generation_;
        if (changed) boxes_.clear();
        generation_ = generation;
        boxes_.resize(typeCount);
        return changed;
    }
    void clear() { boxes_.clear(); generation_ = 0; }
    size_t size() const { return boxes_.size(); }
    template <class Packet> const TypeBox& of(const PropMesh& mesh, std::span<const Packet> packets, size_t type) {
        TypeBox& box = boxes_[type];
        if (!box.known) box = measureType(mesh, packets);
        return box;
    }
};
} // namespace mc2::waterrocks

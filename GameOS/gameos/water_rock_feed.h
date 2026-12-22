#pragma once
// WATER-SHORE-REDO 958: the static "rock standing in water" stamps of the loaded mission (shore variety 5), from the static prop registry's
// CPU mesh copy. Reads presentation data only; the list is rebuilt when a prop is added, removed or moved, never per frame.
#include "../../RenderCore/axis_convert.h"
#include "../../RenderCore/water_reactive.h"
#include "../../RenderCore/water_rocks.h"
#include "gos_static_prop_registry.h"
#include "mc2_diag_verbose.h"
#include "mc2fmt.h"
#include "terrain_field_store.h"
#include "vulkan_color_prop_island.h"    // mc2_static_prop_geometry_cpu, mc2_static_prop_packet_alpha_test
#include "vulkan_shadow_island_live.h"   // Mc2ShadowGeomFeed
#include <cstddef>
#include <cstring>
#include <limits>

namespace mc2::waterrocks {
class Feed {
    struct Point { float x, y, z; };
    // One prop type of the finalized geometry, measured once a mission: its local box and the vertex range it uses.
    struct TypeBox { std::array<float, 3> lo{}, hi{}; uint32_t firstVertex = 0, lastVertex = 0; bool known = false, valid = false; };
    struct Geometry {
        Mc2ShadowGeomFeed feed{};
        std::span<const std::byte> vertices;
        std::span<const uint32_t> indices;
        std::span<const Mc2ShadowPacket> packets(uint32_t type) const {
            if (type >= feed.typeCount) return {};
            const size_t first = feed.typeFirstPacket[type], count = feed.typePacketCount[type];
            if (first + count > feed.packetCount) return {};
            return {feed.packets + first, count};
        }
        std::span<const uint32_t> packetIndices(const Mc2ShadowPacket& packet) const {
            if (static_cast<uint64_t>(packet.firstIndex) + packet.indexCount > indices.size()) return {};
            return indices.subspan(packet.firstIndex, packet.indexCount);
        }
        const std::byte* vertex(size_t v) const { return vertices.data() + v * feed.vertexStride; }
    };
    std::vector<mc2::waterreactive::Stamp> stamps_;
    std::vector<TypeBox> boxes_;
    uint64_t revision_ = 0;
    const void* vertices_ = nullptr;   // the finalized geometry the boxes and stamps belong to: a new mission has another
    uint64_t vertexBytes_ = 0;
    float water_ = 0;
    int wait_ = 0;

    static std::array<float, 3> toWorld(const std::byte* vertex, const float* m) {
        float p[3];
        std::memcpy(p, vertex, sizeof(p));
        Point stuff{p[0] * m[0] + p[1] * m[1] + p[2] * m[2] + m[3], p[0] * m[4] + p[1] * m[5] + p[2] * m[6] + m[7],
                    p[0] * m[8] + p[1] * m[9] + p[2] * m[10] + m[11]};
        const Point world = renderToMc2(stuff);
        return {world.x, world.y, world.z};
    }
    // A building's foundation reaches below the water level under dry ground too: only a piece on wet ground stands in water.
    static bool groundIsWet(const mc2terrain::TerrainFieldStore& fields, float halfMap, const Circle& c, float water) {
        const int side = fields.mapSide();
        const auto& h = fields.height();
        if (side < 2 || h.size() < static_cast<size_t>(side) * static_cast<size_t>(side)) return true;
        const float gx = std::clamp((c.x + halfMap) / 128.0f, 0.0f, static_cast<float>(side - 1) - 0.001f);
        const float gy = std::clamp((halfMap - c.y) / 128.0f, 0.0f, static_cast<float>(side - 1) - 0.001f);
        const size_t x = static_cast<size_t>(gx), y = static_cast<size_t>(gy), w = static_cast<size_t>(side);
        const float fx = gx - static_cast<float>(x), fy = gy - static_cast<float>(y);
        const float top = h[y * w + x] + (h[y * w + x + 1] - h[y * w + x]) * fx;
        const float bottom = h[(y + 1) * w + x] + (h[(y + 1) * w + x + 1] - h[(y + 1) * w + x]) * fx;
        return top + (bottom - top) * fy < water + 2.0f;
    }
    static TypeBox measure(const Geometry& geometry, uint32_t type) {
        TypeBox box;
        box.known = true;
        box.lo.fill(std::numeric_limits<float>::max()); box.hi.fill(-std::numeric_limits<float>::max());
        box.firstVertex = std::numeric_limits<uint32_t>::max();
        const size_t count = geometry.vertices.size() / geometry.feed.vertexStride;
        for (const auto& packet : geometry.packets(type)) {
            for (const uint32_t index : geometry.packetIndices(packet)) {
                const uint64_t v = static_cast<uint64_t>(packet.baseVertex) + index;
                if (v >= count) { box.valid = false; return box; }
                float p[3];
                std::memcpy(p, geometry.vertex(static_cast<size_t>(v)), sizeof(p));
                for (size_t a = 0; a < 3; ++a) { box.lo[a] = std::min(box.lo[a], p[a]); box.hi[a] = std::max(box.hi[a], p[a]); }
                box.firstVertex = std::min(box.firstVertex, static_cast<uint32_t>(v));
                box.lastVertex = std::max(box.lastVertex, static_cast<uint32_t>(v));
                box.valid = true;
            }
        }
        return box;
    }
    // Elevation is the middle row of the Stuff-space matrix.
    static bool crosses(const TypeBox& box, const float* m, float water) {
        float low = m[7], high = m[7];
        for (size_t a = 0; a < 3; ++a) {
            low += std::min(m[4 + a] * box.lo[a], m[4 + a] * box.hi[a]);
            high += std::max(m[4 + a] * box.lo[a], m[4 + a] * box.hi[a]);
        }
        return box.valid && low < water && high > water;
    }
    void rebuild(const Geometry& geometry, float water, float halfMap) {
        std::vector<GpuStaticPropInstance> leaves;
        std::vector<int32_t> recipes;
        GpuStaticPropRegistry::getRtPropInstances(leaves, recipes);
        boxes_.resize(geometry.feed.typeCount);
        std::vector<Circle> circles;
        std::vector<std::array<float, 3>> positions;
        std::vector<uint32_t> triangles, slot;
        constexpr uint32_t kUnset = std::numeric_limits<uint32_t>::max();
        for (size_t begin = 0; begin < leaves.size();) {
            size_t end = begin;
            bool foliage = false;   // cut-out cards anywhere in the prop: a tree, palm or bush; its trunk is not a rock
            for (; end < leaves.size() && recipes[end] == recipes[begin]; ++end)
                for (const auto& packet : geometry.packets(leaves[end].typeID))
                    foliage = foliage || mc2_static_prop_packet_alpha_test(static_cast<uint32_t>(&packet - geometry.feed.packets)) != 0;
            const size_t firstCircle = circles.size();
            for (size_t i = begin; i < end && !foliage; ++i) {
                const auto& leaf = leaves[i];
                if (leaf.typeID >= boxes_.size()) continue;
                TypeBox& box = boxes_[leaf.typeID];
                if (!box.known) box = measure(geometry, leaf.typeID);
                if (!crosses(box, leaf.modelMatrix, water)) continue;
                positions.clear(); triangles.clear();
                slot.assign(static_cast<size_t>(box.lastVertex - box.firstVertex) + 1, kUnset);
                for (const auto& packet : geometry.packets(leaf.typeID)) {
                    for (const uint32_t index : geometry.packetIndices(packet)) {
                        const uint32_t v = packet.baseVertex + index;
                        uint32_t& at = slot[v - box.firstVertex];
                        if (at == kUnset) {
                            at = static_cast<uint32_t>(positions.size());
                            positions.push_back(toWorld(geometry.vertex(v), leaf.modelMatrix));
                        }
                        triangles.push_back(at);
                    }
                }
                waterlineCircles(positions, triangles, water, circles);
            }
            dropContained(circles, firstCircle);
            begin = end;
        }
        if (const auto* const fields = gos_TerrainFieldStore())
            std::erase_if(circles, [&](const Circle& c) { return !groundIsWet(*fields, halfMap, c, water); });
        stamps_.clear();
        for (const Circle& c : circles) stamps_.push_back(mc2::waterreactive::rockStamp(c.x, c.y, c.radius));
        if (mc2_diag::tagRequested("WATER_REACTIVE")) {
            mc2::fmt::print_err("[WATER_REACTIVE v1] rocks={:d} leaves={:d} waterZ={:.2f}\n", mc2::fmt::as_u32(static_cast<uint32_t>(stamps_.size())),
                                mc2::fmt::as_u32(static_cast<uint32_t>(leaves.size())), water);
            for (const Circle& c : circles) mc2::fmt::print_err("[WATER_REACTIVE v1] rock x={:.1f} y={:.1f} r={:.1f}\n", c.x, c.y, c.radius);
        }
    }

public:
    // The mission's rock stamps. Cheap when nothing changed; a changed prop set is read again after at most 60 calls (a falling building
    // changes the set several times in a row), a new mission at once.
    std::span<const mc2::waterreactive::Stamp> stamps(float water, float halfMap) {
        Geometry geometry;
        const void *vertices = nullptr, *indices = nullptr;
        uint64_t vertexBytes = 0, indexBytes = 0;
        if (!mc2_shadow_island_get_geometry_feed(&geometry.feed) || !mc2_static_prop_geometry_cpu(&vertices, &vertexBytes, &indices, &indexBytes)
            || geometry.feed.vertexStride < 3 * sizeof(float) || vertexBytes != geometry.feed.vboBytes || indexBytes != geometry.feed.iboBytes) {
            stamps_.clear(); boxes_.clear();
            vertices_ = nullptr;
            return {};
        }
        if (wait_ > 0) --wait_;
        const uint64_t revision = GpuStaticPropRegistry::getContentRevision();
        const bool newMission = vertices != vertices_ || vertexBytes != vertexBytes_;
        if (!newMission && ((revision == revision_ && water == water_) || wait_ > 0)) return stamps_;
        if (newMission) boxes_.clear();
        geometry.vertices = {static_cast<const std::byte*>(vertices), static_cast<size_t>(vertexBytes)};
        geometry.indices = {static_cast<const uint32_t*>(indices), static_cast<size_t>(indexBytes / sizeof(uint32_t))};
        rebuild(geometry, water, halfMap);
        vertices_ = vertices; vertexBytes_ = vertexBytes; revision_ = revision; water_ = water; wait_ = 60;
        return stamps_;
    }
};
} // namespace mc2::waterrocks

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
#include "vulkan_color_prop_island.h"    // mc2_static_prop_geometry_cpu, mc2_static_prop_geometry_generation, mc2_static_prop_packet_alpha_test
#include "vulkan_shadow_island_live.h"   // Mc2ShadowGeomFeed
#include <cstddef>

namespace mc2::waterrocks {
class Feed {
    struct Point { float x, y, z; };
    struct Geometry {
        Mc2ShadowGeomFeed feed{};
        PropMesh mesh;
        std::span<const Mc2ShadowPacket> packets(uint32_t type) const {
            if (type >= feed.typeCount) return {};
            const size_t first = feed.typeFirstPacket[type], count = feed.typePacketCount[type];
            if (first + count > feed.packetCount) return {};
            return {feed.packets + first, count};
        }
    };
    static_assert(mc2::waterreactive::kRockLargest == kMaxRadius);
    std::vector<mc2::waterreactive::Rock> rocks_;   // this frame's
    Shown shown_;
    TypeBoxes boxes_;   // of the finalized geometry the rocks belong to: a new mission has another
    uint64_t revision_ = 0;
    float water_ = 0;
    int wait_ = 0;

    static std::array<float, 3> toWorld(const std::array<float, 3>& p, const float* m) {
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
    // Elevation is the middle row of the Stuff-space matrix.
    static bool crosses(const TypeBox& box, const float* m, float water) {
        float low = m[7], high = m[7];
        for (size_t a = 0; a < 3; ++a) {
            low += std::min(m[4 + a] * box.lo[a], m[4 + a] * box.hi[a]);
            high += std::max(m[4 + a] * box.lo[a], m[4 + a] * box.hi[a]);
        }
        return box.valid && low < water && high > water;
    }
    void rebuild(const Geometry& geometry, float water, float halfMap, bool newMission) {
        std::vector<GpuStaticPropInstance> leaves;
        std::vector<int32_t> recipes;
        GpuStaticPropRegistry::getRtPropInstances(leaves, recipes);
        std::vector<Circle> circles;
        std::vector<std::array<float, 3>> positions;
        std::vector<uint32_t> triangles, slot;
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
                const auto packets = geometry.packets(leaf.typeID);
                const TypeBox& box = boxes_.of(geometry.mesh, packets, leaf.typeID);
                if (!crosses(box, leaf.modelMatrix, water)) continue;
                const auto place = [&leaf](const std::array<float, 3>& p) { return toWorld(p, leaf.modelMatrix); };
                if (gatherType(geometry.mesh, packets, box, place, slot, positions, triangles)) waterlineCircles(positions, triangles, water, circles);
            }
            dropContained(circles, firstCircle);
            begin = end;
        }
        if (const auto* const fields = gos_TerrainFieldStore())
            std::erase_if(circles, [&](const Circle& c) { return !groundIsWet(*fields, halfMap, c, water); });
        shown_.set(circles, newMission);
        if (mc2_diag::tagRequested("WATER_REACTIVE")) {
            mc2::fmt::print_err("[WATER_REACTIVE v1] rocks={:d} leaves={:d} waterZ={:.2f}\n", mc2::fmt::as_u32(static_cast<uint32_t>(circles.size())),
                                mc2::fmt::as_u32(static_cast<uint32_t>(leaves.size())), water);
            for (const Circle& c : circles) mc2::fmt::print_err("[WATER_REACTIVE v1] rock x={:.1f} y={:.1f} r={:.1f}\n", c.x, c.y, c.radius);
        }
    }

public:
    // The mission's rocks at scenario time `now`. Cheap when nothing changed; a changed prop set is read again after at most 60 calls (a falling
    // building changes the set several times in a row) and fades over, a new mission's stands at once.
    std::span<const mc2::waterreactive::Rock> rocks(float now, float water, float halfMap) {
        Geometry geometry;
        const void *vertices = nullptr, *indices = nullptr;
        uint64_t vertexBytes = 0, indexBytes = 0;
        if (!mc2_shadow_island_get_geometry_feed(&geometry.feed) || !mc2_static_prop_geometry_cpu(&vertices, &vertexBytes, &indices, &indexBytes)
            || geometry.feed.vertexStride < 3 * sizeof(float) || vertexBytes != geometry.feed.vboBytes || indexBytes != geometry.feed.iboBytes) {
            shown_.clear(); boxes_.clear();
            return {};
        }
        if (wait_ > 0) --wait_;
        const uint64_t revision = GpuStaticPropRegistry::getContentRevision();
        const bool newMission = boxes_.begin(mc2_static_prop_geometry_generation(), geometry.feed.typeCount);
        if (newMission || (wait_ == 0 && (revision != revision_ || water != water_))) {
            geometry.mesh = {{static_cast<const std::byte*>(vertices), static_cast<size_t>(vertexBytes)}, geometry.feed.vertexStride,
                             {static_cast<const uint32_t*>(indices), static_cast<size_t>(indexBytes / sizeof(uint32_t))}};
            rebuild(geometry, water, halfMap, newMission);
            revision_ = revision; water_ = water; wait_ = 60;
        }
        shown_.advance(now);
        rocks_.clear();
        for (const Shown::Item& i : shown_.items()) rocks_.push_back(mc2::waterreactive::rockAt(i.circle.x, i.circle.y, i.circle.radius, i.keep));
        return rocks_;
    }
};
} // namespace mc2::waterrocks

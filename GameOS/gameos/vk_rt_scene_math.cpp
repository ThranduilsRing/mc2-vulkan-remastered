// vk_rt_scene_math.cpp -- the Vulkan-free half of the RT scene (vk_rt_scene.h): record keys, the prop transform, the terrain surface mesh and the packet
// index rebase. Unit-tested without a Vulkan link (tests/unit/test_vk_rt_scene.cpp).
#define MC2_RT_PURE_ONLY
#include "vk_rt_scene.h"
#include "terrain_diagonal.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>

namespace mc2vk::rt::scene {

void propTransform(const float m[16], float out[12]) {
    // Render space (rx, ry, rz) = (-x, z, y) of MC2 world; the model matrix maps object -> render space row by row, so MC2 world x = -row0, y = row2,
    // z = row1.
    for (int c = 0; c < 4; ++c) {
        out[0 + c] = -m[0 + c];
        out[4 + c] = m[8 + c];
        out[8 + c] = m[4 + c];
    }
}

void identityTransform(float out[12]) {
    static constexpr float kIdentity[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::copy(kIdentity, kIdentity + 12, out);
}

void moverTransform(float out[12]) {
    static constexpr float kIdentity4[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    propTransform(kIdentity4, out);
}

void stuffToWorld(const float in[3], float out[3]) {
    const float x = in[0], y = in[1], z = in[2];
    out[0] = -x;
    out[1] = z;
    out[2] = y;
}

bool moverAnchor(const void* instances64, const void* bones64, uint32_t instanceCount, uint32_t boneCount, uint32_t i, float out[3]) {
    if (!instances64 || !bones64 || i >= instanceCount) return false;
    const auto* inst = static_cast<const uint8_t*>(instances64);
    const auto* bones = static_cast<const uint8_t*>(bones64);
    uint32_t baseBone = 0;
    std::memcpy(&baseBone, inst + static_cast<size_t>(i) * 64 + 4, sizeof(baseBone));
    if (baseBone >= boneCount) return false;
    float t[3];
    std::memcpy(t, bones + static_cast<size_t>(baseBone) * 64 + 12 * sizeof(float), sizeof(t));
    stuffToWorld(t, out);
    return true;
}

uint64_t moverPoseRun(uint64_t pose, uint32_t baseVertex, uint32_t vertexCount, uint32_t firstIndex, uint32_t indexCount, uint32_t geomGen) {
    if (pose == 0) return 0;
    uint64_t h = pose;
    for (uint32_t w : {baseVertex, vertexCount, firstIndex, indexCount, geomGen}) h = (h ^ w) * 1099511628211ull;
    return h != 0 ? h : 1;
}

uint64_t moverPoseId(const void* instances64, const void* bones64, uint32_t instanceCount, uint32_t boneCount, uint32_t i) {
    if (!instances64 || !bones64 || i >= instanceCount) return 0;
    const auto* inst = static_cast<const uint8_t*>(instances64);
    const auto* bones = static_cast<const uint8_t*>(bones64);
    uint32_t typeLod = 0, base = 0;
    std::memcpy(&typeLod, inst + static_cast<size_t>(i) * 64, sizeof(typeLod));
    std::memcpy(&base, inst + static_cast<size_t>(i) * 64 + 4, sizeof(base));
    if (base >= boneCount) return 0;
    uint32_t end = boneCount;
    for (uint32_t k = 0; k < instanceCount; ++k) {
        uint32_t b = 0;
        std::memcpy(&b, inst + static_cast<size_t>(k) * 64 + 4, sizeof(b));
        if (b > base && b < end) end = b;
    }
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    for (uint32_t w : {typeLod, end - base}) mix(w);
    const auto* words = reinterpret_cast<const uint8_t*>(bones + static_cast<size_t>(base) * 64);
    for (size_t o = 0, n = static_cast<size_t>(end - base) * 64; o < n; o += 4) {
        uint32_t w;
        std::memcpy(&w, words + o, sizeof(w));
        mix(w);
    }
    return h != 0 ? h : 1;
}

std::vector<uint32_t> sunCasterOccupancy(std::span<const SunCasterBox> casters, const float (&sun)[4], float floorZ) {
    constexpr float kReach = 512.0f, kCell = 64.0f, kMargin = 1.0f;   // kReach: rtSunRayBlocked's tMax
    constexpr uint64_t kMaxCells = 1u << 18;
    const float len = std::sqrt(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
    if (!(len > 0.0f)) return {};
    // A ring ray is normalize(L + e), |e| <= tanT: its points are p + s * (L + e) with s <= kReach.
    const float l[3] = {sun[0] / len, sun[1] / len, sun[2] / len}, tanT = std::abs(sun[3]);
    const float rise = l[2] - tanT;
    if (!(rise > 0.01f)) return {};
    std::vector<std::array<float, 4>> boxes;   // receiver min x, min y, max x, max y
    float lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
    for (const SunCasterBox& c : casters) {
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(c.min[i]) || !std::isfinite(c.max[i])) return {};
        if (c.max[2] < floorZ) continue;   // rays only climb
        const float reach = std::min(kReach, (c.max[2] - floorZ) / rise);
        const int steps = std::max(1, static_cast<int>(std::ceil(reach / kCell)));
        for (int k = 0; k < steps; ++k) {
            const float s0 = reach * static_cast<float>(k) / static_cast<float>(steps);
            const float s1 = reach * static_cast<float>(k + 1) / static_cast<float>(steps);
            std::array<float, 4> b{};
            for (int a = 0; a < 2; ++a) {
                const float down = std::min(s0 * (l[a] - tanT), s1 * (l[a] - tanT));
                const float up = std::max(s0 * (l[a] + tanT), s1 * (l[a] + tanT));
                b[a] = c.min[a] - up - kMargin;
                b[a + 2] = c.max[a] - down + kMargin;
                lo[a] = std::min(lo[a], b[a]);
                hi[a] = std::max(hi[a], b[a + 2]);
            }
            boxes.push_back(b);
        }
    }
    float cell = kCell;
    uint32_t n[2] = {0, 0};
    if (boxes.empty()) {
        lo[0] = lo[1] = 0.0f;
    } else {
        for (;; cell *= 2.0f) {
            for (int a = 0; a < 2; ++a) n[a] = static_cast<uint32_t>((hi[a] - lo[a]) / cell) + 1u;
            if (static_cast<uint64_t>(n[0]) * n[1] <= kMaxCells) break;
        }
    }
    std::vector<uint32_t> out(10 + (static_cast<size_t>(n[0]) * n[1] + 31) / 32, 0u);
    for (int i = 0; i < 4; ++i) out[i] = std::bit_cast<uint32_t>(sun[i]);
    out[4] = std::bit_cast<uint32_t>(lo[0]);
    out[5] = std::bit_cast<uint32_t>(lo[1]);
    out[6] = std::bit_cast<uint32_t>(1.0f / cell);
    out[7] = n[0];
    out[8] = n[1];
    out[9] = std::bit_cast<uint32_t>(floorZ);
    for (const auto& b : boxes) {
        uint32_t i0[2], i1[2];
        for (int a = 0; a < 2; ++a) {
            i0[a] = static_cast<uint32_t>((b[a] - lo[a]) / cell);
            i1[a] = std::min(static_cast<uint32_t>((b[a + 2] - lo[a]) / cell), n[a] - 1u);
        }
        for (uint32_t y = i0[1]; y <= i1[1]; ++y)
            for (uint32_t x = i0[0]; x <= i1[0]; ++x) {
                const size_t bit = static_cast<size_t>(x) + static_cast<size_t>(y) * n[0];
                out[10 + bit / 32] |= 1u << (bit % 32);
            }
    }
    return out;
}

SunCellRange sunInvalidCellRange(std::span<const uint32_t> occ, float halfMap, uint32_t side, uint32_t chunk) {
    if (occ.empty()) return {0, 0, 1024, 1024};
    if (!occ[7] || !occ[8]) return {};
    // Occupancy already includes the soft cone and receiver offset. Grow by two
    // cache cells plus the sub-texel probes; do this before clipping at borders.
    constexpr float pad = 7.5f, cell = 2.5f;
    const float step = 1.0f / std::bit_cast<float>(occ[6]);
    const float ox = std::bit_cast<float>(occ[4]), oy = std::bit_cast<float>(occ[5]);
    float loX = INFINITY, loY = INFINITY, hiX = -INFINITY, hiY = -INFINITY;
    for (uint32_t y = 0; y < occ[8]; ++y)
        for (uint32_t x = 0; x < occ[7]; ++x) {
            const size_t bit = size_t(y) * occ[7] + x;
            if (!(occ[10 + bit / 32] & (1u << (bit % 32)))) continue;
            loX = std::min(loX, ox + x * step - pad);
            loY = std::min(loY, oy + y * step - pad);
            hiX = std::max(hiX, ox + (x + 1) * step + pad);
            hiY = std::max(hiY, oy + (y + 1) * step + pad);
        }
    if (loX > hiX) return {};
    const float left = (chunk % side) * 2560.0f - halfMap;
    const float top = halfMap - (chunk / side) * 2560.0f;
    auto low = [](float v) { return uint32_t(std::clamp(std::floor(v / cell), 0.0f, 1024.0f)); };
    auto high = [](float v) { return uint32_t(std::clamp(std::ceil(v / cell), 0.0f, 1024.0f)); };
    return {low(loX - left), low(top - hiY), high(hiX - left), high(top - loY)};
}

std::vector<Record> buildRecords(std::span<const PropPlacement> props, uint32_t terrainChunks, uint32_t* dropped) {
    std::vector<Record> out;
    out.reserve(terrainChunks + props.size());
    for (uint32_t i = 0; i < terrainChunks; ++i) {
        Record r;
        r.key = Key{Kind::Terrain, kTerrainObjectId, i};
        identityTransform(r.transform);
        out.push_back(r);
    }
    uint32_t drop = 0;
    std::map<uint32_t, uint32_t> nextOrdinal;
    for (const PropPlacement& p : props) {
        if (p.objectId == kTerrainObjectId || !customIndexFits(p.objectId) || p.model == nullptr) {
            ++drop;
            continue;
        }
        Record r;
        r.key = Key{Kind::StaticProp, p.objectId, nextOrdinal[p.objectId]++};
        r.typeId = p.typeId;
        r.flags = p.flags;
        propTransform(p.model, r.transform);
        out.push_back(r);
    }
    std::sort(out.begin(), out.end(), [](const Record& a, const Record& b) { return a.key < b.key; });
    if (dropped) *dropped = drop;
    return out;
}

bool terrainUsable(const TerrainSource& t) { return t.mapSide >= 2 && t.heights != nullptr; }

bool terrainUsesFine(const TerrainSource& t) { return terrainUsable(t) && t.fine != nullptr && t.visualSide == (t.mapSide - 1) * 4 + 1; }

uint32_t terrainGridSide(const TerrainSource& t) {
    if (!terrainUsable(t)) return 0;
    return static_cast<uint32_t>(terrainUsesFine(t) ? t.visualSide : t.mapSide);
}

namespace {
float coarseAt(const TerrainSource& t, int32_t x, int32_t y) {
    x = std::clamp(x, 0, t.mapSide - 1);
    y = std::clamp(y, 0, t.mapSide - 1);
    return t.heights[static_cast<size_t>(x) + static_cast<size_t>(y) * static_cast<size_t>(t.mapSide)];
}
}  // namespace

float terrainGridHeight(const TerrainSource& t, int32_t gx, int32_t gy) {
    if (!terrainUsable(t)) return 0.0f;
    if (!terrainUsesFine(t)) return coarseAt(t, gx, gy);
    // terrain_tier1.vert hiresNearHeight, interior path: the coarse triangle under the fine vertex, blended toward the bake by the far fade and an edge ramp.
    const int32_t maxF = t.visualSide - 1;
    gx = std::clamp(gx, 0, maxF);
    gy = std::clamp(gy, 0, maxF);
    const int32_t cx = std::min(gx / 4, t.mapSide - 2);
    const int32_t cy = std::min(gy / 4, t.mapSide - 2);
    const float u = static_cast<float>(gx - cx * 4) * 0.25f;
    const float v = static_cast<float>(gy - cy * 4) * 0.25f;
    const float h00 = coarseAt(t, cx, cy), h10 = coarseAt(t, cx + 1, cy), h01 = coarseAt(t, cx, cy + 1), h11 = coarseAt(t, cx + 1, cy + 1);
    const float hc = (v >= u) ? h00 + (h11 - h01) * u + (h01 - h00) * v : h00 + (h10 - h00) * u + (h11 - h10) * v;
    const float fine = t.fine[static_cast<size_t>(gx) + static_cast<size_t>(gy) * static_cast<size_t>(t.visualSide)];
    const float edge = std::clamp(static_cast<float>(std::min({gx, gy, maxF - gx, maxF - gy})) * 0.125f, 0.0f, 1.0f);
    const float w = std::clamp(t.displaceFar, 0.0f, 1.0f) * edge;
    return hc + (fine - hc) * w;
}

float terrainGridX(const TerrainSource& t, int32_t gx) { return static_cast<float>(gx) * (terrainUsesFine(t) ? 32.0f : 128.0f) - t.halfMap; }
float terrainGridY(const TerrainSource& t, int32_t gy) { return t.halfMap - static_cast<float>(gy) * (terrainUsesFine(t) ? 32.0f : 128.0f); }

uint32_t terrainTilesPerSide(const TerrainSource& t) {
    if (!terrainUsable(t)) return 0;
    return (static_cast<uint32_t>(t.mapSide - 1) + kTerrainTileCoarse - 1) / kTerrainTileCoarse;
}

uint32_t terrainTileCells(const TerrainSource& t) { return kTerrainTileCoarse * (terrainUsesFine(t) ? 4u : 1u); }

void buildTerrainTile(const TerrainSource& t, uint32_t tx, uint32_t ty, std::vector<float>& positions, std::vector<uint32_t>& indices) {
    positions.clear();
    indices.clear();
    const uint32_t per = terrainTilesPerSide(t);
    if (tx >= per || ty >= per) return;
    const uint32_t cells = terrainGridSide(t) - 1, tileCells = terrainTileCells(t);
    const uint32_t x0 = tx * tileCells, y0 = ty * tileCells;
    const uint32_t nx = std::min(tileCells, cells - x0);
    const uint32_t ny = std::min(tileCells, cells - y0);
    const bool fine = terrainUsesFine(t);
    const size_t pitch = static_cast<size_t>(t.visualSide);
    auto raw = [&](size_t gx, size_t gy) { return t.fine[gx + gy * pitch]; };
    const uint32_t vx = nx + 1;
    positions.reserve(static_cast<size_t>(vx) * (ny + 1) * 3);
    for (uint32_t y = 0; y <= ny; ++y)
        for (uint32_t x = 0; x <= nx; ++x) {
            const int32_t gx = static_cast<int32_t>(x0 + x), gy = static_cast<int32_t>(y0 + y);
            positions.push_back(terrainGridX(t, gx));
            positions.push_back(terrainGridY(t, gy));
            positions.push_back(terrainGridHeight(t, gx, gy));
        }
    indices.reserve(static_cast<size_t>(nx) * ny * 6);
    for (uint32_t y = 0; y < ny; ++y)
        for (uint32_t x = 0; x < nx; ++x) {
            const uint32_t i00 = y * vx + x, i10 = i00 + 1, i01 = i00 + vx, i11 = i01 + 1;
            const uint32_t gx = x0 + x, gy = y0 + y;
            if (fine && mc2terrain::quadSplitsTrBl(raw(gx, gy), raw(gx + 1, gy), raw(gx, gy + 1), raw(gx + 1, gy + 1)))
                indices.insert(indices.end(), {i00, i10, i01, i10, i11, i01});   // TR-BL, same winding
            else
                indices.insert(indices.end(), {i00, i11, i01, i00, i10, i11});   // TL-BR
        }
}

uint64_t terrainKey(const TerrainSource& t) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (i * 8)) & 0xFF;
            h *= 1099511628211ull;
        }
    };
    mix(static_cast<uint64_t>(static_cast<uint32_t>(t.mapSide)));
    mix(std::bit_cast<uint32_t>(t.halfMap));
    mix(t.heightVersion);
    mix(terrainUsesFine(t) ? 1 : 0);
    mix(t.visualVersion);
    mix(static_cast<uint64_t>(static_cast<uint32_t>(t.visualSide)));
    mix(std::bit_cast<uint32_t>(t.displaceFar));
    return h;
}

uint32_t appendRebasedIndices(std::span<const uint32_t> ibo, std::span<const PacketRange> packets, uint32_t vertexCount, std::vector<uint32_t>& out) {
    uint32_t tris = 0;
    for (const PacketRange& p : packets) {
        if (static_cast<uint64_t>(p.firstIndex) + p.indexCount > ibo.size()) continue;
        const uint32_t whole = p.indexCount / 3 * 3;
        for (uint32_t i = 0; i < whole; i += 3) {
            const uint64_t a = static_cast<uint64_t>(ibo[p.firstIndex + i]) + p.baseVertex;
            const uint64_t b = static_cast<uint64_t>(ibo[p.firstIndex + i + 1]) + p.baseVertex;
            const uint64_t c = static_cast<uint64_t>(ibo[p.firstIndex + i + 2]) + p.baseVertex;
            if (a >= vertexCount || b >= vertexCount || c >= vertexCount) continue;
            out.insert(out.end(), {static_cast<uint32_t>(a), static_cast<uint32_t>(b), static_cast<uint32_t>(c)});
            ++tris;
        }
    }
    return tris;
}

}  // namespace mc2vk::rt::scene

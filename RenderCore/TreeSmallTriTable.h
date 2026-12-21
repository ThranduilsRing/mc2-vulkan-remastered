#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// PERF-TREES S5 (MC2_TREE_SMALLTRI_CULL): the per-packet triangle table behind shaders/vulkan/tree_smalltri_cull.comp.slang.
// One packet's triangles are reordered by the longest side of their model-space bounding box, descending (ties keep their authored order,
// so the result is deterministic), and the table records that bound per triangle. The shader then keeps a prefix of the packet.
// Table slot = packet firstIndex / 3 + triangle; x = float bits of the bound; y = 0 except the packet's first slot:
// bits 0..23 triangle count, bits 24..31 the packet radius (largest vertex distance from the model origin), rounded up, coded as
// q = ceil(255 * sqrt(r / kRadiusMax)) so a tree whose origin sits at its base or top (jacaranda: r about 150 model units) still fits;
// 255 means "radius does not fit": the shader keeps the whole packet.
namespace TreeSmallTri {
struct Slot { uint32_t edgeBits, head; };
constexpr uint32_t kMaxPacketTris = 0xffffffu;
constexpr uint32_t kRadiusSkip = 255u;
constexpr float kRadiusMax = 1024.0f;   // model units; the shader decodes radius = kRadiusMax * (q / 255)^2, never under the true radius
inline float decodeRadius(uint32_t q) { const float f = static_cast<float>(q) / 255.0f; return kRadiusMax * f * f; }

// Reorder indices[first, first + count) in place (count a multiple of 3) and fill table[first / 3 ...]. positions: float3 at vbo + (baseVertex + i) * stride.
// Returns false (leaving both untouched) when the packet is not a whole number of triangles, is too large for the header or is out of range.
inline bool buildPacket(std::vector<uint32_t>& indices, std::vector<Slot>& table, const uint8_t* vbo, uint64_t vboBytes, uint32_t stride,
                        uint32_t firstIndex, uint32_t indexCount, uint32_t baseVertex) {
    if (indexCount == 0 || indexCount % 3u != 0 || firstIndex % 3u != 0) return false;
    const uint32_t tris = indexCount / 3u;
    if (tris > kMaxPacketTris || static_cast<uint64_t>(firstIndex) + indexCount > indices.size() || table.size() < indices.size() / 3u) return false;
    struct Tri { uint32_t i[3]; float edge; };
    std::vector<Tri> work(tris);
    float radius2 = 0.0f;
    for (uint32_t t = 0; t < tris; ++t) {
        float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t idx = indices[firstIndex + t * 3u + k];
            work[t].i[k] = idx;
            const uint64_t off = static_cast<uint64_t>(baseVertex + idx) * stride;
            if (off + 3u * sizeof(float) > vboBytes) return false;
            float p[3];
            std::memcpy(p, vbo + off, sizeof(p));
            for (int a = 0; a < 3; ++a) { lo[a] = (std::min)(lo[a], p[a]); hi[a] = (std::max)(hi[a], p[a]); }
            radius2 = (std::max)(radius2, p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        }
        work[t].edge = (std::max)({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
    }
    std::stable_sort(work.begin(), work.end(), [](const Tri& a, const Tri& b) { return a.edge > b.edge; });
    const float coded = std::ceil(255.0f * std::sqrt(std::sqrt(radius2) / kRadiusMax));
    const uint32_t radiusQ = coded >= static_cast<float>(kRadiusSkip) ? kRadiusSkip : static_cast<uint32_t>(coded);
    for (uint32_t t = 0; t < tris; ++t) {
        for (uint32_t k = 0; k < 3; ++k) indices[firstIndex + t * 3u + k] = work[t].i[k];
        uint32_t bits;
        std::memcpy(&bits, &work[t].edge, sizeof(bits));
        table[firstIndex / 3u + t] = {bits, t == 0 ? (tris | (radiusQ << 24)) : 0u};
    }
    return true;
}

// The kept prefix the shader computes for one packet: triangles whose bound is at least minPx pixels at pxPerUnit pixels per model unit.
inline uint32_t keptTriangles(const std::vector<Slot>& table, uint32_t firstIndex, float thresholdEdge) {
    const uint32_t tris = table[firstIndex / 3u].head & kMaxPacketTris;
    uint32_t lo = 0, hi = tris;
    while (lo < hi) {
        const uint32_t mid = (lo + hi) >> 1;
        float e;
        std::memcpy(&e, &table[firstIndex / 3u + mid].edgeBits, sizeof(e));
        if (e >= thresholdEdge) lo = mid + 1; else hi = mid;
    }
    return lo;
}
}

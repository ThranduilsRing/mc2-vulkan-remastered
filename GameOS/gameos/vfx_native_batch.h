#pragma once
// One frame's native indexed VFX runs (gosFX packets, tube ribbons, mesh effects) gathered into one vertex/index/draw set, so the island
// records ONE render pass and ONE submit for them instead of one per bridge. No Vulkan; doctest: tests/unit/test_vfx_draw_plan.cpp.
// Each append rebases like the island would see a single call: indices become absolute vertex indices, draw ranges become absolute
// index ranges. A range or index that was invalid in its own call stays invalid (UINT32_MAX), so the island still skips that draw.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#include "fx/fx_render.h"
#include "vulkan_vfx_island.h"
#include "vfx_tube_soa.h"

namespace mc2vfx {

struct NativeBatch {
    bool open = false;
    std::vector<mc2::fx::RenderVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<VfxParticleDraw> draws;
    float mvp[16]{};
    float camRight[3]{}, camUp[3]{};
    bool hasMvp = false, hasCam = false;
    int w = 0, h = 0;

    // SHADERIZE-01 SoA tube ribbons (vfx_tube_soa.h): SoA words and headers ride beside the RenderVertex array; their draws keep
    // ribbon-local indices (no rebase) and address a header by index (soaHeader, rebased here). run_vfx places the words after the
    // RenderVertex array in the ring and turns each header into an absolute word offset there.
    std::vector<float> soaWords;
    std::vector<VfxTubeSoaHeader> soaHeaders;

    void begin() {   // capacity kept across frames
        open = true;
        vertices.clear(); indices.clear(); draws.clear();
        soaWords.clear(); soaHeaders.clear();
        hasMvp = hasCam = false;
    }

    // Rejects (returns false, takes nothing) a header whose block or an index that would read outside its own ribbon.
    bool appendSoa(const float* words, uint32_t wordCount, const VfxTubeSoaHeader* hdr, uint32_t headerCount, const uint32_t* idx,
                   uint32_t indexCount, const VfxParticleDraw* d, uint32_t drawCount, const float* worldToClip, int width, int height) {
        for (uint32_t i = 0; i < headerCount; ++i)
            if (static_cast<uint64_t>(hdr[i].soaWord) + static_cast<uint64_t>(hdr[i].numVerts) * 9u > wordCount) return false;
        for (uint32_t gi = 0; gi < drawCount; ++gi) {
            if (d[gi].soaHeader >= headerCount || static_cast<uint64_t>(d[gi].start) + d[gi].count > indexCount) return false;
            const uint32_t n = hdr[d[gi].soaHeader].numVerts;
            if (std::any_of(idx + d[gi].start, idx + d[gi].start + d[gi].count, [=](uint32_t i) { return i >= n; })) return false;
        }
        const auto wordBase = static_cast<uint32_t>(soaWords.size());
        const auto headerBase = static_cast<uint32_t>(soaHeaders.size());
        const auto indexBase = static_cast<uint32_t>(indices.size());
        soaWords.insert(soaWords.end(), words, words + wordCount);
        for (uint32_t i = 0; i < headerCount; ++i) {
            VfxTubeSoaHeader header = hdr[i];
            header.soaWord += wordBase;
            soaHeaders.push_back(header);
        }
        indices.insert(indices.end(), idx, idx + indexCount);
        for (uint32_t gi = 0; gi < drawCount; ++gi) {
            VfxParticleDraw draw = d[gi];
            draw.start += indexBase;
            draw.soaHeader += headerBase;
            draws.push_back(draw);
        }
        std::memcpy(mvp, worldToClip, sizeof(mvp));
        hasMvp = true;
        w = width; h = height;
        return true;
    }

    void append(const mc2::fx::RenderVertex* v, uint32_t vertexCount, const uint32_t* idx, uint32_t indexCount,
                const VfxParticleDraw* d, uint32_t drawCount, const float* worldToClip, const float* right, const float* up,
                int width, int height) {
        const auto vertexBase = static_cast<uint32_t>(vertices.size());
        const auto indexBase = static_cast<uint32_t>(indices.size());
        vertices.insert(vertices.end(), v, v + vertexCount);
        const size_t at = indices.size();
        indices.resize(at + indexCount);
        for (uint32_t i = 0; i < indexCount; ++i) indices[at + i] = idx[i] >= vertexCount ? UINT32_MAX : idx[i] + vertexBase;
        for (uint32_t gi = 0; gi < drawCount; ++gi) {
            VfxParticleDraw draw = d[gi];
            draw.start = static_cast<uint64_t>(draw.start) + draw.count > indexCount ? UINT32_MAX : draw.start + indexBase;
            draws.push_back(draw);
        }
        std::memcpy(mvp, worldToClip, sizeof(mvp));
        hasMvp = true;
        if (right && up) {
            std::memcpy(camRight, right, sizeof(camRight));
            std::memcpy(camUp, up, sizeof(camUp));
            hasCam = true;
        }
        w = width; h = height;
    }
};

}  // namespace mc2vfx

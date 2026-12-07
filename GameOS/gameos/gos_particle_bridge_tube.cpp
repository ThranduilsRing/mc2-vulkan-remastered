// Native ribbon submission; the queue preserves the post-renderLists drain order.
#include "gos_particle_bridge_internal.h"
#include "vulkan_vfx_geometry.h"
#include "beam_vfx.h"
#include "../../mclib/fx/fx_render.h"
#include "mc2fmt.h"
#include "mlr/mlrtexturepool.hpp"
#include "mlr/mlrtexture.hpp"
#include <algorithm>
#include <cstdlib>

namespace {
// Dev-only A/B switches for the procedural beam's depth pull (MC2_BEAM_DEV = depth mode 0..3); unset = the shipped mode.
uint32_t beamDevFlags() {
    static const uint32_t flags = [] {
        const char* e = std::getenv("MC2_BEAM_DEV");
        const unsigned v = e ? static_cast<unsigned>(std::atoi(e)) : 0u;
        return ((v & 1u) ? 64u : 0u) | ((v & 2u) ? 256u : 0u);
    }();
    return flags;
}
struct RibbonRecord {
    size_t floatAt, indexAt;   // into ribbonFloats / ribbonIndices
    unsigned numVerts, numIndices;
    unsigned mlrHandle;
    int blendMode;
};
std::vector<RibbonRecord> ribbons;
std::vector<float> ribbonFloats;
std::vector<unsigned short> ribbonIndices;
std::vector<mc2::fx::RenderVertex> vertices;
std::vector<uint32_t> elementIndices;
std::vector<VfxParticleDraw> draws;
struct ResolvedTexture { unsigned mlrHandle, texture; };
std::vector<ResolvedTexture> resolved;

void appendRibbon(std::vector<mc2::fx::RenderVertex>& vertices, std::vector<VfxParticleDraw>& draws,
                  const float* positions, const float* colors, const float* uvs, unsigned numVerts,
                  const unsigned short* indices, unsigned numIndices, unsigned texture, bool untextured, int blend) {
    if (!positions || !colors || !uvs || !indices || !numVerts || !numIndices || (!texture && !untextured)) return;
    if (std::any_of(indices, indices + numIndices, [&](auto i) { return i >= numVerts; })) return;
    VfxParticleDraw draw{};
    draw.start = static_cast<uint32_t>(elementIndices.size());
    draw.count = numIndices;
    draw.texture = texture;
    // Low byte: Vulkan blend recipe; bit 8: authored UV clamp.
    const unsigned mode = static_cast<unsigned>(blend) & 255u;
    if (mode > 5) return;
    const bool beam = (blend & mc2::beam_vfx::kBeamBlendBit) != 0;   // procedural laser: payload rides in the vertex flags
    if (groupLogEnabled()) {
        static bool seen[6]{};
        if (!seen[mode]) {
            seen[mode] = true;
            mc2::fmt::print_err("[VFX_TUBE] blend={} vertices={}\n", mode, numIndices);
        }
    }
    const bool additive = mode == 2;
    // Bit 11 of the blend word marks missile smoke puffs (local uv + seed; the fragment shader erodes their edge); bit 9 is the beam lane's.
    const bool smokePuff = (blend & (2048 | 512)) == 2048;
    draw.additive = mode;
    draw.atlasColumns = kVfxCompactGeometryAtlas;
    const auto base = static_cast<uint32_t>(vertices.size());
    for (unsigned i = 0; i < numVerts; ++i) {
        mc2::fx::RenderVertex v{};
        std::copy_n(positions + i * 3, 3, v.position);
        std::copy_n(colors + i * 4, 4, v.color);
        std::copy_n(uvs + i * 2, 2, v.uv);
        if (beam) {
            v.flags = VfxGeometryTube | VfxGeometryUntextured | 512u | mc2::beam_vfx::vertexFlags(blend) | beamDevFlags();
            vertices.push_back(v);
            continue;
        }
        constexpr uint32_t clampUv = 16u; // vfx_particle.frag geometry UV policy
        v.flags = VfxGeometryTube | (additive ? VfxGeometryOneOne : 0u) |
                  ((blend & 256) != 0 ? clampUv : 0u) |
                  (mode == 4 || mode == 5 ? 512u : 0u) |
                  (mode == 3 ? 1024u : 0u) | (untextured ? VfxGeometryUntextured : 0u) | (smokePuff ? 2048u : 0u);
        vertices.push_back(v);
    }
    if (beam && (numVerts & 1u) == 0) {
        // The caller hands over MC2 world positions; the island's native-vertex shader expects render space and converts back itself
        // (its mc2ToRender is a swizzle that is its own inverse), so the section clamp works in MC2 world and the swap comes last.
        const auto* mvp = gos_GetTerrainMVPMat4();
        auto* pp = getGosPostProcess();
        const bool tubeLook = ((static_cast<unsigned>(blend) >> 10) & 7u) < 5u;   // laser tube ribbons (profiles 1..4); PPC ribbons clamp below
        if (tubeLook && mvp && pp) {
            // Each ribbon's colour.a is its foreshortening (beam_vfx.h tubeForeshorten): the ribbons depth-test against each other, so the
            // shader places every one of them by the true distance from the axis and fades those under ~1.5 px itself (no section clamp);
            // a cross-section under kMinTubePx face-on comes back widened about the axis.
            float position[mc2::beam_vfx::kTubeVerts * 3], foreshorten[mc2::beam_vfx::kTubeVerts / 2];
            std::fill_n(foreshorten, mc2::beam_vfx::kTubeVerts / 2, 1.0f);
            for (unsigned i = 0; i < numVerts && i < mc2::beam_vfx::kTubeVerts; ++i) std::copy_n(vertices[base + i].position, 3, position + i * 3);
            mc2::beam_vfx::tubeForeshorten(foreshorten, position, numVerts, mvp, static_cast<float>(pp->getWidth()), static_cast<float>(pp->getHeight()));
            for (unsigned i = 0; i < numVerts && i < mc2::beam_vfx::kTubeVerts; ++i) {
                std::copy_n(position + i * 3, 3, vertices[base + i].position);
                vertices[base + i].color[3] = foreshorten[i / 2];
            }
        }
        if (mvp && pp && !tubeLook)   // PPC: keep each cross-section at least a few pixels wide: thinner ones widen and fade (no aliasing, no shimmer)
            for (unsigned pair = 0; pair < numVerts / 2; ++pair) {
                auto& a = vertices[base + pair * 2];
                auto& b = vertices[base + pair * 2 + 1];
                const float f = mc2::beam_vfx::clampSection(a.position, b.position, mvp, static_cast<float>(pp->getWidth()),
                                                            static_cast<float>(pp->getHeight()), mc2::beam_vfx::kMinBeamPx);
                a.color[3] *= f;
                b.color[3] *= f;
            }
        for (unsigned i = 0; i < numVerts; ++i) {
            auto& v = vertices[base + i];
            const float x = v.position[0], y = v.position[1], z = v.position[2];
            v.position[0] = -x; v.position[1] = z; v.position[2] = y;
        }
    }
    for (unsigned n = 0; n < numIndices; ++n) elementIndices.push_back(base + indices[n]);
    draws.push_back(draw);
}
void submit(const std::vector<mc2::fx::RenderVertex>& vertices, const std::vector<VfxParticleDraw>& draws) {
    auto* pp = getGosPostProcess();
    const auto* mvp = gos_GetTerrainMVPMat4();
    if (mc2_vk_vfx_island_enabled() && pp && mvp && !vertices.empty())
        mc2_vk_vfx_indexed_run(vertices.data(), static_cast<uint32_t>(vertices.size()),
            elementIndices.data(), static_cast<uint32_t>(elementIndices.size()), draws.data(),
            static_cast<uint32_t>(draws.size()), mvp, nullptr, nullptr, pp->getWidth(), pp->getHeight());
}
}
extern "C" void gos_tube_ribbon_enqueue(const float* positions, const float* colors, const float* uvs,
    unsigned numVerts, const unsigned short* indices, unsigned numIndices, unsigned mlrHandle, int blendMode) {
    if (!positions || !colors || !uvs || !indices || !numVerts || !numIndices) return;
    ribbons.push_back({ribbonFloats.size(), ribbonIndices.size(), numVerts, numIndices, mlrHandle, blendMode});
    // One flat arena per frame (capacity kept) instead of four heap vectors per ribbon: positions, colours, uvs back to back.
    ribbonFloats.insert(ribbonFloats.end(), positions, positions + static_cast<size_t>(numVerts) * 3);
    ribbonFloats.insert(ribbonFloats.end(), colors, colors + static_cast<size_t>(numVerts) * 4);
    ribbonFloats.insert(ribbonFloats.end(), uvs, uvs + static_cast<size_t>(numVerts) * 2);
    ribbonIndices.insert(ribbonIndices.end(), indices, indices + numIndices);
}
extern "C" void gos_vfx_native_batch_begin() { mc2_vk_vfx_native_batch_begin(); }
extern "C" void gos_vfx_native_batch_end() {
    ZoneScopedN("VKIsl.Vfx.FrameBatch");
    mc2_vk_vfx_native_batch_end();
}
extern "C" void gos_tube_ribbon_flush_deferred() {
    if (ribbons.empty()) return;
    mc2::ScopedFlushTimer timer(2, "tube_deferred");
    ZoneScopedN("gos.TubeRibbon.FlushDeferred");
    vertices.clear(); elementIndices.clear(); draws.clear(); resolved.clear();
    // Enqueue carries MLR pool indices, not GOS handles. Resolve after the
    // camera's ResolveTextures/ForceLoadImages, just like card groups.
    { ZoneScopedN("Tube.Expand");
    for (const auto& r : ribbons) {
        auto entryIt = std::find_if(resolved.begin(), resolved.end(), [&](const auto& entry) { return entry.mlrHandle == r.mlrHandle; });
        if (entryIt == resolved.end()) {
            resolved.push_back({r.mlrHandle, 0});
            entryIt = resolved.end() - 1;
            if (r.mlrHandle && MidLevelRenderer::MLRTexturePool::Instance) {
                auto* entry = (*MidLevelRenderer::MLRTexturePool::Instance)[r.mlrHandle];
                if (entry && entry->GetImage()) entryIt->texture = entry->GetImage()->GetHandle();
            }
        }
        const float* pos = ribbonFloats.data() + r.floatAt;
        appendRibbon(vertices, draws, pos, pos + static_cast<size_t>(r.numVerts) * 3, pos + static_cast<size_t>(r.numVerts) * 7,
            r.numVerts, ribbonIndices.data() + r.indexAt, r.numIndices, entryIt->texture, r.mlrHandle == 0, r.blendMode);
    } }
    submit(vertices, draws);
    ribbons.clear(); ribbonFloats.clear(); ribbonIndices.clear();
}

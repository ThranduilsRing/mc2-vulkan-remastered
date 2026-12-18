// Native ribbon submission; the queue preserves the post-renderLists drain order.
#include "gos_particle_bridge_internal.h"
#include "vulkan_vfx_geometry.h"
#include "vfx_tube_soa.h"
#include "Gates/gate.h"
#include "beam_vfx.h"
#include "hitch_stats.h"
#include "../../mclib/fx/fx_render.h"
#include "mc2fmt.h"
#include "mlr/mlrtexturepool.hpp"
#include "mlr/mlrtexture.hpp"
#include <algorithm>
#include <cstdlib>

namespace {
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
    draw.additive = mode;
    draw.atlasColumns = kVfxCompactGeometryAtlas;
    const auto base = static_cast<uint32_t>(vertices.size());
    const uint32_t flags = mc2vfx::tubeRibbonFlags(blend, untextured);   // one word per ribbon, shared with the SoA path (vfx_tube_soa.h)
    for (unsigned i = 0; i < numVerts; ++i) {
        mc2::fx::RenderVertex v{};
        std::copy_n(positions + i * 3, 3, v.position);
        std::copy_n(colors + i * 4, 4, v.color);
        std::copy_n(uvs + i * 2, 2, v.uv);
        v.flags = flags;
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
// SHADERIZE-01 (MC2_VFX_TUBE_VS, default on): the frame's arena goes to the island as SoA records (vfx_tube_soa.h) and vfx_particle.vert
// does the per-vertex work appendRibbon does above. Same rejections, same draw order, one draw per ribbon. False: the frame
// batch is not open (or the island refused); the caller then takes the CPU path for this frame.
std::vector<VfxTubeSoaHeader> soaHeaders;
std::vector<uint32_t> soaIndices;
bool tubeVsEnabled() {
    static const bool on = mc2::gate::get<"MC2_VFX_TUBE_VS">();
    return on;
}
template <class Resolve>
bool submitSoa(Resolve&& resolveTexture) {
    auto* pp = getGosPostProcess();
    const auto* mvp = gos_GetTerrainMVPMat4();
    if (!mc2_vk_vfx_island_enabled() || !pp || !mvp || !mc2_vk_vfx_native_batch_is_open()) return false;
    soaHeaders.clear(); soaIndices.clear(); draws.clear();
    for (const auto& r : ribbons) {
        const unsigned texture = resolveTexture(r.mlrHandle);
        const bool untextured = r.mlrHandle == 0;
        const unsigned mode = static_cast<unsigned>(r.blendMode) & 255u;
        const unsigned short* idx = ribbonIndices.data() + r.indexAt;
        if ((!texture && !untextured) || mode > 5) continue;   // appendRibbon's rejections
        if (std::any_of(idx, idx + r.numIndices, [&](auto i) { return i >= r.numVerts; })) continue;
        VfxParticleDraw draw{};
        draw.start = static_cast<uint32_t>(soaIndices.size());
        draw.count = r.numIndices;
        draw.texture = texture;
        draw.additive = mode;
        draw.atlasColumns = kVfxSoaTubeAtlas;
        draw.soaHeader = static_cast<uint32_t>(soaHeaders.size());
        soaHeaders.push_back({static_cast<uint32_t>(r.floatAt), r.numVerts, mc2vfx::tubeRibbonFlags(r.blendMode, untextured),
                              mc2vfx::tubeRibbonOp(r.blendMode, r.numVerts)});
        soaIndices.insert(soaIndices.end(), idx, idx + r.numIndices);   // widened, ribbon-local: no rebase
        draws.push_back(draw);
    }
    if (draws.empty()) return true;
    return mc2_vk_vfx_tube_soa_append(ribbonFloats.data(), static_cast<uint32_t>(ribbonFloats.size()), soaHeaders.data(),
        static_cast<uint32_t>(soaHeaders.size()), soaIndices.data(), static_cast<uint32_t>(soaIndices.size()), draws.data(),
        static_cast<uint32_t>(draws.size()), mvp, pp->getWidth(), pp->getHeight()) != 0;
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
    mc2_hitch2::Scope zTube("tube.expand");
    vertices.clear(); elementIndices.clear(); draws.clear(); resolved.clear();
    // Enqueue carries MLR pool indices, not GOS handles. Resolve after the
    // camera's ResolveTextures/ForceLoadImages, just like card groups.
    auto resolveTexture = [](unsigned mlrHandle) {
        auto entryIt = std::find_if(resolved.begin(), resolved.end(), [&](const auto& entry) { return entry.mlrHandle == mlrHandle; });
        if (entryIt == resolved.end()) {
            resolved.push_back({mlrHandle, 0});
            entryIt = resolved.end() - 1;
            if (mlrHandle && MidLevelRenderer::MLRTexturePool::Instance) {
                auto* entry = (*MidLevelRenderer::MLRTexturePool::Instance)[mlrHandle];
                if (entry && entry->GetImage()) entryIt->texture = entry->GetImage()->GetHandle();
            }
        }
        return entryIt->texture;
    };
    if (tubeVsEnabled()) {
        bool sent = false;
        { ZoneScopedN("Tube.Soa"); mc2_hitch2::Scope zSoa("tube.soa"); sent = submitSoa(resolveTexture); }
        if (sent) { ribbons.clear(); ribbonFloats.clear(); ribbonIndices.clear(); return; }
        draws.clear();
    }
    { ZoneScopedN("Tube.Expand");
    for (const auto& r : ribbons) {
        const unsigned texture = resolveTexture(r.mlrHandle);
        const float* pos = ribbonFloats.data() + r.floatAt;
        appendRibbon(vertices, draws, pos, pos + static_cast<size_t>(r.numVerts) * 3, pos + static_cast<size_t>(r.numVerts) * 7,
            r.numVerts, ribbonIndices.data() + r.indexAt, r.numIndices, texture, r.mlrHandle == 0, r.blendMode);
    } }
    { mc2_hitch2::Scope zSub("tube.submit"); submit(vertices, draws); }
    ribbons.clear(); ribbonFloats.clear(); ribbonIndices.clear();
}

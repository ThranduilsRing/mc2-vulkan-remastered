// vulkan_vfx_island_vegetation.cpp: the ground cover and grass draw of the VFX island (pipelines, GPU cull and the indirect strips).
// The island state and the helpers it shares with the effect draws are declared in vulkan_vfx_island_internal.h.

#include <volk.h>
#include "Gates/gate.h"
#include "vk_render_pass_timer.h"
#include "vk_gpu_profile.h"   // MC2_VK_GPU_SCOPE
#include "Gates/preferences_values.h"   // runtimePreferences().useShadows

#include <vk_mem_alloc.h>

#include "vk_image_resource.h"
#include "vk_island_util.h"
#include "vk_owned.h"
#include "vulkan_context.h"
#include "grass_shadow_mask.h"
#include "vk_dynamic_rendering.h"
#include "vulkan_vfx_island.h"
#include "vulkan_vfx_island_internal.h"
#include "vulkan_vfx_geometry.h"
#include "texture_decode.h"
#include "vk_vegetation_state.h"
#include "gos_vegetation.h"
#include "vk_vegetation_ground.h"
#include "vk_rt_descriptors.h"
#include "vk_rt_scene.h"
#include "mc2fmt.h"

#include <tracy/Tracy.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>

using namespace mc2vfx;

namespace mc2vfx {

// Ground grass pipelines, made for the first mission that grows it. A failure costs the grass, never the island's other effects;
// a failed ray traced variant costs only that: the ordinary one draws in its place.
void ensure_grass(VfxIsland* s, int w, int h) {
    if (s->grassTried || !s->vegetationPipe || !GosVegetation::groundGrassActive()) return;
    s->grassTried = true;
    const auto load = [&](const char* file) { return mc2vk::OwnedShaderModule(s->device, load_spv(s->device, spv_dir() + file)); };
    s->grassVert = load("grass_tuft.vert.spv");
    s->grassFrag = load("grass_tuft.frag.spv");
    if (s->sunReady) s->grassSunFrag = load("grass_tuft_rt.frag.spv");
    if (s->grassVert && s->grassFrag) {
        s->grassDepthPipe = make_pipeline(s, w, h, false, false, true, 1, false, true);
        s->grassPipe = make_pipeline(s, w, h, false, false, true, 1);
        if (s->grassSunFrag) s->grassSunPipe = make_pipeline(s, w, h, false, false, true, 1, false, false, false, true);
        s->grassReady = s->grassDepthPipe && s->grassPipe;
        if (s->grassReady && s->sunReady && !s->grassSunPipe) mc2::fmt::print_err("[VEG_GPU] ground grass: no ray traced pipeline, the ordinary one draws\n");
    }
    // Without its shadow the grass still draws.
    if (s->grassReady) {
        s->grassShadowVert = load("grass_shadow.vert.spv");
        s->grassShadowFrag = load("grass_shadow.frag.spv");
        if (s->sunReady) s->grassShadowSunFrag = load("grass_shadow_rt.frag.spv");
        if (s->grassShadowVert && s->grassShadowFrag) s->grassShadowPipe = make_pipeline(s, w, h, false, false, true, 2);
        if (s->grassShadowVert && s->grassShadowSunFrag) s->grassShadowSunPipe = make_pipeline(s, w, h, false, false, true, 2, false, false, false, true);
        if (!s->grassShadowMask.create(mc2vk::getOrCreateEngineVulkanContext(), static_cast<uint32_t>(w), static_cast<uint32_t>(h), s->sceneFmts, s->sceneDepthFmt)) {
            s->grassShadowPipe.reset(); s->grassShadowSunPipe.reset();
        }
        if (!s->grassShadowPipe || (s->sunReady && !s->grassShadowSunPipe)) mc2::fmt::print_err("[VEG_GPU] ground grass shadow pipeline unavailable\n");
    }
    if (!s->grassReady) mc2::fmt::print_err("[VEG_GPU] ground grass pipelines unavailable: no grass is drawn\n");
}

}  // namespace mc2vfx

// Vegetation: GPU cull (cull -> scan -> compact) and the two indirect strips, in this island's own command buffer and parity slot. Nothing per instance
// crosses the CPU; the frame ring carries only the cull parameters and the block-visibility field.
bool mc2_vk_vfx_vegetation_run(const mc2veg::CullParams& params, const float* worldToClipGL, std::span<const uint32_t> visibility, int w, int h) {
    if (w <= 0 || h <= 0 || worldToClipGL == nullptr) return false;
    if (!mc2veg::State::exists()) return false;
    mc2veg::State& vegState = mc2veg::State::instance();
    mc2veg::State* veg = &vegState;
    if (!veg->ready()) return false;
    const auto ground = mc2_vk_ground_lighting_frame();
    if (!ground) return false;
    ZoneScopedN("VKIsl.Vfx.Vegetation");
    mc2vk::VulkanContext& slotCtx = mc2vk::getOrCreateEngineVulkanContext();
    VfxIsland* s = acquire_island(w, h);
    // The island skips the vegetation pipeline when vegetation was off at its creation; a later quality change does not re-create it.
    if (!s || !s->vegetationPipe) return false;
    const uint32_t par = take_slot(s, slotCtx);
    if (!slotCtx.wait(mc2vk::GpuTicket{s->ticket[par], 0}, 5ull * 1000 * 1000 * 1000, "vfx_slot")) { setFallback("slot_timeout"); s->disabled = true; return false; }
    // The vegetation state keeps one buffer set per engine frame slot (it is not per island slot): the set is free once the last
    // vegetation submit that used it has retired, whichever call index the vegetation call got this frame. Only that submit
    // touches the set, so wait on its ticket, not on the other island slots of the frame slot.
    const uint32_t vegPar = par / kVfxCallsPerFrame;
    if (!slotCtx.wait(mc2vk::GpuTicket{s->vegTicket[vegPar], 0}, 5ull * 1000 * 1000 * 1000, "vfx_veg_slot")) { setFallback("slot_timeout"); s->disabled = true; return false; }
    const VkDeviceSize align = slotCtx.frameAlignment();
    if (!prepare_shadow_descriptors(s, par)) return false;
    s->groundLighting[par % kVfxCallsPerFrame].copy(s->device, vegPar, *ground);
    const VkDeviceSize cullOff = mc2vk::alignUp(sizeof(VfxVsParams), align);
    const VkDeviceSize visOff = mc2vk::alignUp(cullOff + sizeof(mc2veg::CullParams), align);
    const mc2vk::FrameAlloc span = slotCtx.frameAlloc(visOff + std::max<VkDeviceSize>(visibility.size_bytes(), 16));
    if (!span) { setFallback("frame_ring_alloc_failed"); return false; }
    fill_frame_params(span.ptr, worldToClipGL, nullptr, nullptr, w, h);
    write_ring_bindings(s, par, span.buffer, span.range);
    const uint32_t dynOffsets[2] = {static_cast<uint32_t>(span.offset), static_cast<uint32_t>(span.offset + cullOff)};
    const auto page = get_page(s, kVfxVegetationAtlas, par);
    if (!page || s->disabled) return false;

    VkCommandBuffer cb = s->cbuf[par];
    vkResetCommandPool(s->device, s->cpool[par].get(), 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) { setFallback("record_failed"); s->disabled = true; return false; }
    vk_render_pass_timer::Begin(cb, gos_render_pass_timer::Pass_AlphaVfx);
    vk_render_pass_timer::CancelUnlessSubmitted timerGuard(gos_render_pass_timer::Pass_AlphaVfx);
    const bool culled = veg->record(slotCtx, cb, vegPar, span, cullOff, visOff, params, visibility);
    if (culled) {
        MC2_VK_GPU_SCOPE(gpuScope, cb, "VKIsl.Vegetation");   // all attachments LOAD: no clear values
        const bool grass = s->grassReady && veg->prepareGrass(slotCtx, cb, vegPar, s->groundLighting[0].layout(), s->groundLighting[par % kVfxCallsPerFrame].set(vegPar), ground->offsets);
        auto sunTlas = s->sunReady ? mc2vk::rt::scene::sunShadowTlas() : VK_NULL_HANDLE;
        if (sunTlas && !mc2vk::rt::scene::writeSunCutouts(s->sunSets[vegPar])) sunTlas = VK_NULL_HANDLE;
        if (sunTlas) s->sunSets[vegPar].writeTlas(s->device, 0, sunTlas);
        const auto bindSets = [&] {
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 0, 1, &s->set[par], 2, dynOffsets);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 1, 1, &*page, 0, nullptr);
            const uint32_t drawDyn[2] = {veg->paramsDynamicOffset(vegPar), static_cast<uint32_t>(span.offset + visOff)};
            const VkDescriptorSet drawSet = veg->drawSet(vegPar);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 2, 1, &drawSet, 2, drawDyn);
            const VkDescriptorSet groundSet = s->groundLighting[par % kVfxCallsPerFrame].set(vegPar);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 3, 1, &groundSet, 4, ground->offsets.data());
            if (sunTlas) {
                const VkDescriptorSet sunSet = s->sunSets[vegPar].set();
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegLayout.get(), 4, 1, &sunSet, 0, nullptr);
            }
        };
        mc2vk::infra::setSceneViewport(cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h));
        // On the bare ground, before any blade: what the grass then covers never shows it.
        // Ray-traced sun shadows can be off, or not ready this frame, on a card that has them: then the ordinary variant draws.
        const VkPipeline grassShadow = (sunTlas && s->grassShadowSunPipe ? s->grassShadowSunPipe : s->grassShadowPipe).get();
        const bool shadowed = grass && grassShadow && mc2::options::runtimePreferences().useShadows;
        if (shadowed) {
            MC2_VK_GPU_SCOPE(shadowScope, cb, "VKIsl.Vegetation.Shadow");
            s->grassShadowMask.begin(slotCtx, cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h), s->sDepthRes->view.get(), s->sceneDepthFmt);
            mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, grassShadow);
            bindSets();
            veg->drawGrass(cb, vegPar);   // every class: neighbours on both sides of a class line must match
            s->grassShadowMask.end(slotCtx, cb);
        }
        mc2vk::dynrender::beginSceneLoad(slotCtx, cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h), s->sColorRes->view.get(), s->sNormalRes->view.get(),
                                         s->sDepthRes->view.get(), s->sceneDepthFmt);
        if (shadowed) {
            MC2_VK_GPU_SCOPE(applyScope, cb, "VKIsl.Vegetation.ShadowApply");
            s->grassShadowMask.applyTo(cb);
            mc2vk::infra::setSceneViewport(cb, static_cast<uint32_t>(w), static_cast<uint32_t>(h));   // the apply pipeline has a fixed scissor: binding it left the scissor undefined for the dynamic ones below
        }
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->vegetationDepthPipe.get());
        bindSets();
        {
            MC2_VK_GPU_SCOPE(depthScope, cb, "VKIsl.Vegetation.Depth");
            if (veg->hasCards()) veg->drawIndirect(cb, vegPar);
            if (grass) {
                mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s->grassDepthPipe.get());
                veg->drawGrass(cb, vegPar);
            }
        }
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, (sunTlas ? s->vegetationSunPipe : s->vegetationPipe).get());   // shading pass; the bound sets stay valid (same layout)
        {
            MC2_VK_GPU_SCOPE(shadeScope, cb, "VKIsl.Vegetation.Shade");
            if (veg->hasCards()) veg->drawIndirect(cb, vegPar);
            if (grass) {
                mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, (sunTlas && s->grassSunPipe ? s->grassSunPipe : s->grassPipe).get());
                veg->drawGrass(cb, vegPar);
            }
        }
        // Soft card edges. Ground grass and stones are opaque (and card art is off with them), so there is nothing to blend.
        if (!veg->grass()) {
            mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, (sunTlas ? s->vegetationSunFringePipe : s->vegetationFringePipe).get());
            veg->drawIndirect(cb, vegPar);
        }
        mc2vk::dynrender::end(slotCtx, cb);
        gpuScope.end();
    }
    vk_render_pass_timer::End(cb, gos_render_pass_timer::Pass_AlphaVfx);
    if (vkEndCommandBuffer(cb) != VK_SUCCESS) { setFallback("record_failed"); s->disabled = true; return false; }
    if (!culled) return false;

    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    { ZoneScopedN("VKIsl.Vfx.Submit");
      uint64_t value = 0;
      if (slotCtx.submit(si, VK_NULL_HANDLE, &value) != VK_SUCCESS) { setFallback("submit_failed"); s->disabled = true; return false; }
      s->ticket[par] = value; s->vegTicket[vegPar] = value; }
    timerGuard.submitted();
    if (!g_health.nativeVegetationDraws) vlog("native_geometry kind=vegetation gpu_cull=1 regions=%u instances=%u", veg->regionCount(), veg->instanceCount());
    g_health.nativeVegetationDraws += 3;
    ++g_health.usedVulkan;
    return true;
}

void mc2_vk_vfx_vegetation_atlas(const mc2tex::TextureArrayCpu& atlas) {
    vegetationAtlas = atlas.levels.empty() ? nullptr : std::make_shared<mc2tex::TextureArrayCpu>(atlas);
}

// vk_vegetation_state.cpp -- see vk_vegetation_state.h.

#include "vk_vegetation_state.h"

#include "vk_gpu_profile.h"
#include "vk_island_util.h"
#include "vk_one_shot.h"
#include "vulkan_context.h"
#include "vk_barrier_batch_vk.h"

#include "mc2fmt.h"
#include "RenderCore/GpuResidencyPolicy.h"
#include "Gates/render_options.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace mc2veg {
bool State::exists() {
    auto* ctx = mc2vk::engineVulkanContextIfValid();
    return ctx && ctx->islandSlot(mc2vk::IslandSlot::Vegetation) != nullptr;
}

State& State::instance() {
    auto& slot = mc2vk::getOrCreateEngineVulkanContext().islandSlot(mc2vk::IslandSlot::Vegetation);
    if (!slot) slot = std::make_unique<State>();
    return static_cast<State&>(*slot);
}

void State::release() {
    if (auto* ctx = mc2vk::engineVulkanContextIfValid()) ctx->retireIsland(mc2vk::IslandSlot::Vegetation);
}

void State::clear(mc2vk::VulkanContext& ctx) {
    // In-flight frames may still read these: retire on the open-frame ticket instead of idling the device.
    if (instances_) ctx.retire(std::move(instances_));
    if (regions_) ctx.retire(std::move(regions_));
    if (blades_) ctx.retire(std::move(blades_));
    // Each parity's outputs may still be read by a frame in flight: retire them with the population.
    for (Slot& s : slot_) {
        if (s.counts) ctx.retire(std::move(s.counts));
        if (s.offsets) ctx.retire(std::move(s.offsets));
        if (s.dense) ctx.retire(std::move(s.dense));
        if (s.args) ctx.retire(std::move(s.args));
        if (s.stats) ctx.retire(std::move(s.stats));
        if (s.visList) ctx.retire(std::move(s.visList));
        if (s.survive) ctx.retire(std::move(s.survive));
        if (s.grassList) ctx.retire(std::move(s.grassList));
        if (s.grassData) ctx.retire(std::move(s.grassData));
        if (s.grassDraws) ctx.retire(std::move(s.grassDraws));
        if (s.grassStats) ctx.retire(std::move(s.grassStats));
        s = Slot{};
    }
    instanceCount_ = regionCount_ = 0;
    for (VkBuffer& b : ringBound_) b = VK_NULL_HANDLE;
    for (VkBuffer& b : drawRingBound_) b = VK_NULL_HANDLE;
    lastSurvivors_ = 0;
    capLogged_ = false;
}

uint32_t State::strideFor(uint64_t instances, uint64_t regions, bool grass) {
    return RenderCore::vegetationStride(instances, regions, RenderCore::gpuResidencyPolicy(mc2::options::current().shadowQuality).vegetation, mc2vk::infra::headroom(), grass);
}

bool State::upload(mc2vk::VulkanContext& ctx, std::span<const GpuInstance> instances, std::span<const GpuRegion> regions) {
    clear(ctx);
    if (instances.empty() || regions.empty()) return true;   // an empty population is a valid population
    // Dense IDs reserve bit 31 for the conservative near-foot flag, including release builds.
    if (instances.size() >= (uint64_t{1} << 31)) return false;
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(ctx.physicalDevice(), &properties);
    const VkDeviceSize maxRange = properties.limits.maxStorageBufferRange;
    const VkDeviceSize instBytes = instances.size_bytes(), regBytes = regions.size_bytes();
    const uint32_t visibleCapacity = static_cast<uint32_t>(std::min(instances.size(), static_cast<size_t>(mc2::vegetation::kVisibleCapacity)));
    const auto policy = RenderCore::gpuResidencyPolicy(mc2::options::current().shadowQuality);
    // The shared packed model (strideFor and the placer's capacity use the same one) against the preset ceiling; the
    // load-time staging overlap is added for the live-headroom admission.
    const uint64_t residentBytes = RenderCore::vegetationBytes(instances.size(), regions.size());
    const uint64_t bytes = residentBytes + RenderCore::vegetationStagingBytes(instances.size(), regions.size()) +
        (bladeData_.empty() ? 0 : RenderCore::vegetationGrassBytes(instances.size()));
    if (residentBytes > policy.vegetation || !mc2vk::infra::admit(bytes) || properties.limits.maxComputeWorkGroupInvocations < 128 ||
        properties.limits.maxComputeWorkGroupSize[0] < 128 || properties.limits.maxComputeSharedMemorySize < 128 * sizeof(uint32_t)) {
        mc2::fmt::print_err("[VK_RESIDENCY v1] refused=vegetation bytes={:d} policy={:d} fallback=off reason=preset_budget_or_device_limits\n", mc2::fmt::as_u64(bytes), mc2::fmt::as_u64(policy.vegetation));
        return true;
    }
    if (instBytes > maxRange || regBytes > maxRange || regions.size() > 65535u) {   // 65535: guaranteed indirect dispatch groups in x, one per visible region
        mc2::fmt::print_err("[VEG_GPU] population upload failed: storage or residency budget exceeded\n");
        return false;
    }
    const uint32_t instanceCount = static_cast<uint32_t>(instances.size()), regionCount = static_cast<uint32_t>(regions.size());
    const VkBufferUsageFlags kStore = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    static_assert(kSlots == 3); // vegetationBytes accounts for three population-sized survive bitsets
    const VkDeviceSize surviveBytes = ((VkDeviceSize(instanceCount) + 31) / 32) * 4;
    // Binding 4 of the draw set is always bound; the card modes get a few zeros.
    const std::vector<float> noBlades(16, 0.0f);
    const std::vector<float>& blades = bladeData_.empty() ? noBlades : bladeData_;
    const VkDeviceSize bladeBytes = blades.size() * sizeof(float);
    mc2vk::OwnedBuffer stageInst, stageReg, stageBlades;
    if (!stageBlades.createFilled(ctx.allocator(), ctx.device(), blades.data(), bladeBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "veg.stage.blades") ||
        !blades_.createDeviceLocal(ctx.allocator(), ctx.device(), bladeBytes, kStore | VK_BUFFER_USAGE_TRANSFER_DST_BIT, "veg.blades") ||
        !stageInst.createFilled(ctx.allocator(), ctx.device(), instances.data(), instBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "veg.stage.instances") ||
        !stageReg.createFilled(ctx.allocator(), ctx.device(), regions.data(), regBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "veg.stage.regions") ||
        !instances_.createDeviceLocal(ctx.allocator(), ctx.device(), instBytes, kStore | VK_BUFFER_USAGE_TRANSFER_DST_BIT, "veg.instances") ||
        !regions_.createDeviceLocal(ctx.allocator(), ctx.device(), regBytes, kStore | VK_BUFFER_USAGE_TRANSFER_DST_BIT, "veg.regions")) {
        mc2::fmt::print_err("[VEG_GPU] population upload failed: buffer allocation (instances={:d} regions={:d})\n", mc2::fmt::as_u32(instanceCount), mc2::fmt::as_u32(regionCount));
        clear(ctx);
        return false;
    }
    for (uint32_t i = 0; i < kSlots; ++i) {
        Slot& s = slot_[i];
        if (!s.counts.createDeviceLocal(ctx.allocator(), ctx.device(), VkDeviceSize(regionCount) * 4, kStore, "veg.counts", static_cast<int>(i)) ||
            !s.offsets.createDeviceLocal(ctx.allocator(), ctx.device(), VkDeviceSize(regionCount) * 4, kStore, "veg.offsets", static_cast<int>(i)) ||
            !s.visList.createDeviceLocal(ctx.allocator(), ctx.device(), VkDeviceSize(regionCount) * 4, kStore, "veg.visList", static_cast<int>(i)) ||
            !s.survive.createDeviceLocal(ctx.allocator(), ctx.device(), surviveBytes, kStore | VK_BUFFER_USAGE_TRANSFER_DST_BIT, "veg.survive", static_cast<int>(i)) ||
            !s.dense.createDeviceLocal(ctx.allocator(), ctx.device(), VkDeviceSize(visibleCapacity) * 4, kStore, "veg.dense", static_cast<int>(i)) ||
            !s.stats.createHostWritable(ctx.allocator(), ctx.device(), 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, "veg.stats", static_cast<int>(i)) ||
            !s.args.createDeviceLocal(ctx.allocator(), ctx.device(), 64, kStore | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "veg.args", static_cast<int>(i))) {
            mc2::fmt::print_err("[VEG_GPU] population upload failed: output buffer allocation\n");
            clear(ctx);
            return false;
        }
        // Ground grass: three class lists and 16 B per survivor.
        if (!bladeData_.empty() &&
            (!s.grassList.createDeviceLocal(ctx.allocator(), ctx.device(), VkDeviceSize(visibleCapacity) * 4 * 3, kStore, "veg.grassList", static_cast<int>(i)) ||
             !s.grassData.createDeviceLocal(ctx.allocator(), ctx.device(), VkDeviceSize(visibleCapacity) * 16, kStore, "veg.grassData", static_cast<int>(i)) ||
             !s.grassStats.createHostWritable(ctx.allocator(), ctx.device(), 48, VK_BUFFER_USAGE_TRANSFER_DST_BIT, "veg.grassStats", static_cast<int>(i)) ||
             !s.grassDraws.createDeviceLocal(ctx.allocator(), ctx.device(), 64, kStore | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "veg.grassDraws", static_cast<int>(i)))) {
            mc2::fmt::print_err("[VEG_GPU] population upload failed: grass buffer allocation\n");
            clear(ctx);
            return false;
        }
    }
    const bool ok = mc2vk::submitOneShot(ctx, [&](VkCommandBuffer cb) {
        const VkBufferCopy ci{0, 0, instBytes}, cr{0, 0, regBytes};
        const VkBufferCopy cg{0, 0, bladeBytes};
        vkCmdCopyBuffer(cb, stageBlades.get(), blades_.get(), 1, &cg);
        vkCmdCopyBuffer(cb, stageInst.get(), instances_.get(), 1, &ci);
        vkCmdCopyBuffer(cb, stageReg.get(), regions_.get(), 1, &cr);
        // Empty draw arguments until the first cull: an indirect draw with instanceCount 0.
        for (Slot& s : slot_) vkCmdFillBuffer(cb, s.args.get(), 0, 64, 0);
        mc2vk::sync::cmdMemoryBarrier(ctx, cb, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
            VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
    }, "veg_population_upload");
    if (!ok) {
        mc2::fmt::print_err("[VEG_GPU] population upload failed: copy submit\n");
        clear(ctx);
        return false;
    }
    instanceCount_ = instanceCount;
    stones_ = std::ranges::any_of(instances, [](const GpuInstance& i) { return (i.appearance >> 30u) == 3u; });   // vegIsTuft's test
    regionCount_ = regionCount;
    ++generation_;
    const VkDeviceSize outBytes = VkDeviceSize(visibleCapacity) * 4 * kSlots + VkDeviceSize(regionCount) * 8 * kSlots + surviveBytes * kSlots;
    ++stats_.uploads;
    stats_.uploadBytes += instBytes + regBytes;
    stats_.instances = instanceCount;
    stats_.regions = regionCount;
    mc2::fmt::print_err("[VEG_GPU] population upload #{:d}: instances={:d} regions={:d} avg_per_region={:d} uploaded_bytes={:d} resident_output_bytes={:d}\n",
        mc2::fmt::as_u64(stats_.uploads), mc2::fmt::as_u32(instanceCount), mc2::fmt::as_u32(regionCount), mc2::fmt::as_u32(regionCount ? instanceCount / regionCount : 0u),
        mc2::fmt::as_u64(instBytes + regBytes), mc2::fmt::as_u64(outBytes));
    return true;
}

bool State::ensurePipelines(mc2vk::VulkanContext& ctx) {
    ensureDrawLayout(ctx);
    if (!pipelinesTried_) {
        pipelinesTried_ = true;
        const auto S = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, SD = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, UD = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        const std::vector<mc2vk::ComputeBinding> bindings{{0, UD}, {1, SD}, {2, S}, {3, S}, {5, S}, {6, S}, {7, S}, {8, S}, {9, S}, {10, S}};
        const std::string dir = vk_island_util::spvDir();
        pipelinesOk_ = region_.create(ctx.device(), dir + "vegetation_region.comp.spv", bindings, "veg.region") &&
                       cull_.create(ctx.device(), dir + "vegetation_cull.comp.spv", bindings, "veg.cull") &&
                       compact_.create(ctx.device(), dir + "vegetation_compact.comp.spv", bindings, "veg.compact") &&
                       sets_.create(ctx.device(), cull_, kSlots, "veg.sets");
        if (!pipelinesOk_) mc2::fmt::print_err("[VEG_GPU] compute pipelines unavailable: GPU vegetation declined\n");
        boundGeneration_ = 0;
    }
    if (!pipelinesOk_ || !ready()) return false;
    if (boundGeneration_ != generation_) {
        // The population was replaced while earlier frames may still be pending on the old sets: only mark every parity dirty. Each parity's sets are
        // rewritten in record() after that parity's ticket wait, never while a pending submit can read them.
        for (bool& d : descDirty_) d = true;
        boundGeneration_ = generation_;
    }
    return true;
}

void State::writeSlotSets(mc2vk::VulkanContext& ctx, uint32_t i) {
    const auto S = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    sets_.write(ctx.device(), i, 2, S, instances_.get());
    sets_.write(ctx.device(), i, 3, S, regions_.get());
    sets_.write(ctx.device(), i, 5, S, slot_[i].counts.get());
    sets_.write(ctx.device(), i, 6, S, slot_[i].offsets.get());
    sets_.write(ctx.device(), i, 7, S, slot_[i].dense.get());
    sets_.write(ctx.device(), i, 8, S, slot_[i].args.get());
    sets_.write(ctx.device(), i, 9, S, slot_[i].visList.get());
    sets_.write(ctx.device(), i, 10, S, slot_[i].survive.get());
    if (drawSets_[i]) {
        const VkDescriptorBufferInfo infos[3] = {{instances_.get(), 0, VK_WHOLE_SIZE}, {slot_[i].dense.get(), 0, VK_WHOLE_SIZE}, {blades_.get(), 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet w[3]{};
        for (uint32_t b = 0; b < 3; ++b) {
            w[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[b].dstSet = drawSets_[i]; w[b].dstBinding = b == 2 ? 4u : b; w[b].descriptorCount = 1;
            w[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[b].pBufferInfo = &infos[b];
        }
        vkUpdateDescriptorSets(ctx.device(), 3, w, 0, nullptr);
        if (slot_[i].grassList) {
            mc2vk::writeDynamicBinding(ctx.device(), drawSets_[i], 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, slot_[i].grassList.get(), VK_WHOLE_SIZE);
            mc2vk::writeDynamicBinding(ctx.device(), drawSets_[i], 6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, slot_[i].grassData.get(), VK_WHOLE_SIZE);
        }
    }
}

bool State::record(mc2vk::VulkanContext& ctx, VkCommandBuffer cb, uint32_t par, const mc2vk::FrameAlloc& span, VkDeviceSize paramsOff, VkDeviceSize visOff,
                   CullParams params, std::span<const uint32_t> visibility) {
    if (par >= kSlots || !span || regionCount_ == 0 || !ensurePipelines(ctx)) return false;
    if (descDirty_[par]) { writeSlotSets(ctx, par); descDirty_[par] = false; }   // this parity's slot wait has completed: its sets are idle
    params.counts[0] = regionCount_;
    params.counts[1] = instanceCount_;
    params.counts[2] = static_cast<uint32_t>(params.grid[2]);
    params.flags[3] = std::min(instanceCount_, mc2::vegetation::kVisibleCapacity);
    std::memcpy(static_cast<uint8_t*>(span.ptr) + paramsOff, &params, sizeof(params));
    if (!visibility.empty()) std::memcpy(static_cast<uint8_t*>(span.ptr) + visOff, visibility.data(), visibility.size_bytes());
    frameUploadBytes_ += sizeof(params) + visibility.size_bytes();
    ensureDrawLayout(ctx);
    if (slot_[par].statsPending) {   // this parity's previous submit retired before the caller got here
        uint32_t survivors[2] = {};   // drawn (capped), wanted (unclamped)
        slot_[par].stats.read(survivors, sizeof(survivors));
        lastSurvivors_ = survivors[0];
        slot_[par].statsPending = false;
        // Smoke floor input: what the cull actually drew, periodically (a once-per-run population line cannot see a cull to zero).
        if ((statsReads_++ & 63u) == 0u)
            mc2::fmt::print_err("[VEG_GPU] visible survivors={:d} cap={:d}\n", mc2::fmt::as_u32(survivors[0]), mc2::fmt::as_u32(params.flags[3]));
        if (survivors[1] > params.flags[3] && !capLogged_) {
            capLogged_ = true;
            mc2::fmt::print_err("[VEG_GPU] visible cap reached: wanted={:d} cap={:d} (every region thinned evenly)\n",
                                mc2::fmt::as_u32(survivors[1]), mc2::fmt::as_u32(params.flags[3]));
        }
    }
    paramsDynOffset_[par] = static_cast<uint32_t>(span.offset + paramsOff);
    paramsRing_[par] = span.buffer;
    if (drawSets_[par] && drawRingBound_[par] != span.buffer) {
        mc2vk::writeDynamicBinding(ctx.device(), drawSets_[par], 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, span.buffer, sizeof(CullParams));
        mc2vk::writeDynamicBinding(ctx.device(), drawSets_[par], 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, span.buffer, span.range);
        drawRingBound_[par] = span.buffer;
    }
    const VkDescriptorSet set = sets_.set(par);
    if (ringBound_[par] != span.buffer) {
        mc2vk::writeDynamicBinding(ctx.device(), set, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, span.buffer, sizeof(CullParams));
        mc2vk::writeDynamicBinding(ctx.device(), set, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, span.buffer, span.range);
        ringBound_[par] = span.buffer;
    }
    const uint32_t dyn[2] = {static_cast<uint32_t>(span.offset + paramsOff), static_cast<uint32_t>(span.offset + visOff)};
    MC2_VK_GPU_SCOPE(gpuScope, cb, "VKIsl.VegCull");
    const VkPipelineStageFlags cs = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    // Regions can share a word: clear every bit (including false and invisible results) before atomic cull writes.
    // The caller has retired this frame slot's previous readers before record().
    mc2vk::cmdBarrier(cb, cs, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdFillBuffer(cb, slot_[par].survive.get(), 0, VK_WHOLE_SIZE, 0);
    mc2vk::cmdBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, cs, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    // Level 1: one workgroup picks the visible regions and writes the indirect dispatch (args byte 48); level 2 runs over them only.
    region_.bind(cb, set, dyn);
    vkCmdDispatch(cb, 1, 1, 1);
    mc2vk::cmdBarrier(cb, cs, VK_ACCESS_SHADER_WRITE_BIT, cs | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
    cull_.bind(cb, set, dyn);
    vkCmdDispatchIndirect(cb, slot_[par].args.get(), 48);
    mc2vk::cmdBarrier(cb, cs, VK_ACCESS_SHADER_WRITE_BIT, cs, VK_ACCESS_SHADER_READ_BIT); // counts, offsets and survive bits -> compact
    compact_.bind(cb, set, dyn);
    vkCmdDispatchIndirect(cb, slot_[par].args.get(), 48);
    mc2vk::cmdBarrier(cb, cs, VK_ACCESS_SHADER_WRITE_BIT,
                      VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | cs,
                      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    // The survivor total, read back by the next frame of this parity (a diagnostic; nothing waits for it).
    const VkBufferCopy total{32, 0, 8};   // args[8] drawn, args[9] unclamped
    vkCmdCopyBuffer(cb, slot_[par].args.get(), slot_[par].stats.get(), 1, &total);
    mc2vk::cmdBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    slot_[par].statsPending = true;
    return true;
}

bool State::ensureDrawLayout(mc2vk::VulkanContext& ctx) {
    if (drawTried_) return drawDsl_ && drawSets_[0];
    drawTried_ = true;
    VkDescriptorSetLayoutBinding b[7]{};
    for (uint32_t i = 0; i < 7; ++i) {
        b[i].binding = i; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        b[i].descriptorType = i < 2 || i >= 4 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : i == 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    }
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 7; lci.pBindings = b;
    const VkDevice dev = ctx.device();
    if (!mc2vk::create(drawDsl_, dev, [&](VkDescriptorSetLayout* o) { return vkCreateDescriptorSetLayout(dev, &lci, nullptr, o); })) return false;
    const VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5 * kSlots}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kSlots}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, kSlots}};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = kSlots; pci.poolSizeCount = 3; pci.pPoolSizes = sizes;
    if (!mc2vk::create(drawPool_, dev, [&](VkDescriptorPool* o) { return vkCreateDescriptorPool(dev, &pci, nullptr, o); })) return false;
    VkDescriptorSetLayout layouts[kSlots];
    for (auto& layout : layouts) layout = drawDsl_.get();
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = drawPool_.get(); ai.descriptorSetCount = kSlots; ai.pSetLayouts = layouts;
    if (MC2_VK_ALLOC_SETS(dev, &ai, drawSets_) != VK_SUCCESS) { drawSets_[0] = drawSets_[1] = VK_NULL_HANDLE; return false; }
    boundGeneration_ = 0;   // the static bindings of the new sets are written on the next ensurePipelines
    return true;
}

void State::drawIndirect(VkCommandBuffer cb, uint32_t par) const {
    // Both strips are one multi-draw: the two 16 B commands sit back to back at the head of the args buffer (vegetation_scan.comp; multiDrawIndirect is required).
    vkCmdDrawIndirect(cb, slot_[par].args.get(), 0, 2, 16);
}

bool State::prepareGrass(mc2vk::VulkanContext& ctx, VkCommandBuffer cb, uint32_t par, VkDescriptorSetLayout groundLayout, VkDescriptorSet ground,
                         std::span<const uint32_t> groundOffsets) {
    if (par >= kSlots || !grass()) return false;
    const auto S = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, UD = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    if (!grassTried_) {
        grassTried_ = true;
        const VkDevice dev = ctx.device();
        VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        if (mc2vk::create(grassEmptyDsl_, dev, [&](VkDescriptorSetLayout* o) { return vkCreateDescriptorSetLayout(dev, &lci, nullptr, o); })) {
            const VkDescriptorSetLayout more[3] = {grassEmptyDsl_.get(), grassEmptyDsl_.get(), groundLayout};
            const std::vector<mc2vk::ComputeBinding> bindings{{0, UD}, {1, S}, {2, S}, {3, S}, {4, S}, {5, S}, {6, S}};
            grassOk_ = grassPrep_.create(dev, vk_island_util::spvDir() + "grass_prep.comp.spv", bindings, "veg.grassPrep", true, more) &&
                       grassSets_.create(dev, grassPrep_, kSlots, "veg.grassSets");
        }
        if (!grassOk_) mc2::fmt::print_err("[VEG_GPU] ground grass pipeline unavailable\n");
    }
    if (!grassOk_) return false;
    Slot& s = slot_[par];
    const VkDescriptorSet set = grassSets_.set(par);
    if (grassBound_[par] != generation_) {   // this parity's slot wait has completed: its set is idle
        grassSets_.write(ctx.device(), par, 1, S, instances_.get());
        grassSets_.write(ctx.device(), par, 2, S, s.dense.get());
        grassSets_.write(ctx.device(), par, 3, S, s.args.get());
        grassSets_.write(ctx.device(), par, 4, S, s.grassList.get());
        grassSets_.write(ctx.device(), par, 5, S, s.grassData.get());
        grassSets_.write(ctx.device(), par, 6, S, s.grassDraws.get());
        grassBound_[par] = generation_;
        grassRing_[par] = VK_NULL_HANDLE;
    } else {   // the previous frame of this parity has retired: its class counts are readable
        uint32_t d[12] = {};
        s.grassStats.read(d, sizeof(d));
        static uint32_t reads = 0;
        if ((reads++ & 255u) == 2u) mc2::fmt::print_err("[GROUND_GRASS] tufts drawn near={:d} mid={:d} far={:d}\n", mc2::fmt::as_u32(d[1]), mc2::fmt::as_u32(d[5]), mc2::fmt::as_u32(d[9]));
    }
    if (grassRing_[par] != paramsRing_[par]) {
        mc2vk::writeDynamicBinding(ctx.device(), set, 0, UD, paramsRing_[par], sizeof(CullParams));
        grassRing_[par] = paramsRing_[par];
    }
    MC2_VK_GPU_SCOPE(gpuScope, cb, "VKIsl.VegetationPrep");
    const VkPipelineStageFlags cs = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    // Three draws: 24 x 4, 12 x 3 and 6 x 2 blades x points (2 vertices a point plus 2 joins); first vertex = class * 256.
    const uint32_t draws[12] = {24 * 10, 0, 0, 0, 12 * 8, 0, 256, 0, 6 * 6, 0, 512, 0};
    vkCmdUpdateBuffer(cb, s.grassDraws.get(), 0, sizeof(draws), draws);
    mc2vk::cmdBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, cs, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    const uint32_t dyn[1] = {paramsDynOffset_[par]};
    grassPrep_.bind(cb, set, dyn);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, grassPrep_.layout(), 3, 1, &ground, static_cast<uint32_t>(groundOffsets.size()), groundOffsets.data());
    vkCmdDispatch(cb, (std::min(instanceCount_, mc2::vegetation::kVisibleCapacity) + 63u) / 64u, 1, 1);
    mc2vk::cmdBarrier(cb, cs, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
    const VkBufferCopy counts{0, 0, 48};
    vkCmdCopyBuffer(cb, s.grassDraws.get(), s.grassStats.get(), 1, &counts);
    mc2vk::cmdBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    return true;
}

}  // namespace mc2veg


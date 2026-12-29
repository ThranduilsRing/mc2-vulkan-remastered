// vulkan_shadow_mech_casters.cpp -- see the header. Built with the Vulkan renderer.


#include <volk.h>

#include "vulkan_shadow_mech_casters.h"
#include "gos_mech_batcher.h"
#include "../../RenderCore/gpu_abi/GpuMechInstance.h"

#include "diagnostic_trace.h"
#include "mc2fmt.h"
#include "mc2_diag_verbose.h"
#include "vk_depth_caster_pipeline.h"
#include "vk_gpu_profile.h"   // VK-GPU-ZONES: MC2_VK_GPU_SCOPE
#include "vk_island_util.h"
#include "vk_rt_scene.h"
#include "vulkan_context.h"
#include "../../RenderCore/EngineView.h"

#include <tracy/Tracy.hpp>
#include <algorithm>
#include <cstring>
#include <string>
#include "../../mclib/battle_bench_sink.h"

namespace mc2vk {

namespace {

constexpr uint32_t kMechInstanceBytes = 64;
constexpr uint32_t kMechBoneBytes = 64;
constexpr uint64_t kMaxDrawCommands = 1u << 17;   // bounded like the static draw ring; excess uses direct draws

// A run that points outside the buffers it was staged with would make the GPU read past them; it is dropped with a log line instead.
bool runFits(const Mc2MechDrawRun& r, uint64_t indexCount, uint64_t vertexCount, uint32_t instanceCount) {
    if (r.indexCount == 0 || r.instanceCount == 0) return false;
    if (static_cast<uint64_t>(r.firstIndex) + r.indexCount > indexCount) return false;
    if (static_cast<uint64_t>(r.instanceBase) + r.instanceCount > instanceCount) return false;
    if (r.baseVertex < 0 || static_cast<uint64_t>(r.baseVertex) >= vertexCount) return false;
    return true;
}

}  // namespace

bool ShadowMechCasters::ensureBuffer(OwnedBuffer& buffer, VkDeviceSize& capacity, VkDeviceSize bytes, VkBufferUsageFlags usage, std::string_view name) {
    if (buffer && bytes <= capacity) return true;
    // The caller has retired every submit that read this buffer (the frame fence for a parity buffer; the geometry buffers retire on the open-frame ticket).
    const VkDeviceSize cap = bytes + bytes / 2 + 4096;
    OwnedBuffer fresh;
    if (!fresh.createHostWritable(allocator_, device_, cap, usage, name)) {
        mc2::fmt::print_err("[VK_SHADOW_MECH] buffer '{}' ({} bytes) could not be created.\n", name, mc2::fmt::as_u64(cap));
        return false;
    }
    buffer = std::move(fresh);
    capacity = cap;
    return true;
}

void ShadowMechCasters::writeDescriptors(uint32_t parity) {
    if (set_[parity] == VK_NULL_HANDLE || !instBuf_[parity] || !boneBuf_[parity]) return;
    const VkDescriptorBufferInfo uboInfo{frameUbo_, 0, uboRange_};
    const VkDescriptorBufferInfo instInfo{instBuf_[parity].get(), 0, VK_WHOLE_SIZE};
    const VkDescriptorBufferInfo boneInfo{boneBuf_[parity].get(), 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set_[parity];
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = (i == 0) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    w[0].pBufferInfo = &uboInfo;
    w[1].pBufferInfo = &instInfo;
    w[2].pBufferInfo = &boneInfo;
    vkUpdateDescriptorSets(device_, 3, w, 0, nullptr);
}

bool ShadowMechCasters::init(VkDevice device, VmaAllocator allocator, VkFormat depthFormat, VkBuffer frameUbo, VkDeviceSize uboRange, std::string_view spvDir) {
    device_ = device;
    allocator_ = allocator;
    frameUbo_ = frameUbo;
    uboRange_ = uboRange;
    vertexStride_ = mc2_mech_vertex_stride();
    const auto& context = getOrCreateEngineVulkanContext();
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(context.physicalDevice(), &properties);
    maxIndirectDraws_ = context.featureEnabled("multiDrawIndirect") && context.featureEnabled("drawIndirectFirstInstance")
        ? properties.limits.maxDrawIndirectCount : 0;

    const std::string dir(spvDir);
    vert_ = OwnedShaderModule(device_, vk_island_util::loadSpv(device_, dir + "shadow_mech.vert.spv", nullptr));
    if (!vert_) {
        mc2::fmt::print_err("[VK_SHADOW_MECH] shadow_mech SPIR-V missing under '{}'.\n", dir);
        return false;
    }

    VkDescriptorSetLayoutBinding b[3]{};
    b[0].binding = 0; b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; b[0].descriptorCount = 1; b[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    b[1].binding = 1; b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; b[1].descriptorCount = 1; b[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    b[2].binding = 2; b[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; b[2].descriptorCount = 1; b[2].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = 3;
    lci.pBindings = b;
    if (!create(dsl_, device_, [&](auto* h) { return vkCreateDescriptorSetLayout(device_, &lci, nullptr, h); })) { mc2::fmt::print_err("[VK_SHADOW_MECH] descriptor layout failed.\n"); return false; }

    VkDescriptorPoolSize sizes[2]{};
    sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; sizes[0].descriptorCount = kMaxFramesInFlight;
    sizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; sizes[1].descriptorCount = 2 * kMaxFramesInFlight;
    VkDescriptorPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pci.maxSets = kMaxFramesInFlight;
    pci.poolSizeCount = 2;
    pci.pPoolSizes = sizes;
    if (!create(pool_, device_, [&](auto* h) { return vkCreateDescriptorPool(device_, &pci, nullptr, h); })) { mc2::fmt::print_err("[VK_SHADOW_MECH] descriptor pool failed.\n"); return false; }
    const VkDescriptorSetLayout dslHandle = dsl_.get();
    VkDescriptorSetLayout setLayouts[kMaxFramesInFlight]; for (auto& layout : setLayouts) layout = dslHandle;
    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = pool_.get();
    dsai.descriptorSetCount = kMaxFramesInFlight;
    dsai.pSetLayouts = setLayouts;
    if (MC2_VK_ALLOC_SETS(device_, &dsai, set_) != VK_SUCCESS) {
        if (mc2_diag::tagRequested("VK_SHADOW_MECH")) mc2::fmt::print_err("[VK_SHADOW_MECH] descriptor set allocation failed.\n");
        return false;
    }

    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &dslHandle;
    if (!create(layout_, device_, [&](auto* h) { return vkCreatePipelineLayout(device_, &plci, nullptr, h); })) { mc2::fmt::print_err("[VK_SHADOW_MECH] pipeline layout failed.\n"); return false; }

    // The mech vertex: position at 0, the four bone indices at 24, their weights at 28 (the rest of the stride is not read here).
    VkVertexInputBindingDescription vib{};
    vib.binding = 0; vib.stride = mc2_mech_vertex_stride();   // the batcher owns the vertex layout
    vib.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription via[3]{};
    via[0].location = 0; via[0].binding = 0; via[0].format = VK_FORMAT_R32G32B32_SFLOAT; via[0].offset = 0;
    via[1].location = 3; via[1].binding = 0; via[1].format = VK_FORMAT_R8G8B8A8_UINT;    via[1].offset = 24;
    via[2].location = 4; via[2].binding = 0; via[2].format = VK_FORMAT_R8G8B8A8_UNORM;   via[2].offset = 28;
    if (!createDepthCasterPipeline(pipeline_, device_, depthFormat, layout_.get(), vert_.get(), VK_NULL_HANDLE, vib, via)) {
        mc2::fmt::print_err("[VK_SHADOW_MECH] pipeline creation failed.\n");
        return false;
    }
    nameObject(device_, pipeline_.get(), "shadow.mechPipe");
    // A failed pipeline build leaves the pre-skin off: the casters then blend bones inline as before.
    if (!skin_.init(device_, allocator_, spvDir) && mc2_diag::tagRequested("VK_SHADOW_MECH")) mc2::fmt::print_err("[VK_SHADOW_MECH] GPU pre-skin unavailable; casters blend bones inline.\n");
    // Size the indirect-command buffers for the largest request stage() can make, here at load: growing them mid-mission was a
    // 14-23 ms host-visible allocation on the render thread (m24, t=89-120 s, as the battle's mech count peaked).
    for (uint32_t p = 0; p < kMaxFramesInFlight; ++p)
        ensureBuffer(drawCmds_[p], drawCap_[p], static_cast<VkDeviceSize>(kMaxDrawCommands) * sizeof(VkDrawIndexedIndirectCommand), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, "shadow.mechDraws");
    inited_ = true;
    return true;
}

void ShadowMechCasters::stage(uint64_t epoch) {
    if (!inited_ || epoch == stagedEpoch_) return;
    stagedEpoch_ = epoch;
    runs_.clear();
    stagedInstances_ = 0;
    drawCursor_ = 0;
    skin_.cancel();

    Mc2MechShadowFeed feed{};
    if (!mc2_mech_island_get_shadow_feed(&feed)) return;
    if (feed.vertexStride != vertexStride_ || feed.vboBytes % vertexStride_ != 0 || feed.iboBytes % sizeof(uint32_t) != 0) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            mc2::fmt::print_err("[VK_SHADOW_MECH] mech geometry refused: stride {} (want {}), {} vertex bytes, {} index bytes.\n", feed.vertexStride, vertexStride_,
                                mc2::fmt::as_u64(feed.vboBytes), mc2::fmt::as_u64(feed.iboBytes));
        }
        return;
    }

    // Bind the mech island's device-local buffers (one copy, two consumers). The handles are re-read every stage: the island recreates
    // them (after a device idle) on a map change or normals rebuild, and this runs before this frame's record.
    {
        uint64_t vb = 0, ib = 0;
        uint32_t gen = 0;
        if (!mc2_vk_mech_island_shared_geometry(&vb, &ib, &gen)) {
            geomUploaded_ = false;
            return;
        }
        vertexBuf_ = reinterpret_cast<VkBuffer>(vb);
        indexBuf_ = reinterpret_cast<VkBuffer>(ib);
        if (!geomUploaded_ || gen != geomGen_) {
            geomGen_ = gen;
            geomUploaded_ = true;
            iboIndexCount_ = feed.iboBytes / sizeof(uint32_t);
            if (mc2_diag::tagRequested("VK_SHADOW_MECH")) mc2::fmt::print_err("[VK_SHADOW_MECH] mech casters share the island geometry: {} vertices, {} indices (generation {}).\n", mc2::fmt::as_u64(feed.vboBytes / vertexStride_),
                                mc2::fmt::as_u64(iboIndexCount_), geomGen_);
        }
        // Read every stage like the handles: a window resize recreates the island's buffers under the same generation.
        // mech.ibo carries SHADER_DEVICE_ADDRESS only when rt().accel (vulkan_mech_island.cpp); asking for the address of a buffer without the
        // bit is VUID-VkBufferDeviceAddressInfo-buffer-02601 on every non-RT GPU. The address is only used by the RT sun mover path (0 disables it).
        indexAddress_ = 0;
        if (getOrCreateEngineVulkanContext().rt().accel) {
            VkBufferDeviceAddressInfo address{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
            address.buffer = indexBuf_;
            indexAddress_ = vkGetBufferDeviceAddress(device_, &address);
        }
    }

    const uint32_t parity = static_cast<uint32_t>(epoch % kMaxFramesInFlight);
    const VkDeviceSize instBytes = static_cast<VkDeviceSize>(feed.instanceCount) * kMechInstanceBytes;
    const VkDeviceSize boneBytes = static_cast<VkDeviceSize>(feed.boneCount) * kMechBoneBytes;
    const VkBuffer oldInst = instBuf_[parity].get(), oldBone = boneBuf_[parity].get();
    {
        ZoneScopedN("MechStage.Ensure");
        const bool sized = ensureBuffer(instBuf_[parity], instCap_[parity], instBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "shadow.mechInst") &&
                           ensureBuffer(boneBuf_[parity], boneCap_[parity], boneBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "shadow.mechBone");
        // A buffer replaced before the other failed to grow still needs its descriptors on the next stage of this parity.
        if (instBuf_[parity].get() != oldInst || boneBuf_[parity].get() != oldBone) descDirty_[parity] = true;
        if (!sized) return;
        if (descDirty_[parity]) { writeDescriptors(parity); descDirty_[parity] = false; }
    }
    { ZoneScopedN("MechStage.BoneUpload"); if (!boneBuf_[parity].upload(feed.bones64, boneBytes)) return; }

    const uint64_t vertexCount = feed.vboBytes / vertexStride_;
    uint32_t dropped = 0;
    runs_.reserve(feed.runCount);
    for (uint32_t k = 0; k < feed.runCount; ++k) {
        if (runFits(feed.runs[k], iboIndexCount_, vertexCount, feed.instanceCount)) {
            runs_.push_back(feed.runs[k]);
            stagedInstances_ += feed.runs[k].instanceCount;
        } else {
            ++dropped;
        }
    }
    if (dropped != 0) {
        static bool logged = false;
        if (!logged) { logged = true; mc2::fmt::print_err("[VK_SHADOW_MECH] {} of {} mech runs point outside the staged buffers and are not drawn.\n", dropped, feed.runCount); }
    }

    // Pre-skin the staged instances once for every caster pass of this epoch; the flags go into the uploaded copy only.
    skinInstances_.assign(static_cast<const uint8_t*>(feed.instances64), static_cast<const uint8_t*>(feed.instances64) + instBytes);
    if (mc2vk::rt::scene::sunMoversDemanded()) skin_.setRayInput(true);   // the pre-skin feeds the mover BLASes
    moverKeys_.assign(feed.instanceCount, 0);
    if (feed.motionKeys) std::copy_n(feed.motionKeys, feed.instanceCount, moverKeys_.begin());
    moverAnchors_.assign(static_cast<size_t>(feed.instanceCount) * 3, 0.0f);
    for (uint32_t i = 0; i < feed.instanceCount; ++i)
        mc2vk::rt::scene::moverAnchor(feed.instances64, feed.bones64, feed.instanceCount, feed.boneCount, i, moverAnchors_.data() + static_cast<size_t>(i) * 3);
    poseIds_.assign(feed.instanceCount, 0);
    if (mc2vk::rt::scene::sunMoversDemanded())
        for (uint32_t i = 0; i < feed.instanceCount; ++i) poseIds_[i] = mc2vk::rt::scene::moverPoseId(feed.instances64, feed.bones64, feed.instanceCount, feed.boneCount, i);
    runBoxes_.assign(runs_.size(), {});   // the sun mask's bounds (mover_sun_mask.h)
    if (mc2vk::rt::scene::sunMoversDemanded())
        for (size_t r = 0; r < runs_.size(); ++r) {
            const Mc2MechDrawRun& run = runs_[r];
            const auto& bones = runBones_.get(feed.vboCpu, vertexCount, feed.geomGen, run.baseVertex, run.vertexCount);
            runBoxes_[r].resize(run.instanceCount);
            for (uint32_t k = 0; k < run.instanceCount; ++k) {
                const uint32_t i = run.instanceBase + k;
                if (i >= moverKeys_.size() || moverKeys_[i] == 0) continue;
                const uint32_t base = static_cast<const GpuMechInstance*>(feed.instances64)[i].baseBoneOffset;
                if (!mc2vk::rt::scene::runBoxes(bones, static_cast<const float*>(feed.bones64), feed.boneCount, base, runBoxes_[r][k])) runBoxes_[r][k].clear();
            }
        }
    skinParity_ = parity;
    skinVboBytes_ = feed.vboBytes;
    { ZoneScopedN("MechStage.SkinPlan"); skin_.plan(parity, runs_, std::span<const uint8_t>(static_cast<const uint8_t*>(feed.instances64), static_cast<size_t>(feed.instanceCount) * 64), skinInstances_, vertexCount); }
    { ZoneScopedN("MechStage.InstUpload"); if (!instBuf_[parity].upload(skinInstances_.data(), instBytes)) { skin_.cancel(); runs_.clear(); stagedInstances_ = 0; } }
    // At most one command per staged instance per map. Reserve for the island's
    // 40 UBO slices, bounded like the static draw ring; excess uses direct draws.
    const VkDeviceSize commands = (std::min<uint64_t>)(kMaxDrawCommands, static_cast<uint64_t>(stagedInstances_) * 40);
    if (commands) { ZoneScopedN("MechStage.DrawCmds"); ensureBuffer(drawCmds_[parity], drawCap_[parity], commands * sizeof(VkDrawIndexedIndirectCommand),
                               VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, "shadow.mechDraws"); }
}

void ShadowMechCasters::recordSkin(VkCommandBuffer cb) {
    if (!skin_.active() || !hasCasters() || !geomUploaded_) return;
    MC2_VK_GPU_SCOPE(skinScope, cb, "VKIsl.Shadow.Skin");
    if (mc2DiagVerbose()) {
        static uint32_t counted = 0;
        if (counted++ % 120 == 0)
            mc2::fmt::print_err("[MECH_SKIN_COUNT] shadow runs {} staged {} skinned {} jobs {} vertices {} maxJob {} dispatches 1 barriers 1.\n", runs_.size(), stagedInstances_, skin_.plannedInstances(),
                                skin_.jobCount(), mc2::fmt::as_u64(skin_.skinnedVertices()), skin_.maxJobVertices());
    }
    skin_.record(cb, vertexBuf_, skinVboBytes_, boneBuf_[skinParity_].get(), VK_WHOLE_SIZE, 0);
}

bool ShadowMechCasters::moversPlanned() const {
    static thread_local std::vector<mc2vk::rt::scene::MoverGeometry> scratch;
    scratch.clear();
    collectMovers(scratch);
    return !scratch.empty();
}

void ShadowMechCasters::runsOutsideTlas(std::vector<uint8_t>& mask) const {
    mask.assign(runs_.size(), 0);
    const bool traced = mc2vk::rt::scene::sunMoversDemanded() && skin_.active() && geomUploaded_ && indexAddress_ != 0 && skin_.skinnedAddress() != 0;
    for (uint32_t r = 0; r < runs_.size(); ++r) {
        const Mc2MechDrawRun& run = runs_[r];
        for (uint32_t k = 0; k < run.instanceCount && !mask[r]; ++k) {
            const uint32_t i = run.instanceBase + k;
            mask[r] = !traced || run.vertexCount == 0 || run.indexCount < 3 || i >= moverKeys_.size() || moverKeys_[i] == 0 || !skin_.region(r, k);
        }
    }
}

void ShadowMechCasters::collectMovers(std::vector<mc2vk::rt::scene::MoverGeometry>& geos) const {
    namespace scene = mc2vk::rt::scene;
    if (!scene::sunMoversDemanded() || !skin_.active() || !hasCasters() || !geomUploaded_ || indexAddress_ == 0) return;
    // Scene debug view: hidden mechs cast no ray-traced sun shadow.
    if (!RenderCore::sceneCategoryVisible(RenderCore::kSceneMechs)) return;
    const VkDeviceAddress skinned = skin_.skinnedAddress();
    if (skinned == 0) return;
    for (uint32_t r = 0; r < runs_.size(); ++r) {
        const Mc2MechDrawRun& run = runs_[r];
        if (run.vertexCount == 0 || run.indexCount < 3) continue;
        for (uint32_t k = 0; k < run.instanceCount; ++k) {
            const uint32_t i = run.instanceBase + k;
            const std::optional<uint32_t> region = skin_.region(r, k);
            if (i >= moverKeys_.size() || moverKeys_[i] == 0 || !region) continue;
            scene::MoverGeometry g;
            g.key = moverKeys_[i];
            uint32_t renderFlags;
            std::memcpy(&renderFlags, skinInstances_.data() + i * kMechInstanceBytes + offsetof(GpuMechInstance, renderFlags), sizeof(renderFlags));
            g.vehicle = (renderFlags & kMechRenderFlagLegacyVehicle) != 0;
            g.vertices = skinned + static_cast<uint64_t>(*region) * MechSkinPass::kVertexStride;
            g.vertexStride = MechSkinPass::kVertexStride;
            g.vertexCount = run.vertexCount;
            g.indices = indexAddress_ + static_cast<uint64_t>(run.firstIndex) * 4u;
            g.triangleCount = run.indexCount / 3;
            if (r < runBoxes_.size() && k < runBoxes_[r].size()) g.boxes = runBoxes_[r][k];
            std::memcpy(g.anchor, moverAnchors_.data() + static_cast<size_t>(i) * 3, sizeof(g.anchor));
            g.pose = i < poseIds_.size() ? mc2vk::rt::scene::moverPoseRun(poseIds_[i], static_cast<uint32_t>(run.baseVertex), run.vertexCount, run.firstIndex, run.indexCount, geomGen_) : 0;
            geos.push_back(g);
        }
    }
}

void ShadowMechCasters::recordMovers(VkCommandBuffer cb, std::span<const GpuStaticPropInstance> liveProps) {
    namespace scene = mc2vk::rt::scene;
    static thread_local std::vector<scene::LiveProp> live;
    live.clear();
    if (scene::sunMoversDemanded() && RenderCore::sceneCategoryVisible(RenderCore::kSceneProps))
        for (const GpuStaticPropInstance& p : liveProps) {
            scene::LiveProp l;
            l.typeId = p.typeID; l.flags = p.flags;
            std::memcpy(l.model, p.modelMatrix, sizeof(l.model));
            live.push_back(l);
        }
    std::vector<scene::MoverGeometry> geos;
    collectMovers(geos);   // one pass: it is also the "movers planned" answer
    scene::recordMovers(cb, getOrCreateEngineVulkanContext().frameContext().slot, geos, std::span<const scene::LiveProp>(live));
}

uint32_t ShadowMechCasters::record(VkCommandBuffer cb, uint32_t parity, uint32_t uboOffset, const uint8_t* runMask, bool localLight, bool* pipelineBound) {
    if (!hasCasters() || !geomUploaded_ || !pipeline_) return 0;
    if (runMask) {
        bool any = false;
        for (size_t k = 0; k < runs_.size() && !any; ++k) any = runMask[k] != 0;
        if (!any) return 0;
    }
    if (!pipelineBound || !*pipelineBound) {
        mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_.get());
        if (pipelineBound) *pipelineBound = true;
    }
    const VkDescriptorSet set = set_[parity % kMaxFramesInFlight];
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_.get(), 0, 1, &set, 1, &uboOffset);
    const VkBuffer vertexBuf = vertexBuf_;
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cb, 0, 1, &vertexBuf, &offset);
    vkCmdBindIndexBuffer(cb, indexBuf_, 0, VK_INDEX_TYPE_UINT32);
    VkBuffer boundVertex = vertexBuf;
    static thread_local std::vector<VkDrawIndexedIndirectCommand> commands[2];
    commands[0].clear(); commands[1].clear();
    VkBuffer buffers[2] = {vertexBuf, VK_NULL_HANDLE};
    for (size_t k = 0; k < runs_.size(); ++k) {
        if (runMask && !runMask[k]) continue;
        const Mc2MechDrawRun& r = runs_[k];
        skin_.drawRun(cb, static_cast<uint32_t>(k), r, vertexBuf, boundVertex, [&](uint32_t n, uint32_t first, int32_t baseVertex) {
            const uint32_t group = boundVertex == vertexBuf ? 0u : 1u;
            buffers[group] = boundVertex;
            commands[group].push_back({r.indexCount, n, r.firstIndex, baseVertex, first});
        });
    }
    uint32_t drawn = 0;
    for (uint32_t group = 0; group < 2; ++group) {
        const auto& cmds = commands[group];
        if (cmds.empty()) continue;
        mc2::battlebench::add(mc2::battlebench::ShadowMoverRecords, cmds.size());
        if (localLight) mc2::battlebench::add(mc2::battlebench::ShadowLocalMoverRecords, cmds.size());
        vkCmdBindVertexBuffers(cb, 0, 1, &buffers[group], &offset);
        const VkDeviceSize bytes = cmds.size() * sizeof(VkDrawIndexedIndirectCommand);
        const uint32_t slot = parity % kMaxFramesInFlight;
        if (maxIndirectDraws_ && drawCmds_[slot] && drawCursor_ + bytes <= drawCap_[slot] &&
            drawCmds_[slot].upload(cmds.data(), bytes, drawCursor_)) {
            for (uint32_t first = 0; first < cmds.size();) {
                const uint32_t count = (std::min)(maxIndirectDraws_, static_cast<uint32_t>(cmds.size()) - first);
                vkCmdDrawIndexedIndirect(cb, drawCmds_[slot].get(), drawCursor_ + first * sizeof(VkDrawIndexedIndirectCommand), count, sizeof(VkDrawIndexedIndirectCommand));
                first += count;
                ++drawn;
            }
            drawCursor_ += bytes;
        } else {
            // Allocation/upload failure or an unusually large mod: preserve all casters.
            for (const auto& d : cmds) {
                vkCmdDrawIndexed(cb, d.indexCount, d.instanceCount, d.firstIndex, d.vertexOffset, d.firstInstance);
                ++drawn;
            }
        }
    }
    mc2::battlebench::add(mc2::battlebench::DrawShadow, drawn);
    mc2::battlebench::add(mc2::battlebench::DrawShadowMover, drawn);
    if (localLight) mc2::battlebench::add(mc2::battlebench::DrawShadowLocal, drawn);
    return drawn;
}

}  // namespace mc2vk


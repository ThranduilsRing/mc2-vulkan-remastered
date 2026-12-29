// vulkan_mech_skin.h -- the once-per-frame GPU pre-skin of the mech vertex stream (compute), shared by the colour/depth island and the shadow casters.
//
// WHAT: reads the bind-pose mech VBO (copy-once, device-local) and a bone palette, and writes one skinned region per mech instance (an instance is one node
// of one actor) into a per-frame-slot device-local buffer that keeps the 48 B GpuMechVertex layout. The consumers (depth, colour, shadow) bind that buffer
// instead of the VBO for a flagged instance and skip their per-vertex bone blend, so a mech node is skinned once per frame instead of once per pass.
// WHY: each pass blended four bone matrices per vertex; the depth pre-pass, the colour pass and every shadow cascade repeated the same maths.
//
// HOW: `plan` flags the skinnable instances (renderFlags bit 7, in the caller's mutable copy of the instance records only), assigns each a region and writes
// the job list; `record` dispatches the compute and the barrier; `drawRun` emits the draws of one run (a flagged instance is its own draw, reading its region
// through baseVertex; unflagged neighbours stay one instanced draw on the bind-pose VBO). An instance whose run has no known node vertex range
// (Mc2MechDrawRun::vertexCount 0: dedupe skipped, a foreign range), or that would overflow the buffer cap, stays unflagged and is drawn exactly as before,
// so rigid meshes, vehicles and mod mechs never get worse. Each frame slot owns its buffers: no frame in flight is overwritten.
#ifndef MC2_VULKAN_MECH_SKIN_H
#define MC2_VULKAN_MECH_SKIN_H


#include <volk.h>

#include "vk_compute_pipeline.h"
#include "vk_desc_write_cache.h"
#include "vk_frame_ring.h"
#include "vk_mech_skin_chunks.h"
#include "vk_owned.h"
#include "vulkan_mech_island.h"   // Mc2MechDrawRun

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mc2vk {

// The draw loop of one run, over the plan's per-instance regions (dst = first skinned vertex per instance, -1 = bind-pose VBO; null = nothing skinned).
template <class CountFn>
inline uint32_t skinDrawRun(VkCommandBuffer cb, const int32_t* dst, VkBuffer skinned, const Mc2MechDrawRun& run, VkBuffer bindPoseVbo, VkBuffer& boundVertexBuffer, CountFn&& issue) {
    uint32_t draws = 0;
    uint32_t k = 0;
    while (k < run.instanceCount) {
        const bool isSkinned = dst && dst[k] >= 0;
        uint32_t n = 1;
        if (!isSkinned) while (k + n < run.instanceCount && dst && dst[k + n] < 0) ++n;
        if (!isSkinned && !dst) n = run.instanceCount - k;
        const VkBuffer want = isSkinned ? skinned : bindPoseVbo;
        if (want != boundVertexBuffer) {
            const VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(cb, 0, 1, &want, &zero);
            boundVertexBuffer = want;
        }
        issue(n, run.instanceBase + k, isSkinned ? dst[k] : run.baseVertex);
        ++draws;
        k += n;
    }
    return draws;
}

class MechSkinPass {
public:
    // Builds the compute pipeline from `<spvDir>mech_skin.comp.spv` and one descriptor set per frame slot. False (logged) leaves the pass unusable; every
    // plan() is then a no-op and the consumers blend bones as before.
    bool init(VkDevice device, VmaAllocator allocator, std::string_view spvDir);
    bool ready() const noexcept { return static_cast<bool>(pipe_) && sets_.set(0) != VK_NULL_HANDLE; }

    // Plans the frame of `slot` (the caller has retired the slot's previous submit). `srcInstances` is the CPU copy of the 64 B instance records and `instances` the
    // destination copy (maybe write-combined: only flag words are written); flagged ones get kMechRenderFlagPreskinned there. `vboVertices` is the vertex count of the bind-pose VBO. Afterwards active() says whether record() has work.
    void plan(uint32_t slot, std::span<const Mc2MechDrawRun> runs, std::span<const uint8_t> srcInstances, std::span<uint8_t> instances, uint64_t vboVertices);
    bool active() const noexcept { return active_; }
    void cancel() noexcept { active_ = false; pullFrame_ = false; }   // a frame that stops before plan() must not draw last frame regions

    // SHADERIZE-03 (gate MC2_MECH_VERTEX_PULL, default off): the island's depth and colour passes read a PRESKINNED instance's region in the vertex
    // shader (set 3 of shaders/vulkan/include/mech_vertex_pull_vk.slang: skinned words, an R16G16_SNORM texel view of them, and a per-instance-record
    // vertex delta) while the bind-pose VBO stays bound, so a run is ONE instanced draw however many of its instances are skinned. Call once after
    // init(), before the first plan(). False (logged) leaves pulling off: every consumer draws exactly as without the gate.
    bool enableVertexPull(VkPhysicalDevice phys);
    VkDescriptorSetLayout pullLayout() const noexcept { return pull_ ? pullDsl_.get() : VK_NULL_HANDLE; }

    // Records the dispatch and the compute -> vertex-input barrier into `cb` (outside any render pass). `bones` is the palette buffer with `boneRange` valid
    // from every dynamic offset and `boneOffset` the byte offset of this frame's palette.
    void record(VkCommandBuffer cb, VkBuffer srcVbo, VkDeviceSize srcBytes, VkBuffer bones, VkDeviceSize boneRange, uint32_t boneOffset);

    // Emits the draws of run `r` (the index into the list given to plan). `draw(instanceCount, firstInstance, baseVertex)` is called once per draw, after
    // the right vertex buffer is bound; `boundVertexBuffer` tracks what is bound so consecutive draws rebind only on a change.
    template <class CountFn>
    uint32_t drawRun(VkCommandBuffer cb, uint32_t r, const Mc2MechDrawRun& run, VkBuffer bindPoseVbo, VkBuffer& boundVertexBuffer, CountFn&& issue) const {
        const int32_t* dst = active_ && r + 1 < runOff_.size() ? dst_.data() + runOff_[r] : nullptr;
        return skinDrawRun(cb, dst, skinned_[slot_].get(), run, bindPoseVbo, boundVertexBuffer, std::forward<CountFn>(issue));
    }

    // A recorded island (VulkanContext::submitRecorded) records on a worker after the frame's plan() was replaced: this is the frame's plan copied out on main
    // together with the pass handles, so the worker touches nothing of the MechSkinPass. writeDescriptors() is the main-thread half of record().
    struct Frozen {
        const ComputePipeline* pipe = nullptr;   // immutable after init
        VkDescriptorSet set = VK_NULL_HANDLE;
        bool active = false;
        uint32_t maxCount = 0, jobCount = 0;
        VkBuffer skinned = VK_NULL_HANDLE;
        bool pull = false;                          // this frame's delta table and set 3 are written (enableVertexPull + a consistent plan)
        VkDescriptorSet pullSet = VK_NULL_HANDLE;   // set 3 of the pull pipelines
        std::vector<uint32_t> runOff;
        std::vector<int32_t> dst;
        void recordDispatch(VkCommandBuffer cb, uint32_t boneOffset) const;
        // The pull draw of one run: bind-pose VBO stays bound, baseVertex = the run's node range, one instanced draw. The pull VS swaps in each
        // PRESKINNED instance's region through uSkinDelta[instance]; an unflagged neighbour blends its bones on the bind-pose stream as before.
        template <class CountFn>
        uint32_t drawRunPulled(const Mc2MechDrawRun& run, CountFn&& issue) const {
            issue(run.instanceCount, run.instanceBase, run.baseVertex);
            return 1;
        }
        template <class CountFn>
        uint32_t drawRun(VkCommandBuffer cb, uint32_t r, const Mc2MechDrawRun& run, VkBuffer bindPoseVbo, VkBuffer& boundVertexBuffer, CountFn&& issue) const {
            const int32_t* d = active && r + 1 < runOff.size() ? dst.data() + runOff[r] : nullptr;
            return skinDrawRun(cb, d, skinned, run, bindPoseVbo, boundVertexBuffer, std::forward<CountFn>(issue));
        }
    };
    void writeDescriptors(VkBuffer srcVbo, VkDeviceSize srcBytes, VkBuffer bones, VkDeviceSize boneRange);
    Frozen freeze() const;

    uint32_t plannedInstances() const noexcept { return plannedInstances_; }
    uint32_t jobCount() const noexcept { return active_ ? jobCount_ : 0; }
    uint32_t maxJobVertices() const noexcept { return maxCount_; }
    uint64_t skinnedVertices() const noexcept { return active_ ? vertices_ : 0; }

    // RT movers: the skinned buffers also carry SHADER_DEVICE_ADDRESS | ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY so a mover BLAS builds straight from
    // the skin output (no readback). Set once after init, before the first plan(); buffers created earlier are recreated on the next plan of their slot.
    void setRayInput(bool on) noexcept;
    static constexpr uint32_t kVertexStride = 40;   // GpuMechVertex; position R32G32B32_SFLOAT at offset 0
    // First skinned vertex of instance `k` of run `r` this frame; empty when it draws from the bind-pose VBO (or nothing is active).
    std::optional<uint32_t> region(uint32_t r, uint32_t k) const noexcept {
        if (!active_ || r + 1 >= runOff_.size() || k >= runOff_[r + 1] - runOff_[r]) return std::nullopt;
        const int32_t first = dst_[runOff_[r] + k];
        if (first < 0) return std::nullopt;
        return static_cast<uint32_t>(first);
    }
    // Device address of this frame's skinned buffer (0 without setRayInput or when nothing is active).
    VkDeviceAddress skinnedAddress() const noexcept { return active_ ? skinned_[slot_].deviceAddress() : 0; }
    uint32_t slot() const noexcept { return slot_; }

private:
    using Job = MechSkinJob;   // vk_mech_skin_chunks.h

    bool ensure(uint32_t slot, uint64_t vertices, uint64_t jobs);
    bool planPull(uint32_t slot, std::span<const Mc2MechDrawRun> runs, uint32_t instanceCount);

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    uint32_t slot_ = 0;
    bool active_ = false;
    uint32_t plannedInstances_ = 0;
    uint32_t maxCount_ = 0;
    uint32_t jobCount_ = 0;
    uint64_t vertices_ = 0;
    VkBufferUsageFlags extraUsage_ = 0;             // setRayInput
    bool usageStale_[kMaxFramesInFlight] = {};      // the slot's skinned buffer predates extraUsage_

    std::vector<Job> jobs_;
    std::vector<Job> chunkedJobs_;     // scratch for the chunking pass (swapped with jobs_)
    std::vector<uint32_t> runOff_;     // per run: offset of its instances in dst_ (size runCount + 1)
    std::vector<int32_t> dst_;         // per run instance: first vertex of its skinned region, -1 = drawn from the bind-pose VBO
    std::vector<uint8_t> bad_, used_;
    std::unordered_map<uint64_t, uint32_t> region_;

    uint64_t vertexCap_[kMaxFramesInFlight] = {}, jobCap_[kMaxFramesInFlight] = {};
    OwnedBuffer skinned_[kMaxFramesInFlight], jobBuf_[kMaxFramesInFlight];
    ComputePipeline pipe_;
    ComputeSets sets_;
    DescWriteStamp stamps_[kMaxFramesInFlight][4];  // per slot, per binding 0..3: skip a write whose buffer/range the set already holds

    // SHADERIZE-03 vertex pull (enableVertexPull). Per slot like the skinned buffer: written only after the slot's previous submit retired.
    bool pull_ = false;
    VkBufferUsageFlags pullUsage_ = 0;  // UNIFORM_TEXEL_BUFFER on the skinned buffers (kept apart from extraUsage_, which setRayInput overwrites)
    bool pullFrame_ = false;
    std::vector<int32_t> delta_;       // per instance record: skinned vertex - bind-pose vertex (0 for an unflagged record; the VS ignores it)
    std::vector<uint8_t> deltaSet_;
    uint64_t deltaCap_[kMaxFramesInFlight] = {};
    OwnedBuffer deltaBuf_[kMaxFramesInFlight];
    OwnedBufferView snormView_[kMaxFramesInFlight];  // R16G16_SNORM over skinned_[slot]; reset whenever ensure() replaces that buffer
    VkBuffer pullHeld_[kMaxFramesInFlight][2] = {};  // the skinned / delta buffers set 3 of the slot holds (skip unchanged writes)
    OwnedDescriptorSetLayout pullDsl_;
    OwnedDescriptorPool pullPool_;
    VkDescriptorSet pullSets_[kMaxFramesInFlight] = {};
};

}  // namespace mc2vk

#endif  // MC2_VULKAN_MECH_SKIN_H

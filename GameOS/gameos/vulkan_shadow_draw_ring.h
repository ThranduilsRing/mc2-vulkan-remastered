// vulkan_shadow_draw_ring.h -- the static-prop shadow casters' draws as device-address records plus one indirect multi-draw per pipeline, instead of one
// vkCmdDrawIndexed per (run, packet).
//
// WHAT: a caller lists its draws (a packet's index range, an instance range, and for an alpha-tested packet its layer and UV scale). `record` writes the draw
// commands and the per-draw alpha rows into a host-visible ring, then issues one vkCmdDrawIndexedIndirect for the opaque draws and one for the alpha draws.
// The alpha rows are read through buffer device address (the push block carries the row array's address, the shader indexes it by packetBase + gl_DrawID).
// WHY: the draw order of a depth-only pass is irrelevant, so the opaque and alpha draws split into two multi-draws; the old loop switched pipeline and pushed
// constants per packet.
// Frame safety: the ring holds one slice per frame parity; the caller `begin`s the parity after that frame's fence has retired its previous use.
// Capacity: a slice is a list of fixed-size chunks that grows when a frame's passes list more draws than one chunk holds (no caster is dropped), and one
// multi-draw never exceeds the guaranteed maxDrawIndirectCount (a longer list goes out as several pieces).
#ifndef MC2_VK_SHADOW_DRAW_RING_H
#define MC2_VK_SHADOW_DRAW_RING_H


#include <volk.h>
#include <vk_mem_alloc.h>

#include "shadow_draw_plan.h"
#include "vk_owned.h"
#include "vk_frame_ring.h"
#include "vk_render_infra.h"
#include "../../mclib/battle_bench_sink.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace mc2vk {

// One caster draw: `pkt` of the shared index buffer, `instCount` instances from `firstInstance`; alpha draws carry the layer and UV scale of the packet.
struct ShadowDraw {
    uint32_t indexCount, firstIndex, baseVertex;
    uint32_t firstInstance, instCount;
    int32_t  layer;          // < 0: opaque
    float    scaleX, scaleY;
};

// Matches the shader row (shadow_prop_alpha.frag AlphaRow, 16 B std430).
struct ShadowAlphaRow { float uvScale[2]; int32_t layer; int32_t pad; };
// Matches the push block (vertex and fragment stages): the row array's device address and the first row of this multi-draw.
struct ShadowDrawPush { VkDeviceAddress rows; uint32_t packetBase; uint32_t pad; };
static_assert(sizeof(ShadowAlphaRow) == 16 && sizeof(ShadowDrawPush) == 16, "shadow draw records match the shader blocks");

class ShadowDrawRing {
public:
    // `capDraws` draws per chunk (commands and rows share indices).
    bool init(VmaAllocator allocator, VkDevice device, uint32_t capDraws) {
        reset();
        allocator_ = allocator; device_ = device;
        cap_ = (std::max)(capDraws, 256u);
        for (uint32_t p = 0; p < kMaxFramesInFlight; ++p)
            if (!addChunk(p)) { reset(); return false; }
        return true;
    }
    void reset() { for (auto& s : slice_) s = {}; cap_ = 0; allocator_ = nullptr; device_ = VK_NULL_HANDLE; }
    bool ready() const { return cap_ != 0; }
    // Starts the parity's slice over (its previous frame has retired); the chunks stay allocated for reuse.
    void begin(uint32_t parity) { parity_ = parity % kMaxFramesInFlight; slice_[parity_].chunk = 0; slice_[parity_].cursor = 0; }
    // Draws record() could not place (a chunk allocation or upload failed), summed over the ring's life. Zero in normal running.
    uint64_t droppedDraws() const { return dropped_; }

    // Records `draws` with the layout's set 0 (and the vertex/index buffers) already bound. Opaque draws use `opaque`, alpha draws `alpha` with `alphaSet` at
    // set 1. Returns the multi-draw calls issued. The caller has bound `opaque` before the call (every caller does, so the ring no longer re-binds it: a redundant bind per call); the pipeline left bound is `alpha` when the call issued alpha draws, else `opaque`.
    // A list that overflows the chunk or the indirect count goes out as several pieces, each its own opaque and alpha multi-draw.
    uint32_t record(VkCommandBuffer cb, VkPipelineLayout layout, VkPipeline opaque, VkPipeline alpha, VkDescriptorSet alphaSet, std::span<const ShadowDraw> draws) {
        if (draws.empty() || !ready()) return 0;
        Slice& sl = slice_[parity_];
        const auto pieces = planDrawPieces(draws.size(), cap_, kMinMaxDrawIndirectCount, sl.chunk, sl.cursor);
        uint32_t calls = 0;
        size_t done = 0;
        bool alphaBound = false;
        for (const DrawPiece& pc : pieces) {
            while (pc.chunk >= sl.chunks.size()) if (!addChunk(parity_)) { dropped_ += draws.size() - done; return calls; }
            Chunk& ch = sl.chunks[pc.chunk];
            const std::span<const ShadowDraw> part = draws.subspan(done, pc.count);
            cmds_.clear(); rows_s_.clear();
            for (const ShadowDraw& d : part)
                if (d.layer < 0) cmds_.push_back({d.indexCount, d.instCount, d.firstIndex, static_cast<int32_t>(d.baseVertex), d.firstInstance});
            const uint32_t nOpaque = static_cast<uint32_t>(cmds_.size());
            for (const ShadowDraw& d : part)
                if (d.layer >= 0) {
                    cmds_.push_back({d.indexCount, d.instCount, d.firstIndex, static_cast<int32_t>(d.baseVertex), d.firstInstance});
                    rows_s_.push_back({{d.scaleX, d.scaleY}, d.layer, 0});
                }
            const uint32_t nAlpha = pc.count - nOpaque;
            const uint32_t base = pc.first;
            if (!ch.cmd.upload(cmds_.data(), static_cast<VkDeviceSize>(pc.count) * sizeof(VkDrawIndexedIndirectCommand), static_cast<VkDeviceSize>(base) * sizeof(VkDrawIndexedIndirectCommand)) ||
                (nAlpha && !ch.rows.upload(rows_s_.data(), static_cast<VkDeviceSize>(nAlpha) * sizeof(ShadowAlphaRow), static_cast<VkDeviceSize>(base + nOpaque) * sizeof(ShadowAlphaRow)))) {
                dropped_ += draws.size() - done;
                return calls;
            }
            done += pc.count;
            const VkBuffer buf = ch.cmd.get();
            if (nOpaque) {
                if (alphaBound) { infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, opaque); alphaBound = false; }   // an earlier piece left the alpha pipeline bound
                // shadow_prop.vert.slang reads pc.packetBase in both pipelines (VUID-vkCmdDrawIndexedIndirect-None-08601 without a push); the opaque frag ignores v_row.
                const ShadowDrawPush push{ch.rows.deviceAddress(), base, 0};
                vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
                mc2::battlebench::add(mc2::battlebench::DrawShadow);
                vkCmdDrawIndexedIndirect(cb, buf, static_cast<VkDeviceSize>(base) * sizeof(VkDrawIndexedIndirectCommand), nOpaque, sizeof(VkDrawIndexedIndirectCommand));
                ++calls;
            }
            if (nAlpha) {
                infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, alpha);
                alphaBound = true;
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &alphaSet, 0, nullptr);
                const ShadowDrawPush push{ch.rows.deviceAddress(), base + nOpaque, 0};
                vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
                mc2::battlebench::add(mc2::battlebench::DrawShadow);
                vkCmdDrawIndexedIndirect(cb, buf, static_cast<VkDeviceSize>(base + nOpaque) * sizeof(VkDrawIndexedIndirectCommand), nAlpha, sizeof(VkDrawIndexedIndirectCommand));
                ++calls;
            }
        }
        return calls;
    }

private:
    struct Chunk { OwnedBuffer cmd, rows; };
    struct Slice { std::vector<Chunk> chunks; uint32_t chunk = 0, cursor = 0; };
    bool addChunk(uint32_t parity) {
        Chunk c;
        if (!c.cmd.createHostWritable(allocator_, device_, static_cast<VkDeviceSize>(cap_) * sizeof(VkDrawIndexedIndirectCommand), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                                      "shadow.drawCmds", static_cast<int>(parity)) ||
            !c.rows.createHostWritable(allocator_, device_, static_cast<VkDeviceSize>(cap_) * sizeof(ShadowAlphaRow), VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                       "shadow.drawRows", static_cast<int>(parity)) ||
            c.rows.deviceAddress() == 0) return false;
        slice_[parity].chunks.push_back(std::move(c));
        return true;
    }
    Slice slice_[kMaxFramesInFlight];
    VmaAllocator allocator_ = nullptr;
    VkDevice device_ = VK_NULL_HANDLE;
    std::vector<VkDrawIndexedIndirectCommand> cmds_;
    std::vector<ShadowAlphaRow> rows_s_;
    uint32_t cap_ = 0, parity_ = 0;
    uint64_t dropped_ = 0;
};

}  // namespace mc2vk

#endif  // MC2_VK_SHADOW_DRAW_RING_H

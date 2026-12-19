// vk_mech_skin_chunks.h -- splits mech skin node jobs into fixed-size vertex chunks so the dispatch is not sized by the frame's largest node.
// Header-only, no Vulkan. The shader takes any (srcFirst, count, dstFirst, boneBase) job, so a chunk is just a smaller job.
#ifndef MC2_VK_MECH_SKIN_CHUNKS_H
#define MC2_VK_MECH_SKIN_CHUNKS_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mc2vk {

struct MechSkinJob { uint32_t srcFirst, count, dstFirst, boneBase; };

constexpr uint32_t kSkinChunk = 256;          // vertices per job (4 workgroups of 64)
constexpr uint32_t kMaxSkinJobs = 65535;      // maxComputeWorkGroupCount[1] floor

// Each node becomes ceil(count / chunk) jobs covering its vertices exactly once, in order. When that would exceed maxJobs the nodes are returned unchunked;
// when even the unchunked list exceeds maxJobs (the dispatch Y limit) `out` is left empty and the result is false: the caller skins those instances inline.
// chunkSkinJobsInto reuses the caller's `out` storage (cleared first); chunkSkinJobs is the allocating convenience form.
inline bool chunkSkinJobsInto(const std::vector<MechSkinJob>& nodes, std::vector<MechSkinJob>& out, uint32_t chunk = kSkinChunk, uint32_t maxJobs = kMaxSkinJobs) {
    uint64_t total = 0;
    for (const MechSkinJob& n : nodes) total += (static_cast<uint64_t>(n.count) + chunk - 1) / chunk;
    out.clear();
    if (total > maxJobs) {
        if (nodes.size() > maxJobs) return false;
        out = nodes;
        return true;
    }
    out.reserve(static_cast<size_t>(total));
    for (const MechSkinJob& n : nodes)
        for (uint32_t off = 0; off < n.count; off += chunk)
            out.push_back({n.srcFirst + off, (std::min)(chunk, n.count - off), n.dstFirst + off, n.boneBase});
    return true;
}
inline std::vector<MechSkinJob> chunkSkinJobs(const std::vector<MechSkinJob>& nodes, uint32_t chunk = kSkinChunk, uint32_t maxJobs = kMaxSkinJobs) {
    std::vector<MechSkinJob> out;
    chunkSkinJobsInto(nodes, out, chunk, maxJobs);
    return out;
}

// Largest job in the list (what the dispatch x dimension is sized by).
inline uint32_t maxSkinJobCount(const std::vector<MechSkinJob>& jobs) {
    uint32_t m = 0;
    for (const MechSkinJob& j : jobs) m = (std::max)(m, j.count);
    return m;
}

// Takes `flagBit` off the render-flags word of every instance with used[i] && !bad[i] (the ones the skin pass flagged), for an upload failure.
inline void clearInstanceFlag(uint8_t* instances, size_t instanceBytes, size_t flagsWord, uint32_t count,
                              const std::vector<uint8_t>& used, const std::vector<uint8_t>& bad, uint32_t flagBit) {
    for (uint32_t i = 0; i < count; ++i) {
        if (!used[i] || bad[i]) continue;
        uint32_t flags = 0;
        uint8_t* w = instances + static_cast<size_t>(i) * instanceBytes + flagsWord * sizeof(uint32_t);
        std::memcpy(&flags, w, sizeof(flags));
        flags &= ~flagBit;
        std::memcpy(w, &flags, sizeof(flags));
    }
}

}  // namespace mc2vk

#endif

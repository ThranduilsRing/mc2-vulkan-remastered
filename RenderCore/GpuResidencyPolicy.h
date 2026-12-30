#pragma once
#include <algorithm>
#include <cstdint>

namespace RenderCore {
inline constexpr uint64_t gpuMiB = 1024ull * 1024;
// Vegetation's packed population model, shared by the upload admission, the stride thinning and the placer's capacity:
// 16 B instances, 32 B regions plus a 16 B per-region cull word pair, the dense visible list (8 B per slot, capped) and the
// card array. The q2 ceiling is 160 MiB (owner 2026-11-10: meadow grass density "way up", ~9M blades on mc2_01), so a
// denser mod thins by stride instead of refusing. Distance and pixel LOD keep the visible list inside its capacity.
inline constexpr uint32_t vegetationVisibleCapacity = 512u * 1024u;
inline constexpr uint64_t vegetationResidentCeiling = 160 * gpuMiB;
// Logical residency includes host-visible staging, flight copies and retired resources.
struct GpuResidencyPolicy {
    uint64_t total, textureUpload, vegetation;
    uint32_t textureEdge, terrainEdge;
};
constexpr GpuResidencyPolicy gpuResidencyPolicy(int quality) {
    // The frame ring needs 96 MiB including flight copies. Its upload admission must
    // fit that allocation; shadow quality must not cap the whole scene at 512 MiB.
    if (quality == 0) return {8192 * gpuMiB, 128 * gpuMiB, 0, 2048, 2048};
    // Medium's static-prop upload overlaps its staging copy and the resident scene.
    // Use the physical budget, as High does; a fixed 1 GiB cap makes that upload retry every frame.
    if (quality == 1) return {8192 * gpuMiB, 128 * gpuMiB, 32 * gpuMiB, 4096, 4096};
    // q2 is bounded by the device (gpuBudget of the device-local heap), not by a fixed 2 GiB: 4K render targets, the shadow
    // bake and mech/light feeds exceeded 2 GiB on 24 GiB cards and were refused. 8 GiB is the sanity ceiling.
    return {8192 * gpuMiB, 256 * gpuMiB, vegetationResidentCeiling, 16384, 4096};
}
// Per-texture upload admission (resident image + its staging copy). q1 and below keep the fixed preset; q2 scales with the device budget like `total`
// (an eighth of it, 1 GiB at most) so a 24 GB card is never capped at the 256 MiB floor: the 16K BC6H HDRI chain is 171 MiB and needs 342 MiB admitted.
constexpr uint64_t textureUploadCap(const GpuResidencyPolicy& policy, int quality, uint64_t physicalBudget) {
    if (quality < 2) return policy.textureUpload;
    return (std::max)(policy.textureUpload, (std::min)(1024 * gpuMiB, physicalBudget / 8));
}
constexpr uint64_t gpuBudget(uint64_t available, uint64_t ceiling) {
    // Absolute slack for other processes/driver: 10%, at least 256 MiB, never more than a quarter of a small heap.
    const uint64_t margin = (std::min)((std::max)(256 * gpuMiB, available / 10), available / 4);
    return (std::min)(ceiling, available > margin ? available - margin : 0);
}
// Part of the game's limit textures may use: the reserve left for the lists, ground and buildings every frame needs is
// one sixteenth of the limit, at least 64 MiB, at most 256 MiB, never more than a quarter of a small limit.
constexpr uint64_t textureResidencyBudget(uint64_t limit) {
    const uint64_t reserve = (std::min)((std::min)((std::max)(64 * gpuMiB, limit / 16), 256 * gpuMiB), limit / 4);
    return limit > reserve ? limit - reserve : 0;
}
// A small upload (a 256x256 damage page) may use half of that reserve, so a mech icon still changes under memory pressure; the whole limit still applies.
constexpr uint64_t smallUploadBytes = 1 * gpuMiB;
constexpr uint64_t smallTextureBudget(uint64_t limit) {
    const uint64_t base = textureResidencyBudget(limit);
    return base + (limit - base) / 2;
}
// Bytes of the device-local heap the ledger may plan against. With VK_EXT_memory_budget the driver's live budget/usage is
// authoritative. Without it nothing says what other apps hold, so assume half the heap. A unified-memory device (iGPU: the
// "device" heap is system RAM) may use half of that heap with the extension, a quarter without it or on Apple GPUs.
constexpr uint64_t gpuHeapAvailable(uint64_t size, uint64_t budget, uint64_t usage, bool haveBudgetExt, bool uma, bool apple = false) {
    const uint64_t cap = haveBudgetExt ? (std::min)(size, budget) : size / 2;
    uint64_t avail = cap > usage ? cap - usage : 0;
    if (apple) avail = (std::min)(avail, size / 4);
    else if (uma) avail = (std::min)(avail, size / (haveBudgetExt ? 2 : 4));
    return avail;
}
// The card's size for texture tier Auto. A shared heap keeps the old quarter without the budget extension (the residency budget stays a quarter
// there) and up to 4 GiB (half of it would step the tier up); otherwise it is what the heaps report.
constexpr uint64_t gpuDeviceTextureBytes(uint64_t heapTotal, uint64_t reported, bool uma, bool apple, bool haveBudgetExt) {
    return uma && !apple && (!haveBudgetExt || heapTotal <= 4096 * gpuMiB) ? heapTotal / 4 : reported;
}
// Device-resident bytes of a vegetation population (the model above). The upload also holds a transient staging copy of the
// instances and regions (vegetationStagingBytes).
constexpr uint64_t vegetationBytes(uint64_t instances, uint64_t regions) {
    // Three frame slots, one uint per 32 population instances in each survive bitset.
    return 16 * instances + 48 * regions + 8 * (std::min)(instances, static_cast<uint64_t>(vegetationVisibleCapacity)) + 3 * gpuMiB + 160 + 12 * ((instances + 31) / 32);
}
// Ground grass keeps three class lists and 16 B per visible slot, in each of three frame slots, plus the blade shapes. The preset ceiling above
// limits the population; these lists have a fixed largest size and count against the memory that is really free.
constexpr uint64_t vegetationGrassBytes(uint64_t instances) {
    return 3 * 28 * (std::min)(instances, static_cast<uint64_t>(vegetationVisibleCapacity)) + 16 * 1024;
}
constexpr uint64_t vegetationStagingBytes(uint64_t instances, uint64_t regions) { return 16 * instances + 32 * regions; }
// Smallest keep-every-Nth stride (1..64) whose population fits the preset ceiling and the live headroom (staging included); 0 = nothing fits.
constexpr uint32_t vegetationStride(uint64_t instances, uint64_t regions, uint64_t cap, uint64_t headroom, bool grass = false) {
    for (uint32_t s = 1; s <= 64; ++s) {
        const uint64_t n = (instances + s - 1) / s, r = (std::min)(regions, n), b = vegetationBytes(n, r);
        if (b <= cap && b + vegetationStagingBytes(n, r) + (grass ? vegetationGrassBytes(n) : 0) <= headroom) return s;
    }
    return 0;
}
// The optional terrain material cache (two arrays, 514 MiB) against the game's whole limit, not only what is free: a mission still loads most of
// its data after it. High needs about 2 GiB with it; the Low preset peaked at 1172 MiB with it (mc2_24, 1080p). Without it the terrain shades live.
// Low is what the renderer runs (the applied shadow quality: a change to or from Low applies after a restart) and the texture tier, not the request.
constexpr bool terrainCacheMemoryEligible(int appliedShadowQuality, int textureTier, uint64_t limit, uint64_t headroom, uint64_t deviceFree) {
    const bool lowPreset = appliedShadowQuality == 0 && textureTier == 0;
    return limit >= (lowPreset ? 1536 : 2048) * gpuMiB && headroom >= 514 * gpuMiB && deviceFree >= 512 * gpuMiB;
}
constexpr bool gpuFits(uint64_t limit, uint64_t live, uint64_t pending, uint64_t bytes) {
    return live <= limit && pending <= limit - live && bytes <= limit - live - pending;
}
}

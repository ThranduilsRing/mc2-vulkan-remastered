// vk_hdri_source.h -- the sky HDRI as the Vulkan sky and water islands upload it.
//
// WHAT: reads the engine's CPU copy of the HDRI (gos_GetHdriCpuImage) into the Vulkan format and the per-level bytes and sizes.
// WHY: both islands used to read the GL texture back (glGetCompressedTexImage / glGetTexImage); the CPU copy is the same bytes
// without GL, and one reader keeps the two islands' checks the same.
#pragma once


#include <volk.h>

#include "gos_hdri.h"
#include "gameos.hpp"
#include "vulkan_context.h"
#include "vk_texture_residency.h"
#include "Gates/render_options.h"

#include <algorithm>
#include <functional>
#include <memory>

#include <cstdint>
#include <utility>
#include <vector>

namespace mc2vk {

// The image of the current HDRI, or false with `reason` set: no HDRI, a malformed copy (sizes that do not match the format or
// the mip chain), or a BC6H image on a device without BC support. `generation` is the copy's load generation (0 when false).
inline bool hdriFromCpu(VkPhysicalDevice phys, VkFormat& fmt, std::vector<std::vector<unsigned char>>& levels,
                        std::vector<std::pair<int, int>>& dims, uint64_t& generation, const char*& reason, bool copy = true) {
    levels.clear();
    dims.clear();
    generation = 0;
    const HdriCpuImage* img = gos_GetHdriCpuImage();
    if (!img || img->levels.empty()) { reason = "no CPU HDRI"; return false; }
    if (img->levels.size() != img->dims.size()) { reason = "level / size count mismatch"; return false; }
    const auto& [w0, h0] = img->dims[0];
    if (w0 <= 0 || h0 <= 0 || w0 > 16384 || h0 > 16384) { reason = "bad base size"; return false; }
    if (img->format == HdriCpuImage::Format::Rgba16f) {
        for (size_t i = 0; i < img->levels.size(); ++i) {
            const int lw = (w0 >> i) > 0 ? (w0 >> i) : 1, lh = (h0 >> i) > 0 ? (h0 >> i) : 1;
            const auto& [dw, dh] = img->dims[i];
            if (dw != lw || dh != lh || img->levels[i].size() != static_cast<size_t>(lw) * lh * 8) {
                reason = "RGBA16F level does not match the mip chain"; return false;
            }
        }
        fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
    } else {
        for (size_t i = 0; i < img->levels.size(); ++i) {
            const int lw = (w0 >> i) > 0 ? (w0 >> i) : 1, lh = (h0 >> i) > 0 ? (h0 >> i) : 1;
            const size_t blocks = static_cast<size_t>((lw + 3) / 4) * static_cast<size_t>((lh + 3) / 4);
            if (img->dims[i].first != lw || img->dims[i].second != lh || img->levels[i].size() != blocks * 16) { reason = "BC6H level does not match the mip chain"; return false; }
        }
        VkPhysicalDeviceFeatures feats{};
        vkGetPhysicalDeviceFeatures(phys, &feats);
        if (!feats.textureCompressionBC) { reason = "device lacks textureCompressionBC"; return false; }
        fmt = (img->format == HdriCpuImage::Format::Bc6hSfloat) ? VK_FORMAT_BC6H_SFLOAT_BLOCK : VK_FORMAT_BC6H_UFLOAT_BLOCK;
    }
    // Full 4K/8K sky + water copies and staging exhaust the 512 MiB preset.
    // Reuse authored float mips so Low/Potato never upload those top levels.
    size_t first = 0;
    const int cap = mc2::options::current().baseQuality == 0 ? 512 : 1024;
    if (mc2::options::lowCost() && img->format == HdriCpuImage::Format::Rgba16f) {
        while (first + 1 < img->levels.size()) {
            const auto& [width, height] = img->dims[first];
            if (width <= cap) break;
            ++first;
        }
    }
    if (copy) for (size_t i = first; i < img->levels.size(); ++i) levels.emplace_back(img->levels[i].begin(), img->levels[i].end());
    dims.assign(img->dims.begin() + first, img->dims.end());
    generation = img->generation;
    return true;
}

// The load generation of the current CPU HDRI, 0 when there is none: the key an island re-imports on.
inline uint64_t hdriCpuGeneration() {
    const HdriCpuImage* img = gos_GetHdriCpuImage();
    return img ? img->generation : 0;
}

// Sky and water sample the HDRI through this sampler: anisotropic so the equirect's stretched footprints near the horizon and poles stay sharp.
inline void hdriSamplerAniso(VkSamplerCreateInfo& sci) {
    auto& ctx = getOrCreateEngineVulkanContext();
    if (!mc2vk::profile::featureEnabled(ctx.profile(), "samplerAnisotropy")) return;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(ctx.physicalDevice(), &props);
    sci.anisotropyEnable = VK_TRUE;
    sci.maxAnisotropy = (std::min)(16.0f, props.limits.maxSamplerAnisotropy);
}

// ONE resident HDRI image per load generation for the sky island and the water island (each held its own copy: 128 MiB twice at 16K BC6H).
// The residency dedupes on the key, so the first caller builds the bytes and the second gets the same texture; the image is freed when both
// islands drop their refs (a new generation, or island teardown).
struct SharedHdri { ResidentTextureRef texture; VkFormat fmt = VK_FORMAT_R16G16B16A16_SFLOAT; int w = 1, h = 1; uint32_t mips = 1; bool real = false; };
inline SharedHdri acquireSharedHdri(VkPhysicalDevice phys, uint64_t generation, const char** failReason = nullptr) {
    SharedHdri out;
    std::vector<std::vector<unsigned char>> none;
    std::vector<std::pair<int, int>> dims;
    uint64_t got = 0;
    const char* reason = "";
    if (generation != 0 && hdriFromCpu(phys, out.fmt, none, dims, got, reason, false)) {
        out.real = true; out.w = dims[0].first; out.h = dims[0].second; out.mips = static_cast<uint32_t>(dims.size());
    } else if (generation != 0 && failReason) *failReason = reason;
    if (!out.real) { out.fmt = VK_FORMAT_R16G16B16A16_SFLOAT; out.w = out.h = 1; out.mips = 1; }
    RenderCore::TextureKey key;
    key.source = RenderCore::makeTextureSourceId("hdri-cpu", out.real ? "shared" : "dummy", out.real ? got : 0);
    key.format = static_cast<uint32_t>(out.fmt); key.hints = gosHint_MipmapFilter0;
    const VkFormat fmt = out.fmt; const bool real = out.real; const int w = out.w, h = out.h; const uint32_t mips = out.mips;
    out.texture = getOrCreateEngineVulkanContext().textures().acquireLazy(key, [=]() -> std::shared_ptr<const RenderCore::KtxImage> {
        auto image = std::make_shared<RenderCore::KtxImage>();
        image->width = w; image->height = h; image->vkFormat = static_cast<uint32_t>(fmt); image->mipCount = static_cast<int>(mips);
        image->isCompressed = fmt == VK_FORMAT_BC6H_UFLOAT_BLOCK || fmt == VK_FORMAT_BC6H_SFLOAT_BLOCK;
        image->blockSizeBytes = image->isCompressed ? 16u : 0u;
        if (!real) { image->mipByteOffsets.push_back(0); image->pixels.assign(8, 0); return image; }
        std::vector<std::vector<unsigned char>> levels; std::vector<std::pair<int, int>> d; VkFormat f; uint64_t g; const char* r = "";
        if (!hdriFromCpu(phys, f, levels, d, g, r)) return nullptr;
        for (auto& level : levels) { image->mipByteOffsets.push_back(image->pixels.size()); image->pixels.insert(image->pixels.end(), level.begin(), level.end()); }
        return image;
    }, {static_cast<uint32_t>(w), static_cast<uint32_t>(h), static_cast<uint32_t>(w), static_cast<uint32_t>(h)});
    return out;
}

// 1484: the sky HDRI asked for before the sky prewarm, held from the decoded copy (mission_init_load.cpp) until ensure_hdri() adopts it.
// Holding this reference keeps the residency entry alive and the upload queued; the loading screen's presents pump it beside the load.
struct EarlyHdri { bool asked = false; uint64_t generation = 0; const char* reason = ""; SharedHdri hdri; };
inline EarlyHdri& earlyHdri() {
    static EarlyHdri held;
    return held;
}

// Drops the early reference (a cancelled load, an obsolete generation, island teardown): with no other holder the residency retires it.
inline void releaseEarlyHdri() {
    EarlyHdri& early = earlyHdri();
    early.hdri = {};
    early.asked = false;
    early.generation = 0;
    early.reason = "";
}

// Asks once per generation; an earlier generation's early reference is released before the new image is built.
inline void requestEarlySharedHdri(VkPhysicalDevice phys, uint64_t generation) {
    EarlyHdri& early = earlyHdri();
    if (early.asked && early.generation == generation) return;
    releaseEarlyHdri();
    const char* reason = "";
    SharedHdri hdri = acquireSharedHdri(phys, generation, &reason);
    early.hdri = std::move(hdri);
    early.generation = generation;
    early.reason = reason;
    early.asked = true;
}

// ensure_hdri() adopts the held image for this generation; one held for another generation is stale and dropped, never bound.
inline bool takeEarlyHdri(uint64_t generation, SharedHdri& out, const char*& reason) {
    EarlyHdri& early = earlyHdri();
    if (!early.asked) return false;
    if (early.generation != generation) { releaseEarlyHdri(); return false; }
    out = std::move(early.hdri);
    reason = early.reason;
    early.asked = false;
    early.generation = 0;
    early.reason = "";
    return true;
}

}  // namespace mc2vk


// VK terrain island: height snapshot and audit, the colormap / cement / material-normal imports and the shadow image copies.
// Declared in the class headers; shared names in vulkan_terrain_island_internal.h.
#include "scanned_cliff_stream.h"
#include "shore_foam_texture.h"
#include "vulkan_terrain_island_internal.h"
#include "gos_terrain_indirect.h"
#include "vk_one_shot.h"
#include "vk_texture_pending.h"
#include "texture_decode.h"
#include "Gates/ground_looks.h"
#include "load_scope.h"
#include "terrain_field_store.h"
#include "airfield_wear_table.h"
#include "hard_field.h"
#include "Platform/DataPath.hpp"
#include <cstdio>
#include <cstring>
#include "terrain_forest_mask.h"
#include "cement_layers.h"
#include "terrain_fine_height_bake.h"
#include "terrain_cliff_dense_mesh.h"
#include "gameos.hpp"
#include "gos_render.h"
#include "diagnostic_trace.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <memory>
#include <optional>
#include <thread>
#include <span>
#include <filesystem>
#include <string>
#include <string_view>
#include "../../RenderCore/KtxLoader.h"
#include "../../mclib/texture_assets.h"
#include "../../mclib/file.h"
#include "Gates/gate_cold.h"
#include "terrain_surface_cook.h"
#include "../../mclib/terrain_normal_load.h"   // snowLayerBase
#include "Gates/render_options.h"
#include "../../code/job_system.h"
#include "../../RenderCore/surf_shore.h"
#include "gos_postprocess.h"
#include "../../3rdparty/glm/glm/gtc/packing.hpp"
#include "../../RenderCore/open_water.h"
#include "../../RenderCore/river_flow.h"
#include "Gates/own/MC2_RIVER_FLOW.h"
#include "gos_postprocess.h"
#include "mc2fmt.h"

extern bool g_terrainSharpColor;   // mclib/terrain_init.cpp: [TerrainMaterials] SharpColor

extern bool g_terrainBiomeActive;   // mclib/terrain_init.cpp: a mission with a biome set (desert, moon) has no snow
extern bool g_terrainBiomeDetail2k;   // mclib/terrain_init.cpp: the biome's rock pair is 2048, so pad/road load their 2K cooks
extern std::string g_terrainBiomeCliffAh, g_terrainBiomeCliffNra;   // mclib/terrain_init.cpp: the mission biome's cliff rock pair ("" = stock)

// The field store names the atlas format with its own constants (its header stays free of the decoder); they are the same VkFormat numbers.
static_assert(mc2terrain::ColormapAtlas::kRgba8 == mc2tex::kVkFormatRgba8Unorm && mc2terrain::ColormapAtlas::kBc7Unorm == mc2tex::kVkFormatBc7Unorm
              && mc2terrain::ColormapAtlas::kBc7Srgb == mc2tex::kVkFormatBc7Srgb, "colormap atlas formats drifted from the decoder's VkFormat values");


// Shared rendered-surface query: analytic cement, road alpha and vegetation exclusion.
extern float gos_terrain_indirect_HardSurfaceCoverage(float wx, float wy);
extern uint64_t gos_terrain_indirect_HardSurfaceVersion();
extern int g_terrainMaterialProfile; // existing mission import profile; never sent to the shader


namespace vk_terrain_detail {

// Copy the store's height field into the VK-owned buffer when the feed version changes
// (map load and every height patch), never per frame.
bool snapshot_height(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    const gosPostProcess* pp = getGosPostProcess();
    const float waterLevel = pp ? pp->getWaterElevation() : -1e30f;
    const int openSea = gos_GetWaterOpenSea();
    const unsigned openSeaLoads = gos_GetWaterOpenSeaLoads();
    if (feed.heightVersion == s->heightVersionCopied && waterLevel == s->openSeaLevel && openSea == s->openSeaOverride &&
        openSeaLoads == s->openSeaLoads && gos_GetWaterRiverReverse() == s->riverReverse) return true; // unchanged
    if (!feed.heightCpu || feed.heightBytes == 0) return false;
    // The AO bake is per mission: a strided fingerprint of the field tells a new map from a crater patch on the same one.
    const std::span<const float> heights{feed.heightCpu, static_cast<size_t>(feed.heightBytes) / sizeof(float)};
    const uint32_t side = static_cast<uint32_t>(feed.mapSide);
    if (heights.size_bytes() != feed.heightBytes) return false;
    const mc2terrain::HeightPlaneInputs inputs{feed.heightVersion, side, std::bit_cast<uint32_t>(waterLevel), openSea,
        gos_GetWaterRiverReverse(), openSeaLoads, mc2::gate::get<"MC2_RIVER_FLOW">() > 0};
    const auto prepareBuffer = [&](VkDeviceSize bytes) {
        if (!ensure_height_capacity(s, bytes)) return false;
        // Prior submissions may still read this view's old buffer. Retire it
        // on the open-frame ticket even when the CPU payload was shared.
        return s->heightVersionCopied == UINT64_MAX ||
            replace_host_buffer(s, s->heightBuf, s->heightCapBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "terrain.heightBuf");
    };
    const auto publish = [&] {
        s->heightVersionCopied = feed.heightVersion;
        s->openSeaLevel = waterLevel;
        s->openSeaOverride = openSea;
        s->openSeaLoads = openSeaLoads;
        s->riverReverse = inputs.reverse;
        ++g_health.heightSnapshots;
        return true;
    };
    if (s->planar) {
        const auto* main = parkedIsland();
        if (main && main->inited && !main->disabled && main->macroGradientTexture &&
            main->reflectionHeights.matches(inputs, heights)) {
            // borrow_terrain_images already selects this exact gradient before
            // drawing. Don't cook and upload a second image just to replace it.
            auto& textures = mc2vk::getOrCreateEngineVulkanContext().textures();
            auto gradient = textures.retain(main->macroGradientTexture.get());
            if (gradient) {
                const auto& data = main->reflectionHeights.values;
                const size_t bytes = data.size() * sizeof(float);
                if (!prepareBuffer(bytes) || !create_colormap_sampler(s)) return false;
                s->macroGradientTexture = std::move(gradient);
                write_descriptors(s);
                void* mapped = nullptr;
                if (vmaMapMemory(s->allocator, s->heightBuf.allocation(), &mapped) != VK_SUCCESS) return false;
                std::memcpy(mapped, data.data(), bytes);
                vmaUnmapMemory(s->allocator, s->heightBuf.allocation());
                return publish();
            }
        }
    } else {
        // A failed refresh may already have replaced the gradient.
        s->reflectionHeights.values.clear();
    }
    uint64_t aoKey = 14695981039346656037ull ^ side;
    for (size_t i = 0, stride = std::max<size_t>(1, heights.size() / 4099) | 1; i < heights.size(); i += stride)
        aoKey = (aoKey ^ std::bit_cast<uint32_t>(heights[i])) * 1099511628211ull;
    const bool reuseAo = !s->groundAo.empty() && s->groundAoKey == aoKey && s->groundAo.size() == static_cast<size_t>(side + 2) * (side + 2);
    const auto t0 = std::chrono::steady_clock::now();
    auto gradients = mc2terrain::cookSurfaceGradients(heights, side, !reuseAo);
    if (!gradients) return false;
    if (reuseAo) gradients->ao = s->groundAo;
    else {
        s->groundAo = gradients->ao; s->groundAoKey = aoKey;
        vlog("GROUND-AO: baked terrain-shape AO side=%u in %.1f ms (gradients included).", side,
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    // Binding 16 packs the macro gradient, terrain AO and the cliff flag
    // for the coarse quad whose northwest vertex is at this texel.
    std::vector<std::array<float, 4>> packed(gradients->texels.size());
    for (size_t i = 0; i < packed.size(); ++i)
        packed[i] = {gradients->texels[i][0], gradients->texels[i][1], gradients->ao.empty() ? 1.0f : gradients->ao[i], 1.0f};
    for (uint32_t y = 0; y + 1 < side; ++y) {
        for (uint32_t x = 0; x + 1 < side; ++x) {
            packed[static_cast<size_t>(y + 1) * gradients->side + x + 1][3] = mc2terrain::cliffQuadFlag(heights.data(), side, x, y) ? 1.0f : 0.0f;
        }
    }
    // 1091: the open-sea field (0 still water .. 1 open sea, one float per map vertex) follows the heights in the same buffer, which the
    // water and ground shaders already bind (shore_surf.slang ssOpenSea). Too short a height field gets a plane of 1: the shaders keep the surf
    // and never read the buffer's unwritten slack as the field.
    const bool fullGrid = side >= 2 && heights.size() >= static_cast<size_t>(side) * side;
    auto openField = fullGrid ? mc2::openwater::build(heights, static_cast<int>(side), waterLevel, openSea) : mc2::openwater::Field{};
    if (!fullGrid && side >= 2) openField.value.assign(static_cast<size_t>(side) * side, 1.0f);
    const bool hasPlane = !openField.value.empty();
    const VkDeviceSize planeOffset = static_cast<VkDeviceSize>(side) * side * sizeof(float);
    // 1093: with MC2_RIVER_FLOW on, the world flow (vx, then vy) follows the open-sea plane; off, the buffer is as before.
    mc2::riverflow::Field flow;
    if (hasPlane && fullGrid && inputs.flow)
        flow = mc2::riverflow::build(heights, static_cast<int>(side), waterLevel, openField, inputs.reverse != 0);
    const bool hasFlow = flow.vx.size() == openField.value.size() && flow.vy.size() == flow.vx.size() && hasPlane && !flow.vx.empty();
    const VkDeviceSize heightBufBytes = hasPlane ? planeOffset + (hasFlow ? 3 : 1) * openField.value.size() * sizeof(float) : static_cast<VkDeviceSize>(feed.heightBytes);
    if (fullGrid && !s->planar) {
        if (openSeaLoads != s->openSeaLoads) {   // one line per map load; the editor's water slider rebuilds the field without one
            mc2::fmt::print_err("[OPEN_WATER v1] level={:.1f} {}\n", static_cast<double>(waterLevel),
                                mc2::openwater::describe(openField, static_cast<int>(side), openSea));
        }
    }
    if (!prepareBuffer(std::max(heightBufBytes, static_cast<VkDeviceSize>(feed.heightBytes)))) return false;
    if (!create_colormap_sampler(s) || !upload_sampled_image(s, s->macroGradientTexture,
            VK_FORMAT_R32G32B32A32_SFLOAT, gradients->side, gradients->side, packed.data(),
            packed.size() * sizeof(packed[0]))) return false;
    write_descriptors(s);
    void* p = nullptr;
    if (vmaMapMemory(s->allocator, s->heightBuf.allocation(), &p) != VK_SUCCESS) return false;
    std::memcpy(p, feed.heightCpu, static_cast<size_t>(feed.heightBytes));
    if (hasPlane)
        std::memcpy(static_cast<char*>(p) + planeOffset, openField.value.data(), openField.value.size() * sizeof(float));
    if (hasFlow) {
        std::memcpy(static_cast<char*>(p) + 2 * planeOffset, flow.vx.data(), flow.vx.size() * sizeof(float));
        std::memcpy(static_cast<char*>(p) + 3 * planeOffset, flow.vy.data(), flow.vy.size() * sizeof(float));
    }
    vmaUnmapMemory(s->allocator, s->heightBuf.allocation());
    if (!s->planar) {
        s->reflectionHeights.capture(inputs, heights, openField.value, flow.vx, flow.vy);
        // Replace the reference on every snapshot, even if the new upload cannot start.
        // Fog uses the current SSBO until the matching full-size image is resident.
        s->fogHeightTexture = mc2vk::getOrCreateEngineVulkanContext().textures().acquirePixels(
            side, side, VK_FORMAT_R32_SFLOAT, feed.heightCpu, static_cast<size_t>(feed.heightBytes), false);
    }
    return publish();
}

// ---------------------------------------------------------------------------
// COLORMAP-BASE sub-slice: VK-owned copy-once import of the GL colormap atlas.
// Pattern: read the GL texel
// bytes back on the GL side (RGBA8 -> glGetTexImage(GL_RGBA); BC7 ->
// glGetCompressedTexImage), stage to a VK buffer, vkCmdCopyBufferToImage into a
// sampled VK image, LINEAR/CLAMP_TO_EDGE sampler (mip0). Match VK format to the GL
// upload's channel order / block encoding; do NOT double-encode sRGB.
// ---------------------------------------------------------------------------

// One-shot command buffer on the island's borrowed queue (mirror the spike helper).
VkCommandBuffer begin_oneshot(TerrainIsland* s) {
    VkCommandBufferAllocateInfo cbi{};
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbi.commandPool = s->cpool.get(); cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbi.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(s->device, &cbi, &cb) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &bi);
    return cb;
}
void end_oneshot(TerrainIsland* s, VkCommandBuffer cb) {
    vkEndCommandBuffer(cb);
    VkSubmitInfo si{}; si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    mc2vk::submitAndWait(mc2vk::getOrCreateEngineVulkanContext(), si, 5ull * 1000 * 1000 * 1000, "terrain image copy-once");
    vkFreeCommandBuffers(s->device, s->cpool.get(), 1, &cb);
}

bool create_colormap_sampler(TerrainIsland* s) {
    if (s->colormapSamp) return true;
    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;   // GL_LINEAR
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;   // the macro colour has a chain; weights/others are single-level and read LOD 0
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; // GL_CLAMP_TO_EDGE
    sci.maxLod = VK_LOD_CLAMP_NONE;
    mc2vk::infra::materialSampler(sci, mc2vk::infra::SamplerClass::Terrain);
    s->sampBias = sci.mipLodBias;
    return mc2vk::create(s->colormapSamp, s->device, [&](auto* h) { return vkCreateSampler(s->device, &sci, nullptr, h); });
}

// Generic: build a VK sampled image from raw bytes (staging -> copy -> SHADER_READ).
// Frees the previous image/view (passed by ref). Reused by BOTH the colormap and cement
// copy-once imports. Match `fmt` to the GL upload's channel order (RGBA8 storage read
// back as GL_RGBA -> R8G8B8A8_UNORM; do NOT double-encode sRGB).
bool upload_sampled_image(TerrainIsland* s, mc2vk::ResidentTextureRef& outTexture,
                          VkFormat fmt, uint32_t width, uint32_t height, const void* bytes, VkDeviceSize byteCount, bool mips) {
    auto texture=mc2vk::getOrCreateEngineVulkanContext().textures().acquirePixels(width,height,fmt,bytes,static_cast<size_t>(byteCount),mips);
    if (!texture) return false;
    outTexture=std::move(texture); return true;
}

// Colormap-atlas wrapper over the generic uploader.
bool upload_colormap_image(TerrainIsland* s, VkFormat fmt, uint32_t width, uint32_t height,
                           const void* bytes, VkDeviceSize byteCount) {
    return upload_sampled_image(s, s->colormapTexture,
                                fmt, width, height, bytes, byteCount, true);   // macro colour: full chain (sRGB built in linear light)
}

// Create a 1x1 opaque placeholder so binding 2 is ALWAYS a valid descriptor even
// before/without the real atlas (colormapReady stays false -> FS uses olive).
bool ensure_dummy_colormap(TerrainIsland* s) {
    if (!create_colormap_sampler(s)) return false;
    if (s->colormapTexture) return true; // something already bound
    const uint8_t px[4] = {107, 102, 71, 255}; // ~olive, RGBA8; irrelevant (flag=0)
    if (!upload_colormap_image(s, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, px, sizeof(px))) return false;
    s->colormapReady = false;
    return true;
}

// Copy-once import of the colormap atlas from the terrain field store (RGBA8 texels or BC7 blocks, the bytes GL uploaded), again
// whenever the store's version changes (a per-mission rebuild). Sets s->colormapReady on success. Fail-soft: leaves the dummy
// bound (colormapReady=false) so the FS falls back to olive.
// The cook parameters the macro colour depends on, and the cook input built from them: one source for the prewarm and the early start.
std::array<float, 9> colormap_cook_params(const Mc2TerrainTier1Feed& feed) {
    return {feed.atlasTopLeftX, feed.atlasTopLeftY, feed.atlasOneOverWorldUnits,
        feed.shoreFieldBounds[0], feed.shoreFieldBounds[1], feed.shoreFieldBounds[2], feed.shoreFieldBounds[3],
        feed.shorelineWaterElev, static_cast<float>(feed.shoreFieldIsSdf != 0 && feed.shoreFieldTexels != nullptr)};
}

// `shore` points into the feed's bytes; rgba is left to the caller.
void fill_macro_cook_input(mc2terrain::SurfaceCookInput& input, const Mc2TerrainTier1Feed& feed, const mc2terrain::ColormapAtlas& atlas,
                           const std::array<float, 9>& params) {
    input.srgb = atlas.vkFormat == mc2terrain::ColormapAtlas::kBc7Srgb || atlas.vkFormat == mc2terrain::ColormapAtlas::kRgba8Srgb;
    input.colorWidth = static_cast<uint32_t>(atlas.width); input.colorHeight = static_cast<uint32_t>(atlas.height);
    input.topLeftX = feed.atlasTopLeftX; input.topLeftY = feed.atlasTopLeftY;
    input.worldSpan = feed.atlasOneOverWorldUnits > 0 ? 1.0f / feed.atlasOneOverWorldUnits : 0;
    input.outputWidth = std::min(input.colorWidth * 2, mc2terrain::SurfaceAsset::kMaxSide);
    input.outputHeight = std::min(input.colorHeight * 2, mc2terrain::SurfaceAsset::kMaxSide);
    input.followCoast = params[8] != 0 && feed.shoreFieldW > 1 && feed.shoreFieldH > 1;
    if (input.followCoast) {
        input.shore = {feed.shoreFieldTexels, static_cast<size_t>(feed.shoreFieldW) * static_cast<size_t>(feed.shoreFieldH)};
        input.shoreWidth = static_cast<uint32_t>(feed.shoreFieldW); input.shoreHeight = static_cast<uint32_t>(feed.shoreFieldH);
        std::copy(feed.shoreFieldBounds, feed.shoreFieldBounds + 4, input.shoreBounds.begin());
    }
    input.waterElevation = feed.shorelineWaterElev;
    input.staticBreakup = true;
    input.sharp = g_terrainSharpColor;
}

// The cooked colours as the RGBA8 the sampler reads. The cook output comes from an 8-bit atlas and is only ever sampled at LOD 0, so
// RGBA8 holds it: sRGB sources store the sRGB-encoded rgb (the sampler decodes to the same linear values the cook computed, with sRGB's
// dark-end precision); alpha is the cooked breakup in [0,1]. Half the VRAM of the former R16G16B16A16_SFLOAT upload.
// Each texel is a pure function of its own cooked value, so any rows, on any thread, give the same bytes.
void pack_macro_rows(const mc2terrain::SurfaceAsset& surface, bool srgb, uint32_t* packed, size_t beginRow, size_t endRow) {
    const auto toByte = [](float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    const auto encode = [&](float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        return toByte(srgb ? (v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f) : v);
    };
    for (size_t i = beginRow * surface.width; i < endRow * surface.width; ++i) {
        const auto& c = surface.macroColor[i];
        packed[i] = static_cast<uint32_t>(encode(c[0])) | static_cast<uint32_t>(encode(c[1])) << 8 | static_cast<uint32_t>(encode(c[2])) << 16 |
                    static_cast<uint32_t>(toByte(c[3])) << 24;
    }
}

std::string terrain_cache_dir() {
    std::array<char, 1024> userDir{};
    if (!gos_GetUserDataDirectory(userDir)) return {};
    return (std::filesystem::path(userDir.data()) / "cache" / "terrain").generic_string();
}

mc2terrain::EarlyCookSlot& early_colormap_slot() {
    static mc2terrain::EarlyCookSlot slot;
    return slot;
}

void import_colormap(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    if (feed.colormapVersion == 0) return;                                                 // atlas not built yet -> stay olive
    const std::array<float, 9> params = colormap_cook_params(feed);
    if (feed.colormapVersion == s->colormapVersionImported && s->colormapReady &&
        feed.shoreFieldVersion == s->colormapShoreVersionImported && params == s->colormapCookParams) return;
    s->colormapReady = false; // a failed mission replacement must never reuse the previous mission's color
    s->colormapBreakup = false;

    // A dropped atlas (the card had it, the bytes went) is read from its file again for this import: the whole level or nothing.
    std::shared_ptr<const std::vector<uint8_t>> reloaded;
    const uint8_t* atlasBytes = feed.colormapBytes;
    size_t atlasByteCount = feed.colormapByteCount;
    if (!atlasBytes) {
        auto* store = gos_TerrainFieldStore();
        if (store && store->colormapAtlas().version == feed.colormapVersion) reloaded = store->colormapAtlas().get();
        if (!reloaded) {
            vlog("COLORMAP-BASE: the dropped colormap atlas could not be read again; staying on the fallback colour.");
            return;
        }
        atlasBytes = reloaded->data();
        atlasByteCount = reloaded->size();
    }
    const std::span<const uint8_t> atlasSpan(atlasBytes, atlasByteCount);

    // Consume exactly the atlas selected by the existing stock/mod import path. The cache is optional;
    // missing/stale cooks regenerate from these same bytes, including BC7's original sampling space.
    if (auto* fields = gos_TerrainFieldStore(); fields && fields->colormapAtlas().version == feed.colormapVersion) {
        const auto& atlas = fields->colormapAtlas();
        mc2terrain::SurfaceCookInput input;
        fill_macro_cook_input(input, feed, atlas, params);
        // Write-through cache under the user data dir, keyed by source hash: stock, FST and mod maps alike.
        const std::string cacheDir = terrain_cache_dir();
        const char* cookOrigin = "none";
        const auto resolveT0 = std::chrono::steady_clock::now();
        uint64_t key = 0;
        {
            MC2_LOAD_SCOPE("cook.terrain.macroKey");
            key = mc2terrain::packedSurfaceSourceHash(input, atlasSpan, atlas.vkFormat);
        }
        // A cook started while the mission loaded is taken only when its key is this one; any other result is dropped, the cook runs below.
        std::optional<mc2terrain::EarlyCookResult> early;
        if (early_colormap_slot().running()) {
            MC2_LOAD_SCOPE("wait.terrain.macroEarly");
            graphics::loading_work([&] { early = early_colormap_slot().take(key); });
        }
        std::optional<mc2terrain::PackedSurfaceAsset> packed;
        if (early) packed = std::move(early->packed);
        else {
            MC2_LOAD_SCOPE("io.terrain.packedSurface");
            // A multi-second cache read: the loading screen keeps presenting while a worker does it.
            graphics::loading_work([&] { packed = mc2terrain::loadCachedPackedSurface(cacheDir, key, input.srgb); });
        }
        auto cooked = packed ? std::optional<mc2terrain::SurfaceAsset>{std::move(packed->materials)} :
            std::optional<mc2terrain::SurfaceAsset>{};
        if (early && early->cooked) { cooked = std::move(early->cooked); cookOrigin = early->origin; }
        std::vector<uint8_t> decoded;
        if (!packed && !cooked) {
            input.rgba = atlasSpan;
            if (atlas.vkFormat == mc2terrain::ColormapAtlas::kBc7Unorm || atlas.vkFormat == mc2terrain::ColormapAtlas::kBc7Srgb) {
                MC2_LOAD_SCOPE("decode.terrain.macroAtlas");
                decoded = mc2tex::decodeBc7(reloaded ? *reloaded : atlas.bytes, input.colorWidth, input.colorHeight);
                input.rgba = decoded;
            }
            graphics::loading_work([&] {
                MC2_LOAD_SCOPE("cook.terrain.macroSurface");
                cooked = mc2terrain::resolveSurfaceAsset(input, mc2terrain::surfaceMissionCook(), cacheDir, &cookOrigin);
            });
            if (cooked) cooked->sourceHash = key;
        }
        if (packed) cookOrigin = "packed-cache";
        const double resolveMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - resolveT0).count();
        if (cooked) {
            const auto source = cooked->sourceHash;
            const auto uploadWidth = packed ? packed->width : cooked->width;
            const auto uploadHeight = packed ? packed->height : cooked->height;
            if (fields->setSurfaceAsset(std::move(*cooked), source)) {
                const auto& surface = fields->surfaceAsset();
                const auto packStart = std::chrono::steady_clock::now();
                const bool packedEarly = early && !early->colors.empty() && early->colors.size() == surface.macroColor.size();
                std::vector<uint32_t> packedColors;
                if (packedEarly) packedColors = std::move(early->colors);   // packed and stored beside the load
                else if (!packed) {
                    MC2_LOAD_SCOPE("cook.terrain.packMacro");
                    packedColors.resize(surface.macroColor.size());
                    const size_t rowTexels = surface.width;
                    const int rows = rowTexels ? static_cast<int>(packedColors.size() / rowTexels) : 0;
                    mc2::jobs::parallel_for(mc2::jobs::Domain::Render, rows, 16, 400000, [&](int begin, int end) {
                        pack_macro_rows(surface, input.srgb, packedColors.data(), static_cast<size_t>(begin), static_cast<size_t>(end));
                    });
                }
                const double packMs = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-packStart).count();
                const std::span<const uint8_t> upload = packed ? std::span<const uint8_t>(packed->rgba) :
                    std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(packedColors.data()), packedColors.size() * sizeof(uint32_t));
                if (!packed && !packedEarly) {
                    MC2_LOAD_SCOPE("io.terrain.storePackedSurface");
                    mc2terrain::storeCachedPackedSurface(cacheDir, surface, input.srgb, upload);
                }
                fields->keepMaterialSamples();   // `surface` is the small copy from here on
                const auto uploadStart = std::chrono::steady_clock::now();
                MC2_LOAD_SCOPE("upload.terrain.macroSurface");
                if (upload_colormap_image(s, input.srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, uploadWidth, uploadHeight,
                        upload.data(), upload.size())) {
                    s->colormapVersionImported = feed.colormapVersion;
                    s->colormapShoreVersionImported = feed.shoreFieldVersion;
                    s->colormapCookParams = params;
                    s->colormapReady = true;
                    s->colormapBreakup = true;
                    write_descriptors(s);
                    const double uploadMs = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-uploadStart).count();
                    vlog("COLORMAP-BASE: cooked macro color %ux%u source=%llu coast=%d origin=%s resolve_ms=%.1f pack_ms=%.1f enqueue_ms=%.1f.", uploadWidth, uploadHeight,
                         static_cast<unsigned long long>(source), static_cast<int>(input.followCoast), cookOrigin, resolveMs, packMs, uploadMs);
                    {   // What the cook handed the sampler (mean stored RGB over a 64-texel stride) and what it was fed, to diff a mission against the toy scene.
                        double sum[3] = {0, 0, 0}; size_t n = 0;
                        for (size_t i = 0; i + 3 < upload.size(); i += 4 * 64) { sum[0] += upload[i]; sum[1] += upload[i + 1]; sum[2] += upload[i + 2]; ++n; }
                        vlog("COLORMAP-BASE: srgb=%d atlasFormat=%u atlas=%dx%d mean_rgb_stored=(%.1f,%.1f,%.1f) upload_format=%s", input.srgb ? 1 : 0,
                             static_cast<unsigned>(atlas.vkFormat), atlas.width, atlas.height, n ? sum[0] / n : 0.0, n ? sum[1] / n : 0.0, n ? sum[2] / n : 0.0,
                             input.srgb ? "R8G8B8A8_SRGB" : "R8G8B8A8_UNORM");
                    }
                    fields->dropColormapAtlasBytes();   // the card has it and the shore mask of this mission is worked in; a late import reads the file again
                    return;
                }
            }
        }
    }
    // Malformed/unsupported sources still cover the full map through the original raw atlas.
    // This is an import failure fallback; normal stock and mod missions always use the shared cook.
    VkFormat fmt;
    switch (feed.colormapVkFormat) {
        case mc2tex::kVkFormatBc7Srgb:    fmt = VK_FORMAT_BC7_SRGB_BLOCK; break;
        case mc2tex::kVkFormatBc7Unorm:   fmt = VK_FORMAT_BC7_UNORM_BLOCK; break;
        case mc2tex::kVkFormatRgba8Unorm: fmt = VK_FORMAT_R8G8B8A8_UNORM; break;
        default: {
            static decltype(feed.colormapVersion) s_rejectedVersion = 0;   // one log line per atlas version
            if (s_rejectedVersion != feed.colormapVersion)
                vlog("COLORMAP-BASE: colormap atlas format %u is not one the island uploads; staying on the fallback colour.", feed.colormapVkFormat);
            s_rejectedVersion = feed.colormapVersion;
            return;
        }
    }
    if (upload_colormap_image(s, fmt, static_cast<uint32_t>(feed.colormapWidth), static_cast<uint32_t>(feed.colormapHeight), atlasBytes,
                              static_cast<VkDeviceSize>(atlasByteCount))) {
        s->colormapVersionImported = feed.colormapVersion;
        s->colormapShoreVersionImported = feed.shoreFieldVersion;
        s->colormapCookParams = params;
        s->colormapReady = true;
        write_descriptors(s);
        vlog("COLORMAP-BASE: cook unavailable, using raw atlas %dx%d format %u (version %llu).",
             feed.colormapWidth, feed.colormapHeight, feed.colormapVkFormat, static_cast<unsigned long long>(feed.colormapVersion));
    }
    // On failure the dummy stays bound (colormapReady=false) -> FS uses olive.
}

// The macro-colour cook, started once the mission's atlas, shore field, water level and map bounds are final (after the recipe build in
// primeMissionTerrainCache), so it runs beside the rest of the load instead of in front of the first frame. The job owns copies of every
// byte it reads and never touches the store; import_colormap computes the key from the inputs of that moment and takes the result only
// when the keys are equal, so a changed input costs the time of a normal cook and never a wrong picture.
struct EarlyColormapInputs {
    mc2terrain::SurfaceCookInput input;
    std::vector<uint8_t> atlas;
    std::vector<float> shore;
    uint32_t format = 0;
    std::string cacheDir;
};

std::optional<mc2terrain::EarlyCookResult> run_early_colormap(const EarlyColormapInputs& own, const std::atomic<bool>& cancel) {
    auto input = own.input;
    const uint64_t key = mc2terrain::packedSurfaceSourceHash(input, own.atlas, own.format);
    if (key == 0 || cancel.load()) return {};
    mc2terrain::EarlyCookResult result;
    result.key = key;
    if (auto packed = mc2terrain::loadCachedPackedSurface(own.cacheDir, key, input.srgb)) {
        result.packed = std::move(packed);
        return result;
    }
    std::vector<uint8_t> decoded;
    input.rgba = own.atlas;
    if (own.format == mc2terrain::ColormapAtlas::kBc7Unorm || own.format == mc2terrain::ColormapAtlas::kBc7Srgb) {
        decoded = mc2tex::decodeBc7(own.atlas, input.colorWidth, input.colorHeight);
        input.rgba = decoded;
    }
    const uint64_t source = mc2terrain::surfaceCookSourceHash(input);
    if (source == 0 || cancel.load()) return {};
    // The steps of resolveSurfaceAsset without the precooked candidate (a mission with one never starts early).
    auto cooked = mc2terrain::loadCachedSurfaceAsset(own.cacheDir, source);
    result.origin = "cache";
    if (!cooked) {
        cooked = mc2terrain::cookSurface(input, {&cancel, true});
        result.origin = "cooked";
        if (cooked && !cancel.load() && !own.cacheDir.empty() && mc2terrain::storeCachedSurfaceAsset(own.cacheDir, *cooked)) result.origin = "cooked+stored";
    }
    if (!cooked || cancel.load()) return {};
    cooked->sourceHash = key;
    result.colors.resize(cooked->macroColor.size());
    const uint32_t rows = cooked->height;
    constexpr uint32_t kBand = 64;
    std::atomic<uint32_t> next{0};
    const auto drain = [&] {
        for (uint32_t b; !cancel.load(std::memory_order_relaxed) && (b = next.fetch_add(1, std::memory_order_relaxed)) * kBand < rows;)
            pack_macro_rows(*cooked, input.srgb, result.colors.data(), b * kBand, std::min(rows, (b + 1) * kBand));
    };
    {
        std::vector<std::jthread> pool;
        const unsigned lanes = std::clamp(std::thread::hardware_concurrency(), 2u, 16u) - 1u;
        for (unsigned w = 1; w < lanes; ++w) pool.emplace_back([&] { mc2terrain::setCurrentThreadBelowNormal(); drain(); });
        drain();
    }
    if (cancel.load()) return {};
    // The packed entry is written here, beside the load (temporary file, then rename: a quit leaves no half file).
    mc2terrain::storeCachedPackedSurface(own.cacheDir, *cooked, input.srgb,
        {reinterpret_cast<const uint8_t*>(result.colors.data()), result.colors.size() * sizeof(uint32_t)});
    result.cooked = std::move(cooked);
    return result;
}

void start_early_colormap() {
    auto& slot = early_colormap_slot();
    slot.abandon();
    auto* fields = gos_TerrainFieldStore();
    Mc2TerrainTier1Feed feed{};
    if (!fields || !mc2_terrain_tier1_get_load_feed(&feed) || !feed.colormapBytes || feed.colormapVersion == 0) return;
    const auto& atlas = fields->colormapAtlas();
    if (atlas.version != feed.colormapVersion || !mc2terrain::surfaceMissionCook().empty()) return;
    auto own = std::make_shared<EarlyColormapInputs>();
    fill_macro_cook_input(own->input, feed, atlas, colormap_cook_params(feed));
    own->atlas = atlas.bytes;
    own->format = atlas.vkFormat;
    own->cacheDir = terrain_cache_dir();
    if (own->input.followCoast) {
        own->shore.assign(own->input.shore.begin(), own->input.shore.end());
        own->input.shore = own->shore;
    }
    slot.start([own](const std::atomic<bool>& cancel) { return run_early_colormap(*own, cancel); });
}

// ---------------------------------------------------------------------------
// CEMENT/ROAD atlas sub-slice: copy-once import of the GL cement/road overlay atlas
// (g_cementAtlasGLTex, runtime-assembled RGBA8, GL_REPEAT wrap) + a REPEAT sampler
// (binding 3), plus a map-load snapshot of the per-vertex cement-word SSBO (GL binding
// 25 -> here binding 4). REUSES the colormap copy-once primitive verbatim; the ONLY
// deltas are (a) a REPEAT (not CLAMP) sampler — cement tiles wrap via fract() UV — and
// (b) the extra cement-word SSBO snapshot fed to the FS's cement branch.
// ---------------------------------------------------------------------------

bool create_cement_sampler(TerrainIsland* s) {
    if (s->cementSamp) return true;
    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    mc2vk::infra::materialSampler(sci, mc2vk::infra::SamplerClass::Terrain);
    s->sampBias = sci.mipLodBias;
    sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;   // GL_LINEAR
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    // ★CEMENT: GL_REPEAT wrap (gos_terrain_indirect.cpp:1291-1292) — cement tiles wrap.
    // CEMENT-ARRAY-1: the shaders fract() the tile UV and sample a per-cell layer, so the sampler must CLAMP: with REPEAT the
    // bilinear footprint at u/v 0 or 1 wraps to the opposite edge texels (dark dotted seam on every cell border, found by the A/B).
    // CLAMP_TO_EDGE equals the old half-texel inset at lod 0.
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    return mc2vk::create(s->cementSamp, s->device, [&](auto* h) { return vkCreateSampler(s->device, &sci, nullptr, h); });
}

// 1x1 placeholder so binding 3 is ALWAYS a valid descriptor before the real atlas
// imports (cementReady stays false -> FS ignores the cement branch -> colormap base).
bool ensure_dummy_cement(TerrainIsland* s) {
    if (!create_cement_sampler(s)) return false;
    if (s->cementTexture) return true; // already bound
    const uint8_t px[4] = {128, 128, 128, 255}; // neutral grey; irrelevant (useCement=0)
    if (!upload_sampled_image_array(s, s->cementTexture,
                                    VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, px, sizeof(px))) return false;
    s->cementReady = false;
    return true;
}

// Copy-once import of the cement atlas from the terrain field store (RGBA8, the texels GL uploaded), again whenever the store's
// version changes (a per-mission rebuild). Fail-soft: on failure the dummy stays bound and the FS uses the colormap base.
void import_cement(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    if (!feed.cementAtlasRgba || feed.cementAtlasSide <= 0 || feed.cementAtlasVersion == 0) return;   // atlas not built yet
    if (feed.cementAtlasVersion == s->cementVersionImported && s->cementReady) return;              // already imported
    // CEMENT-ARRAY-1: one array layer per catalog cell (layer k == atlas cell k), no cell borders to bleed across.
    const std::vector<uint8_t> layers = mc2terrain::cementAtlasToLayers(feed.cementAtlasRgba, feed.cementAtlasSide,
                                                                        feed.cementGridSide, feed.cementLayerCount);
    if (layers.empty()) return;
    const uint32_t tile = static_cast<uint32_t>(feed.cementAtlasSide / feed.cementGridSide);
    const uint32_t count = static_cast<uint32_t>(feed.cementLayerCount);
    auto texture = mc2vk::getOrCreateEngineVulkanContext().textures().acquirePixels(tile, tile, VK_FORMAT_R8G8B8A8_UNORM,
        layers.data(), layers.size(), true, count, true);
    if (texture) {
        s->cementTexture = std::move(texture);
        s->cementVersionImported = feed.cementAtlasVersion;
        s->cementReady = true;
        write_descriptors(s);
        vlog("CEMENT/ROAD: imported the cement texture array %ux%ux%u from the terrain field store (version %llu).", tile, tile, count,
             static_cast<unsigned long long>(feed.cementAtlasVersion));
    }
    // On failure the dummy stays bound (cementReady=false) -> FS uses colormap base.
}

// TERRAIN-SHORELINE-V3: binding 14 is always a valid descriptor; the dummy reads as "no modulation" and the FS ignores it
// anyway while uT.shorelineHasMask is 0. Shares the colormap's linear clamp sampler (GL samples the mask the same way).
bool ensure_dummy_shore_mask(TerrainIsland* s) {
    if (!create_colormap_sampler(s)) return false;
    if (s->shoreMaskTexture) return true;
    const uint8_t px[4] = {0, 255, 255, 0};
    if (!upload_sampled_image(s, s->shoreMaskTexture, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, px, sizeof(px))) return false;
    s->shoreMaskReady = false;
    return true;
}

// Material weights share the macro atlas UV convention and clamp sampler.
bool ensure_dummy_materials(TerrainIsland* s) {
    if (!create_colormap_sampler(s)) return false;
    if (s->materialTexture) return true;
    const uint8_t rock[4] = {};
    return upload_sampled_image(s, s->materialTexture, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, rock, sizeof(rock));
}

// Binding 20 is always a valid descriptor; the dummy (no canopy) reads as no forest floor anywhere.
bool ensure_dummy_forest_mask(TerrainIsland* s) {
    if (!create_colormap_sampler(s)) return false;
    if (!s->shoreFoamTexture) {
        bool found = false;
        s->shoreFoamTexture = mc2vk::acquireShoreFoam(&found);
        if (!s->shoreFoamTexture) return false;
    }
    if (s->forestMaskTexture) return true;
    const uint8_t zero[1] = {};
    return upload_sampled_image(s, s->forestMaskTexture, VK_FORMAT_R8_UNORM, 1, 1, zero, sizeof(zero));
}

// Splat the mission's tree placements into the canopy-density mask (R8) over the colormap atlas extent; rebuilt when the
// trees or the atlas extent change. Canopy radius and grid are fixed: the mask is a soft blob field, not a per-tree footprint.
void import_forest_mask(TerrainIsland* s) {
    const auto* fields = gos_TerrainFieldStore();
    if (!fields || !(s->colormapCookParams[2] > 0.0f)) return;
    const std::array<float, 3> params{s->colormapCookParams[0], s->colormapCookParams[1], s->colormapCookParams[2]};
    if (fields->treeVersion() == s->forestTreeVersionImported && params == s->forestParamsImported) return;
    constexpr float kCanopyRadius = 70.0f;   // wu
    // A texel stays <= half the canopy radius on any map side: power-of-two edge covering the atlas extent, 1024..4096.
    const float extentWu = 1.0f / params[2];
    int kEdge = 1024;
    while (kEdge < 4096 && extentWu / static_cast<float>(kEdge) > kCanopyRadius * 0.5f) kEdge *= 2;
    std::vector<uint8_t> density;
    mc2terrain::splatForestMask(fields->treePositions(), params[0], params[1], 1.0f / params[2], kEdge, kEdge, kCanopyRadius, density);
    // r = every tree, g = leaf-shedding trees, b = needle trees, a = 1 - the wide splat of both.
    // Without the litter bit the two subsets are empty and the mask stays one channel.
    const bool species = !fields->leafTreePositions().empty() || !fields->coniferPositions().empty();
    std::vector<uint8_t> leafy, conifers, blown, all(species ? density.size() * 4 : 0);
    if (species) {
        constexpr float kLitterRadius = 90.0f;   // wu: the large oaks shade that far (as the grass thinning); half cover near 63
        constexpr float kLitterPeak = 0.80f;
        mc2terrain::splatForestMask(fields->leafTreePositions(), params[0], params[1], 1.0f / params[2], kEdge, kEdge, kLitterRadius, leafy, kLitterPeak);
        // Pines shed under their own crown only: a tighter, weaker splat, so a single one gets a ring and only a stand closes.
        mc2terrain::splatForestMask(fields->coniferPositions(), params[0], params[1], 1.0f / params[2], kEdge, kEdge, 45.0f, conifers, 0.60f);
        // a = how far leaves are blown (leaf trees only, about 2.5 crown radii), inverted: the one-channel mask then reads as none.
        mc2terrain::splatForestMask(fields->leafTreePositions(), params[0], params[1], 1.0f / params[2], kEdge, kEdge, 150.0f, blown);
        for (size_t i = 0; i < density.size(); ++i) {
            all[4 * i] = density[i]; all[4 * i + 1] = leafy[i]; all[4 * i + 2] = conifers[i]; all[4 * i + 3] = static_cast<uint8_t>(255 - blown[i]);
        }
    }
    const std::vector<uint8_t>& texels = species ? all : density;
    if (!upload_sampled_image(s, s->forestMaskTexture, species ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R8_UNORM, kEdge, kEdge, texels.data(), texels.size())) {
        vlog("FOREST_MASK: upload failed; no forest floor this mission.");
        s->forestTreeVersionImported = fields->treeVersion();   // latch: no per-frame retry or log spam until the trees or atlas change
        s->forestParamsImported = params;
        return;
    }
    s->forestTreeVersionImported = fields->treeVersion();
    s->forestParamsImported = params;
    vlog("FOREST_MASK: %zu trees splatted into %dx%d (canopy %.0f wu).", fields->treePositions().size() / 2, kEdge, kEdge, kCanopyRadius);
    write_descriptors(s);
}

// FOREST-FLOOR: the litter array (GroundRockLook bit 32768). Absent or still uploading -> the bit is cleared in the frame data.
void import_litter(TerrainIsland* s) {
    auto* fields = gos_TerrainFieldStore();
    const auto* litter = (fields && mc2::options::terrainImages()) ? &fields->litter() : nullptr;
    if (!litter || !litter->present()) {
        s->litterVersion = 0; s->litterPending = {};
        if (s->litterTexture) { s->litterTexture = {}; write_descriptors(s); }
        return;
    }
    if (litter->version == s->litterVersion) {
        if (s->litterPending && mc2vk::getOrCreateEngineVulkanContext().textures().ready(s->litterPending.get())) {
            s->litterTexture = std::move(s->litterPending);
            write_descriptors(s);
            vlog("FOREST_FLOOR: the litter array is resident and bound.");
        }
        return;
    }
    s->litterVersion = litter->version;
    s->litterTexture = {}; s->litterPending = {};
    write_descriptors(s);   // a refused array must not leave the last map's litter bound
    const uint32_t side = litter->side;
    RenderCore::TextureKey key;
    key.source = RenderCore::makeTextureSourceId("terrain-litter", "bc7-array", litter->version);
    key.format = litter->vkFormat; key.hints = gosHint_MipmapFilter0;
    if (auto tex = mc2vk::getOrCreateEngineVulkanContext().textures().acquireLazy(key, [&] { return litter->get(); }, {side, side, side, side}, litter->layers, true)) {
        fields->dropLitterImage();   // the upload owns the pixels from here; a late reader reads the files again
        s->litterPending = std::move(tex);
        vlog("FOREST_FLOOR: requested the litter array %ux%u x%u layers.", side, side, litter->layers);
    } else {
        vlog("FOREST_FLOOR: the litter array was refused; no litter.");
    }
}

void import_materials(TerrainIsland* s) {
    const auto* fields = gos_TerrainFieldStore();
    if (!fields) return;
    if (s->materialPending && mc2vk::getOrCreateEngineVulkanContext().textures().ready(s->materialPending.get())) {
        s->materialTexture = std::move(s->materialPending);   // the old texture retires through the residency service, no GPU idle
        write_descriptors(s);
    }
    const auto& surface = fields->surfaceAsset();
    const auto& types = fields->terrainTypes();
    const auto& control = fields->controlMap();
    const bool baseSame = fields->surfaceVersion() == s->materialSurfaceVersion && types.version == s->materialTypesVersion &&
                          control.version == s->materialControlVersion && g_terrainMaterialProfile == s->materialProfile;
    const uint64_t coverageVersion = gos_terrain_indirect_HardSurfaceVersion();
    static uint32_t slabObjects = 0;   // the outlines arrive when the mission has loaded: then lay the slab snow again
    if (slabObjects != mc2terrain::g_slabObjectVersion) { slabObjects = mc2terrain::g_slabObjectVersion; s->materialCoverageVersion = ~0ull; }
    // The same switch as fill_frame_ubo's bit 262144: without the drawing, no snow data under the paving. It can flip with the Rendering budget.
    const auto slabSnow = [&] { return s->snowLook && terrain_use_slang(mc2vk::getOrCreateEngineVulkanContext().shaderInt64Enabled()) && (mc2::options::groundLook() & 262144) != 0 && mc2::terrain::snowMeltLayer; };
    static bool slabSnowLaid = false;
    if (baseSame && slabSnow() != slabSnowLaid) { s->materialFinal.clear(); s->materialCoverageVersion = ~0ull; }   // lay everything again
    if (baseSame && coverageVersion == s->materialCoverageVersion) return;
    // Packed hits retain exactly these center/nearest samples; misses retain the full cook.
    // Always classify at this capped size so both paths produce identical material bytes.
    const uint32_t w = std::min(surface.width, 1024u);
    const uint32_t h = std::min(surface.height, 1024u);
    if (!baseSame || s->materialW != w || s->materialH != h) {
        const auto cook = [&](float snowNearTexels, const mc2terrain::SnowShape* shape = nullptr) {
            return mc2terrain::cookSurfaceMaterials(surface, types.texels, static_cast<uint32_t>(types.width),
                control.texels, static_cast<uint32_t>(control.width), w, h, g_terrainMaterialProfile == 1, snowNearTexels, shape);
        };
        s->snowLook = false;
        // MC2_SNOW_LOOK: only a map with painted snow (over 0.5 % of its ground) changes; 320 wu: how far painted shade looks for bright snow.
        // Without its detail layers (data/terrain_layers/snow_*_normal.ktx2) the look is white felt: then today's look stays.
        if (mc2::options::snowLook() && mc2::terrain::snowLayerBase < 0)
            vlog("SNOW_LOOK: off here (a map not looked at, or a snow layer is missing).");
        if (mc2::options::snowLook() && mc2::terrain::snowLayerBase >= 0 && !g_terrainBiomeActive && types.width > 1 && w > 0) {
            mc2terrain::SnowShape shape;
            shape.height = fields->height(); shape.heightSide = static_cast<uint32_t>(fields->mapSide());
            shape.span = static_cast<float>(types.width) * 128.0f;
            shape.waterLevel = s->openSeaLevel;
            float sx = 0, sy = 0, sz = 1;
            gos_GetTerrainLightDir(&sx, &sy, &sz);
            const float len = std::sqrt(sx * sx + sy * sy + sz * sz);
            if (len > 0.001f) { shape.sun[0] = sx / len; shape.sun[1] = sy / len; shape.sun[2] = sz / len; }
            float ground[3] = {0.24f, 0.23f, 0.17f};
            shape.ground = ground;
            const auto start = std::chrono::steady_clock::now();
            s->materialBase = cook(320.0f * static_cast<float>(w) / shape.span, &shape);
            vlog("SNOW_LOOK: cover laid out in %.0f ms, sun (%.3f, %.3f, %.3f), water %.1f.",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
                 shape.sun[0], shape.sun[1], shape.sun[2], shape.waterLevel);
            size_t snowTexels = 0;
            for (size_t i = 2; i < s->materialBase.size(); i += 4) snowTexels += s->materialBase[i] > 127;
            const double share = s->materialBase.empty() ? 0.0 : static_cast<double>(snowTexels) * 4.0 / static_cast<double>(s->materialBase.size());
            // Off where the look would take more pale paint off the ground than it lays snow on (thin frost the cook
            // does not count): that map keeps today's picture.
            s->snowLook = share > 0.005;
            s->snowGround = 0;   // the bare-ground colour, 10 bits a channel
            for (int k = 0; k < 3; ++k) s->snowGround |= static_cast<int>(std::clamp(ground[k], 0.0f, 1.0f) * 1023.0f + 0.5f) << (10 * k);
            vlog("SNOW_LOOK: painted snow on %.2f %% of the ground map: %s.", share * 100.0, s->snowLook ? "on" : "off");
        }
        if (!s->snowLook) s->materialBase = cook(0.0f);
        s->materialW = w; s->materialH = h;
        s->materialProfile = g_terrainMaterialProfile;
    }
    const auto& base = s->materialBase;
    const float span = s->colormapCookParams[2] > 0 ? 1.0f / s->colormapCookParams[2] : 0;
    // Composite the hard-surface coverage over texels [x0,x1) x [y0,y1) of the cached base weights.
    const auto composite = [&](uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1) {
        for (uint32_t y = y0; y < y1; ++y) for (uint32_t x = x0; x < x1; ++x) {
            const float wx = s->colormapCookParams[0] + (static_cast<float>(x)+0.5f) / w * span;
            const float wy = s->colormapCookParams[1] - (static_cast<float>(y)+0.5f) / h * span;
            const float coverage = gos_terrain_indirect_HardSurfaceCoverage(wx, wy);
            const size_t i = (static_cast<size_t>(y)*w+x)*4;
            for (size_t k=0;k<3;++k) s->materialFinal[i+k] = static_cast<uint8_t>(std::lround(base[i+k] * (1.0f-coverage)));
            s->materialFinal[i+3] = (std::max)(base[i+3], static_cast<uint8_t>(std::lround(coverage*255)));
        }
    };
    const auto dirty = gos_terrain_indirect::TakeHardSurfaceDirty();
    const bool incremental = baseSame && !base.empty() && s->materialFinal.size() == base.size();   // coverage-only change
    if (!base.empty() && !(incremental && !dirty.all)) {
        s->materialFinal.resize(base.size());
        composite(0, w, 0, h);
    } else if (incremental) {
        for (int r = 0; r < dirty.count; ++r) {
            const auto& q = dirty.rects[r];   // world rect {x0, y0, x1, y1}; invert the texel -> world map above
            const auto tx = [&](float wx) { return (wx - s->colormapCookParams[0]) / span * w - 0.5f; };
            const auto ty = [&](float wy) { return (s->colormapCookParams[1] - wy) / span * h - 0.5f; };
            const auto clampTo = [](float v, uint32_t hi) { return static_cast<uint32_t>(std::clamp(v, 0.0f, static_cast<float>(hi))); };
            if (!(span > 0)) break;
            composite(clampTo(std::floor(tx(q[0])), w), clampTo(std::ceil(tx(q[2])) + 1.0f, w),
                      clampTo(std::floor(ty(q[3])), h), clampTo(std::ceil(ty(q[1])) + 1.0f, h));
        }
    }
    slabSnowLaid = slabSnow();
    if (slabSnowLaid) {
        const auto start = std::chrono::steady_clock::now();
        float sx = 0, sy = 0, sz = 1;
        gos_GetTerrainLightDir(&sx, &sy, &sz);
        const float len = std::max(std::sqrt(sx * sx + sy * sy + sz * sz), 0.001f);
        mc2terrain::spreadPavingSnow(base, s->materialFinal, static_cast<int>(w), static_cast<int>(h), span,
                                     s->colormapCookParams[0], s->colormapCookParams[1], sx / len, sy / len, sz / len,
                                     mc2terrain::g_slabObjects);
        vlog("SNOW_LOOK: snow under paving spread in %.0f ms.",
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    // Coverage-only updates swap in once the new texture is resident; a new mission replaces it at once
    // (the previous texture retires through the residency service; no GPU idle).
    if (base.empty()) {
        s->materialTexture = {}; s->materialPending = {};   // discard the previous mission even when the cook fails
        ensure_dummy_materials(s);
    } else if (incremental) {
        auto texture = mc2vk::getOrCreateEngineVulkanContext().textures().acquirePixels(w, h, VK_FORMAT_R8G8B8A8_UNORM,
                                                                                         s->materialFinal.data(), s->materialFinal.size(), false);
        if (texture) s->materialPending = std::move(texture);
    } else {
        s->materialPending = {};
        s->materialTexture = {};
        if (!upload_sampled_image(s, s->materialTexture, VK_FORMAT_R8G8B8A8_UNORM, w, h,
                                  s->materialFinal.data(), s->materialFinal.size())) ensure_dummy_materials(s);
    }
    s->materialSurfaceVersion = fields->surfaceVersion();
    s->materialTypesVersion = types.version;
    s->materialControlVersion = control.version;
    s->materialCoverageVersion = coverageVersion;
    write_descriptors(s);
    vlog("MATERIALS: %s %ux%u semantic weights (%zu bytes).", incremental ? "patched" : "baked", w, h, s->materialFinal.size());
}

int32_t missionGroundMask(bool earth, bool sand) {
    const auto* fields = gos_TerrainFieldStore();
    if (!fields) return -1;
    const auto& baked = fields->bakedDetail();
    int mask = mc2::options::groundLook() & (255 | 512 | 1024 | 2048 | 4096 | 32768 | 65536 | 524288);
    if (mc2::options::terrainLadder(2)) mask |= 16384;   // no bit of this shader: the grass detail is compiled in or out, so a change must rebuild
    if (!earth) mask &= ~(512 | 2048);
    if (!sand && !(earth && mc2::options::terrainImages() && baked.present() && baked.layers == 13)) mask &= ~1024;
    if (mc2::options::wornLook() && mc2::options::terrainLadder(8) && !mc2::options::current().stockOverlayConcrete) mask |= mc2airfield::active() ? 8192 | 16777216 : 8192;
    if (mc2::options::roadLook() && !mc2terrain::roadTiles.empty()) mask |= mc2::options::kRoadAsphalt;
    // By mission name: the cover itself is laid out later; a map with too little painted snow leaves the frame's bit 256 unset.
    if (mc2::options::snowLook() && mc2::options::snowMap() && !g_terrainBiomeActive) mask |= 256 | (mc2::options::groundLook() & 262144);   // 262144: snow on paving and roads
    mc2::fmt::print_err("[GROUND_MASK v1] mask={} earth={} sand={}\n", mask, earth ? 1 : 0, sand ? 1 : 0);
    return mask;
}
// Copy-once import of the mission's shoreline mask sidecar from the terrain field store, again whenever its version changes.
// A mission without a sidecar keeps the dummy (pure elevation bands, as GL without one).
void import_shore_mask(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    const bool have = feed.shorelineMaskRgba && feed.shorelineMaskW > 0 && feed.shorelineMaskH > 0 && feed.shorelineMaskVersion != 0;
    auto& textures = mc2vk::getOrCreateEngineVulkanContext().textures();
    if (feed.shorelineMaskVersion == s->shoreMaskVersionImported && s->shoreMaskTexture) {
        s->shoreMaskReady = have && textures.ready(s->shoreMaskTexture.get());
        return;
    }
    const uint32_t zero = 0; // same absent-field representation as water
    const auto w = have ? static_cast<uint32_t>(feed.shorelineMaskW) : 1u;
    const auto h = have ? static_cast<uint32_t>(feed.shorelineMaskH) : 1u;
    s->shoreMaskReady = false;
    // Same bytes, format and key as water's mask: one service-owned GPU image.
    if (!upload_sampled_image(s, s->shoreMaskTexture, VK_FORMAT_R8G8B8A8_UNORM, w, h,
                              have ? static_cast<const void*>(feed.shorelineMaskRgba) : &zero, static_cast<VkDeviceSize>(w) * h * 4u)) {
        s->shoreMaskReady = false;
        vlog("SHORELINE: shoreline mask %ux%u upload failed; bands draw unmodulated.", w, h);
        return; // retain old descriptor, disable its use, retry next frame
    }
    s->shoreMaskVersionImported = feed.shorelineMaskVersion;
    s->shoreMaskReady = have && textures.ready(s->shoreMaskTexture.get());
    vlog("SHORELINE: mask %ux%u version=%llu mask_handle=%u.", w, h,
         static_cast<unsigned long long>(feed.shorelineMaskVersion), s->shoreMaskTexture.get().raw());
    write_descriptors(s);
}

// ---------------------------------------------------------------------------
// VK-TERRAIN-DETAIL: 2D_ARRAY sampled-image uploader (RGBA8, all layers at level 0).
// Mirrors upload_sampled_image but with arrayLayers=layerCount and a 2D_ARRAY view.
// `bytes` is tightly packed layer-major (layer0 WxH RGBA8, then layer1, ...), exactly
// what glGetTexImage(GL_TEXTURE_2D_ARRAY, level0) returns.
bool upload_sampled_image_array(TerrainIsland* s, mc2vk::ResidentTextureRef& outTexture,
                                VkFormat fmt, uint32_t width, uint32_t height, uint32_t layers,
                                const void* bytes, VkDeviceSize byteCount) {
    auto texture=mc2vk::getOrCreateEngineVulkanContext().textures().acquirePixels(width,height,fmt,bytes,static_cast<size_t>(byteCount),false,layers,true);
    if (!texture) return false;
    outTexture=std::move(texture); return true;
}

bool create_matnormal_sampler(TerrainIsland* s) {
    if (s->matNormalSamp) return true;
    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    mc2vk::infra::materialSampler(sci, mc2vk::infra::SamplerClass::Terrain);
    s->sampBias = sci.mipLodBias;
    sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;   // GL_LINEAR (mag)
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    // GL_REPEAT wrap (gameos_graphics.cpp:2174-2175) — material detail normals tile.
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.maxLod = VK_LOD_CLAMP_NONE;  // both imports are mip-complete; the explicit-gradient detail taps pick the level
    return mc2vk::create(s->matNormalSamp, s->device, [&](auto* h) { return vkCreateSampler(s->device, &sci, nullptr, h); });
}

// 1x1x1 flat-normal placeholder so binding 6 is ALWAYS a valid descriptor before the
// real array imports (matNormalReady stays false -> FS uses macro-slope-only normal).
bool ensure_dummy_matnormal(TerrainIsland* s) {
    if (!create_matnormal_sampler(s)) return false;
    if (s->matNormalTexture) return true;
    const uint8_t px[4] = {128, 128, 255, 255}; // (0,0,1) tangent-space flat normal
    if (!upload_sampled_image_array(s, s->matNormalTexture,
                                    VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, px, sizeof(px))) return false;
    s->matNormalReady = false;
    s->matNormalLayers = 1;
    return true;
}

// The terrain detail-normal array, layers 0-5 (the only ones terrain_tier1.frag samples). Preferred: the cooked BC7 layers with
// their authored mip chains from the field store. Otherwise a copy-once import of the slot textures' own texels (RGBA8, mips built
// at upload), again whenever the slot set is rebuilt. Absent optional slots get the flat normal, as in GL's array.
// Fail-soft: a slot that is not RGBA8 at slot 0's size is rejected with a log line and the dummy stays bound.
void import_matnormal(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    if(!mc2::options::terrainImages()) return; // Low/Potato keep the flat-normal placeholder.
    auto* fields = gos_TerrainFieldStore();
    if (fields && fields->materialNormals().present()) {
        const auto& cooked = fields->materialNormals();
        // Latch the version once tried, but keep falling through to the slot-texture import when the cooked array is not the live one
        // (refused, or the fallback is still Pending): returning here would leave the placeholder bound for good.
        if (s->matNormalReady && cooked.version == s->matNormalCookedImported) return;
        const bool cookedTried = cooked.version == s->matNormalCookedVersion;
        s->matNormalCookedVersion = cooked.version;
        const uint32_t side = cooked.side;
        RenderCore::TextureKey key;
        key.source = RenderCore::makeTextureSourceId("terrain-detail-normals", "bc7-array", cooked.version);
        key.format = cooked.vkFormat; key.hints = gosHint_MipmapFilter0;
        if (cookedTried) {
            // already refused at this version: straight to the slot-texture import below
        } else if (auto tex = mc2vk::getOrCreateEngineVulkanContext().textures().acquireLazy(key, [&] { return cooked.get(); }, {side, side, side, side}, cooked.layers, true)) {
            fields->dropMaterialNormalsImage();   // the upload owns the pixels from here; a late reader reads the files again
            s->matNormalTexture = std::move(tex);
            s->matNormalCookedImported = cooked.version;
            s->matNormalLayers = cooked.layers;
            s->cliffDisplacementFlat = cooked.cliffDisplacementFlat;
            s->matNormalReady = true;
            s->matNormalVersionImported = 0;   // a later map without the cooked layers imports its slot textures again
            write_descriptors(s);
            vlog("VK-TERRAIN-DETAIL: imported the cooked detail-normal array %ux%u x%u layers, %d mips (vkFormat %u).",
                 side, side, cooked.layers, cooked.mipCount, cooked.vkFormat);
            return;
        }
        if (!cookedTried)
            vlog("VK-TERRAIN-DETAIL: the cooked detail-normal array was refused; importing the slot textures.");
    } else {
        s->matNormalCookedVersion = 0;
        s->matNormalCookedImported = 0;
    }
    const uint64_t version = feed.matNormalVersion;
    if (version == 0) return;                        // array not built yet -> macro-slope only
    if (version == s->matNormalVersionImported && s->matNormalReady) return; // already imported
    if (version == s->matNormalVersionRejected) return;
    constexpr uint32_t kSlots = 6;
    GosTexels slots[kSlots];
    for (uint32_t i = 0; i < kSlots; ++i) {
        if (feed.matNormalHandles[i] == 0) continue;   // 0 = the invalid gos handle
        slots[i] = gos_GetTextureTexels(feed.matNormalHandles[i]);
        if (slots[i].status == GosTexels::Status::Pending) return;   // retried next frame
    }
    const uint32_t w = slots[0].width, h = slots[0].height;
    const size_t layerBytes = static_cast<size_t>(w) * h * 4u;
    for (uint32_t i = 0; i < kSlots; ++i) {
        const bool absent = feed.matNormalHandles[i] == 0;
        if (absent && i >= 5) continue;            // GL requires slots 0-4 only
        if (absent || slots[i].status != GosTexels::Status::Ready || slots[i].vkFormat != mc2tex::kVkFormatRgba8Unorm ||
            slots[i].width != w || slots[i].height != h || w == 0 || h == 0 || !slots[i].bytes ||
            slots[i].bytes->size() != layerBytes) {
            vlog("VK-TERRAIN-DETAIL: detail-normal slot %u rejected (%ux%u fmt=%u, slot 0 %ux%u); macro slope only.",
                 i, slots[i].width, slots[i].height, slots[i].vkFormat, w, h);
            s->matNormalVersionRejected = version;
            return;
        }
    }
    std::vector<uint8_t> px(layerBytes * kSlots);
    for (uint32_t i = 0; i < kSlots; ++i) {
        uint8_t* dst = px.data() + static_cast<size_t>(i) * layerBytes;
        if (slots[i].bytes) {
            // The slot texels are the TGA's own bytes (B, G, R, A); the shader reads .rgb as the normal's x, y, z.
            std::memcpy(dst, slots[i].bytes->data(), layerBytes);
            for (size_t t = 0; t < layerBytes; t += 4) std::swap(dst[t], dst[t + 2]);
        } else {
            for (size_t t = 0; t < layerBytes; t += 4) { dst[t] = 128; dst[t + 1] = 128; dst[t + 2] = 255; dst[t + 3] = 255; }
        }
    }
    if (auto tex = mc2vk::getOrCreateEngineVulkanContext().textures().acquirePixels(w, h, VK_FORMAT_R8G8B8A8_UNORM, px.data(), px.size(),
                                                                                   true, kSlots, true)) {
        s->matNormalTexture = std::move(tex);
        s->matNormalVersionImported = version;
        s->matNormalLayers = kSlots;
        s->matNormalCookedImported = 0;
        s->cliffDisplacementFlat = mc2terrain::flatCliffSlots(px, layerBytes);
        s->matNormalReady = true;
        write_descriptors(s);
        vlog("VK-TERRAIN-DETAIL: imported the detail-normal array %ux%u x%u layers from the slot textures.", w, h, kSlots);
    }
    // On failure the dummy stays bound (matNormalReady=false) -> FS uses macro-slope only.
}

// TERRAIN-BAKE: the baked ground-detail array (grass L, dirt L, rock L, forest L, grass H, dirt H), BC7 with its authored mips. Absent -> the
// shader keeps the old taps (UBO bakedDetail 0).
void import_baked_detail(TerrainIsland* s) {
    auto* fields = gos_TerrainFieldStore();
    const auto* baked = (fields && mc2::options::terrainImages()) ? &fields->bakedDetail() : nullptr;
    if (!baked || !baked->present()) {
        if (s->bakedDetailReady) { s->bakedDetailReady = false; s->bakedDetailVersion = 0; s->bakedDetailTexture = {}; write_descriptors(s); }
        return;
    }
    if (baked->version == s->bakedDetailVersion) return;
    s->bakedDetailVersion = baked->version;   // latched: a refused array is not retried every frame
    const uint32_t side = baked->side;
    RenderCore::TextureKey key;
    key.source = RenderCore::makeTextureSourceId("terrain-baked-detail", "bc7-array", baked->version);
    key.format = baked->vkFormat; key.hints = gosHint_MipmapFilter0;
    if (auto tex = mc2vk::getOrCreateEngineVulkanContext().textures().acquireLazy(key, [&] { return baked->get(); }, {side, side, side, side}, baked->layers, true)) {
        fields->dropBakedDetailImage();   // the upload owns the pixels from here; a late reader reads the files again
        s->bakedDetailTexture = std::move(tex);
        s->bakedDetailReady = true;
        s->bakedEarthBase = baked->layers == 13 ? 10 : -1;
        write_descriptors(s);
        vlog("VK-TERRAIN-BAKE: imported the baked ground-detail array %ux%u x%u layers, %d mips.", side, side, baked->layers, baked->mipCount);
    } else {
        s->bakedDetailReady = false;
        vlog("VK-TERRAIN-BAKE: the baked ground-detail array was refused; the shader keeps the old taps.");
    }
}

// Copy the store's cement words into the VK-owned buffer when the feed version changes
// (map load), mirroring snapshot_height. A map without words gets an all-zero field.
// Publishes the records and the atlas together: both are built aside, and the old ones stay bound if either cannot be made. The old
// buffer retires on the open-frame ticket and the old image through the residency service, so frames in flight keep reading them.
static bool publish_hard_field(TerrainIsland* s, const mc2hard::GpuImage& pack) {
    mc2vk::ResidentTextureRef atlas;
    if (!upload_sampled_image(s, atlas, VK_FORMAT_R8_UNORM, pack.atlasSide, pack.atlasSide, pack.atlas.data(), pack.atlas.size())) return false;
    const VkDeviceSize bytes = pack.words.size() * sizeof(uint32_t);
    mc2vk::OwnedBuffer fresh;
    if (!replace_host_buffer(s, fresh, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "terrain.hardRecordBuf")) return false;
    void* p = nullptr;
    if (vmaMapMemory(s->allocator, fresh.allocation(), &p) != VK_SUCCESS) return false;
    std::memcpy(p, pack.words.data(), static_cast<size_t>(bytes));
    vmaUnmapMemory(s->allocator, fresh.allocation());
    if (s->hardRecordBuf) mc2vk::getOrCreateEngineVulkanContext().retire(std::move(s->hardRecordBuf), s->hardRecordBytes);
    s->hardRecordBuf = std::move(fresh);
    s->hardRecordBytes = bytes;
    s->hardAtlasTexture = std::move(atlas);
    write_descriptors(s);
    return true;
}

// Binding 31 and 32 are always valid descriptors: invalid records and a 1x1 zero image until a field is published.
bool ensure_dummy_hard_field(TerrainIsland* s) {
    if (!create_colormap_sampler(s)) return false;
    if (s->hardRecordBuf && s->hardAtlasTexture) return true;
    return publish_hard_field(s, mc2hard::GpuImage{});
}

// Whole-field upload on a version change: an edit is rare, so no region copies.
bool snapshot_hard_field(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    if (feed.hardFieldVersion == s->hardFieldVersionCopied && s->hardRecordBuf && s->hardAtlasTexture) return true;
    mc2hard::GpuImage pack = feed.hardField ? mc2hard::packForGpu(*feed.hardField) : mc2hard::GpuImage{};
    if (!publish_hard_field(s, pack)) {
        // A field that cannot be made is bound as invalid, never half of it.
        pack = mc2hard::GpuImage{};
        if (!publish_hard_field(s, pack)) { vlog("HARD_FIELD_GPU: upload failed; the previous field stays bound."); return false; }
    }
    s->hardFieldVersionCopied = feed.hardFieldVersion;
    vlog("HARD_FIELD_GPU: records_bytes=%zu atlas_side=%u atlas_bytes=%zu version=%llu", pack.words.size() * sizeof(uint32_t), pack.atlasSide,
         pack.atlas.size(), static_cast<unsigned long long>(feed.hardFieldVersion));
    return true;
}

bool snapshot_cement(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    snapshot_hard_field(s, feed);   // every caller of this runs once per load and per frame, so the field follows the same cadence
    if (feed.cementBytes == 0) return false;  // no map yet
    if (feed.cementVersion == s->cementVersionCopied && s->cementWordsReady) return true;
    // Ensure capacity (grow-only, like the height buffer).
    if (!s->cementBuf || static_cast<VkDeviceSize>(feed.cementBytes) > s->cementCapBytes) {
        const VkDeviceSize cap = std::bit_ceil(static_cast<uint64_t>(feed.cementBytes) + feed.cementBytes / 4 + 4096);
        if (!replace_host_buffer(s, s->cementBuf, cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "terrain.cementBuf"))
            return false;
        s->cementCapBytes = cap;
        s->cementVersionCopied = UINT64_MAX; // force re-snapshot into the new buffer
        write_descriptors(s);
    }
    // VK-TERRAIN-FENCE-DEFER-1: single-instance rare rewrite (map-load version bump)
    // — device-idle before writing in place (see snapshot_height).
    if (s->cementVersionCopied != UINT64_MAX &&
        !replace_host_buffer(s, s->cementBuf, s->cementCapBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "terrain.cementBuf")) return false;
    write_descriptors(s);
    void* p = nullptr;
    if (vmaMapMemory(s->allocator, s->cementBuf.allocation(), &p) != VK_SUCCESS) return false;
    // The descriptor spans the grow-only allocation. Clear the unused road plane
    // too when an edit/load publishes only cement, so old art cannot survive it.
    std::memset(p, 0, static_cast<size_t>(s->cementCapBytes));
    if (feed.cementCpu) std::memcpy(p, feed.cementCpu, static_cast<size_t>(feed.cementBytes));
    const size_t plane = static_cast<size_t>(feed.mapSide) * feed.mapSide;
    const bool both = feed.cementCpu && feed.cementBytes >= 2 * plane * sizeof(uint32_t);
    const bool snow = both && (mc2::options::current().groundRockLook & 262144) != 0;
    const bool asphalt = both && mc2terrain::roadTiles.size() == plane;
    std::span words(static_cast<uint32_t*>(p), both ? 2 * plane : 0);
    std::vector<uint8_t> art;
    if ((snow || asphalt) && feed.cementAtlasRgba && feed.cementAtlasSide > 0)
        art = mc2terrain::roadArtSides(std::span(feed.cementAtlasRgba, static_cast<size_t>(feed.cementAtlasSide) * feed.cementAtlasSide * 4),
                                      feed.cementAtlasSide, feed.cementGridSide, feed.cementLayerCount);
    s->hasAsphalt = asphalt && mc2terrain::markAsphalt(words, feed.mapSide, mc2terrain::roadTiles, art);
    if (asphalt) {
        size_t runway = 0, painted = 0, count[3] = {};
        for (size_t i = 0; i < plane; ++i) {
            const uint32_t layer = words[i] & 0xffffu, road = words[plane + i];
            runway += mc2terrain::roadTiles[i] == mc2terrain::RoadTile::Runway;
            painted += (words[i] & 0xc0000000u) == 0x80000000u && layer < art.size() && art[layer];
            for (int b = 0; b < 3; ++b) count[b] += (road >> (23 + b)) & 1u;
        }
        vlog("ROAD_LOOK: %zu runway tiles, %zu paving tiles with a painted street; worn: %zu decals, %zu overlays, %zu streets", runway, painted, count[0], count[1], count[2]);
    }
    if (snow) {
        const auto ends = mc2terrain::markRoadEnds(words, feed.mapSide, art, mc2terrain::g_slabObjects);
        std::string list;
        for (const auto& e : ends) {
            const float x = (e[0] + 0.5f) * 128.0f - feed.halfMap, y = feed.halfMap - (e[1] + 0.5f) * 128.0f;
            list += " (" + std::to_string(static_cast<int>(x)) + "," + std::to_string(static_cast<int>(y)) + "," + "NSWE"[e[2]] + ")";
        }
        vlog("SNOW_LOOK: %zu road ends in open ground:%s", ends.size(), list.c_str());
        int layers = 0, sideCount = 0;
        for (const uint8_t a : art) { layers += (a & 15) != 0; sideCount += std::popcount(static_cast<unsigned>(a & 15)); }
        vlog("SNOW_LOOK: road art (atlas one texel in from each side, luma under 100): %d sides on %d of %zu layers", sideCount, layers, art.size());    }
    vmaUnmapMemory(s->allocator, s->cementBuf.allocation());
    s->cementVersionCopied = feed.cementVersion;
    s->cementWordsReady = true;
    return true;
}

static bool uploadHeadland(TerrainIsland* s, const mc2::cliff::Asset& a) {
    using namespace mc2::cliff;
    static_assert(sizeof(Record) == sizeof(TerrainPatchConstants) &&
                  offsetof(Record, visualMode) == offsetof(TerrainPatchConstants, visualMode));
    static_assert(sizeof(Draw) == sizeof(VkDrawIndexedIndirectCommand));
    const auto stream = pack(a);
    s->cliffCommands = stream.commands;
    s->cliffStripCommands = stream.stripCommands;
    s->cliffIndices = stream.indices;
    s->cliffBytes = stream.bytes.size();
    s->cliffItems = stream.items;
    // Device-local memory the CPU cannot see, filled through a staging buffer. A host-writable request lands in the 256 MiB
    // bar window on a card without resizable BAR, and in system memory once that is full: every cliff vertex then crosses
    // the bus each frame. The shader's float4 reads require 16-byte alignment even if the driver's index alignment is 4.
    const VkBufferUsageFlags use = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
        VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    mc2vk::OwnedBuffer stage;
    if (!stage.createFilled(s->allocator, s->device, stream.bytes.data(), s->cliffBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "terrain.headland.stage") ||
        !s->cliffBuffer.createDeviceLocal(s->allocator, s->device, s->cliffBytes, use, "terrain.headland", -1, -1, 16)) return false;
    if (!mc2vk::submitOneShot(mc2vk::getOrCreateEngineVulkanContext(), [&](VkCommandBuffer cb) {
            const VkBufferCopy copy{0, 0, s->cliffBytes};
            vkCmdCopyBuffer(cb, stage.get(), s->cliffBuffer.get(), 1, &copy);
            const VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }, "headland_upload")) { s->cliffBuffer.reset(); return false; }
    vlog("HEADLAND: cliff buffer %.1f MB, device local", s->cliffBytes / 1048576.0);

    // Level-major arrays. The headland's own layers keep 2048; the further assets' charts (two layers each, eight or sixteen
    // when paged) lie in their own array and start at mip `drop`.
    const auto upload = [&](const char* name, unsigned drop, unsigned layers, const auto& add) {
        auto image = std::make_shared<RenderCore::KtxImage>();
        image->width = image->height = 2048 >> drop;
        image->vkFormat = VK_FORMAT_BC7_UNORM_BLOCK;
        image->isCompressed = true;
        image->blockSizeBytes = 16;
        image->mipCount = 12 - drop;
        for (unsigned i = drop; i < 12; ++i) {
            image->mipByteOffsets.push_back(image->pixels.size());
            add(image->pixels, i);
        }
        RenderCore::TextureKey key;
        key.source = RenderCore::makeTextureSourceId("terrain", name,
            RenderCore::textureContentHash(image->pixels.data(), image->pixels.size()));
        key.format = image->vkFormat;
        key.hints = gosHint_MipmapFilter0;
        const uint16_t side = uint16_t(2048 >> drop);
        return mc2vk::getOrCreateEngineVulkanContext().textures().acquire(
            key, std::move(image), {side, side, side, side}, layers, true);
    };
    // A cliff that stands in for the headland draws none of the headland's own chart and scan photos: only the last layer
    // (the tiling rock photo) goes up. The shaders keep asking for layer 8; an array clamps the layer to its last one.
    const unsigned first = a.replaced() ? a.layers - 1 : 0, kept = a.layers - first;
    s->cliffTiles = upload("headland.r5", 0, kept, [&](auto& out, unsigned i) {
        size_t at = 0;
        for (unsigned m = 0; m < i; ++m) at += levelBytes(m, a.layers);
        out.insert(out.end(), a.tiles.begin() + at + levelBytes(i, first), a.tiles.begin() + at + levelBytes(i, a.layers));
    });
    if (a.extra.empty()) return static_cast<bool>(s->cliffTiles);
    unsigned layers = 0;
    for (const auto& e : a.extra) layers += 2*static_cast<unsigned>(e->tiles.size() / chartBytes(2));
    s->cliffCharts = upload("cliff.charts", a.drop, layers, [&](auto& out, unsigned i) {
        for (const auto& e : a.extra) {
            const size_t pages = e->tiles.size() / chartBytes(2);
            size_t at = 0;
            for (unsigned m = 0; m < i; ++m) at += levelBytes(m) * pages;
            out.insert(out.end(), e->tiles.begin() + at, e->tiles.begin() + at + levelBytes(i) * pages);
        }
    });
    return s->cliffTiles && s->cliffCharts;
}

static bool prepareHeadland(TerrainIsland* s, const Mc2TerrainTier1Feed& feed, const std::shared_ptr<const mc2::cliff::Asset>& asset) {
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    if (s->headland.owner_before(asset) || asset.owner_before(s->headland)) {
        if (s->cliffBuffer) ctx.retire(std::move(s->cliffBuffer), s->cliffBytes);
        s->cliffTiles = {};
        s->cliffCharts = {};
        s->cliffItems.clear();
        s->cliffExtra.clear();
        s->cliffUploaded = false;
        s->headland = asset;
        s->cliffList = asset && !asset->extra.empty();
        if (s->cliffSurface) s->visualHeightReady = false;
        if (!asset) return false;
        if (!s->scans.ready(s->cliffList, bool(s->depthPipe), s->planar, bool(s->sunPipe))) {
            vlog("HEADLAND: missing cliff pipeline, keeping terrain");
            return false;
        }
        s->cliffUploaded = uploadHeadland(s, *asset);
        if (!s->cliffUploaded) vlog("HEADLAND: upload failed, keeping terrain");
    }
    if (!asset || !feed.visualHeightCpu || !s->cliffUploaded || !s->cliffBuffer.deviceAddress() || !s->concreteDetailSamp || !s->colormapSamp ||
        mc2vk::infra::materialBiasStale(s->sampBias) ||
        !s->cliffTiles.view() || !ctx.textures().ready(s->cliffTiles.get()) ||
        (s->cliffList && (!s->cliffCharts.view() || !ctx.textures().ready(s->cliffCharts.get()))) ||
        (s->planar && !asset->drawable.load())) return false;
    s->cliffHead = !asset->replaced() && mc2::cliff::visible(feed.worldToClipGL);
    // Each further asset is culled once as a whole and picks its level by the camera's distance to its box; only the parts of
    // an asset in view are then culled by their own boxes.
    std::array<unsigned, mc2::cliff::maxEntries> want{};
    for (size_t k = 0; k < asset->extra.size(); ++k) {
        const auto& box = asset->extra[k]->box;
        want[k] = mc2::cliff::boxVisible(feed.worldToClipGL, box)
            ? mc2::cliff::boxLevel(box, -feed.cameraPosMC2[0], feed.cameraPosMC2[2], feed.cameraPosMC2[1]) : mc2::cliff::levels;
    }
    s->cliffExtra.clear();
    for (const auto& it : s->cliffItems)
        if (it.level == want[it.asset] && mc2::cliff::boxVisible(feed.worldToClipGL, it.box))
            s->cliffExtra.push_back(it.record);
    s->cliffVisible = s->cliffHead || !s->cliffExtra.empty();
    s->cliffLevel = mc2::cliff::level(-feed.cameraPosMC2[0]+60.f, feed.cameraPosMC2[2]-825.f, feed.cameraPosMC2[1]-520.f);
    return true;
}

// VK-TERRAIN-VISUALDISPLACE-FAR-1: copy the store's 4x visual-heightfield bake (the GL
// binding-26 bytes) into the VK-owned buffer when the feed version changes. Version-gated
// mission-load copy, mirroring snapshot_cement — the
// bake is uploaded once per mission (gos_TerrainLodChunk_UploadVisualHeightFull), so
// this is a cheap no-op on every other frame. Fail-soft: on any failure
// visualHeightReady stays false -> UBO visualMode forced 0 -> VS draws undisplaced.
static bool copyVisualHeight(TerrainIsland* s, const Mc2TerrainTier1Feed& feed, const mc2::cliff::Asset* asset) {
    if (!feed.visualHeightCpu || !feed.waterShoreCellsCpu || feed.visualHeightBytes == 0) return false;
    // Planes: [V*V visual][2*V*V shore][(V+2)^2 filtered heights][2*V*V fine gradients][4*V*V the coast for the surf].
    const int side = feed.visualSide;
    if (side < 2 || feed.visualHeightBytes != static_cast<uint64_t>(side) * static_cast<uint64_t>(side) * sizeof(float)) return false;
    if (!terrain_fine_height::vertexReadsInsideApron(feed.mapSide, side)) return false;   // the vertex shader has no bounds test on the apron
    const VkDeviceSize filteredBytes = static_cast<VkDeviceSize>(terrain_fine_height::apronCount(side) * sizeof(float));
    const VkDeviceSize gradientOffset = 3 * static_cast<VkDeviceSize>(feed.visualHeightBytes) + filteredBytes;
    const VkDeviceSize surfOffset = gradientOffset + 2 * static_cast<VkDeviceSize>(feed.visualHeightBytes);   // shore_surf.slang ssShore indexes it
    const VkDeviceSize cliffOffset = surfOffset + 4 * static_cast<VkDeviceSize>(feed.visualHeightBytes);
    const VkDeviceSize bytes = cliffOffset + (asset ? (asset->surface.size() + asset->table.size())*sizeof(float) : 0);
    const gosPostProcess* pp = getGosPostProcess();
    const float waterLevel = pp ? pp->getWaterElevation() : -1e30f;
    // A different provider can reuse the parent bake. Its appended chart
    // is stale until we have copied it to a fresh buffer as well.
    if (bool(asset) == bool(s->cliffSurface) && feed.visualHeightVersion == s->visualHeightVersionCopied &&
        s->visualHeightReady && waterLevel == s->surfShoreLevel) return true;
    // Ensure capacity (grow-only, like the cement buffer).
    if (!s->visualHeightBuf || bytes > s->visualHeightCapBytes) {
        const VkDeviceSize cap = std::bit_ceil(static_cast<uint64_t>(bytes + bytes / 4 + 4096));
        if (!replace_host_buffer(s, s->visualHeightBuf, cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "terrain.visualHeightBuf"))
            return false;
        s->visualHeightCapBytes = cap;
        s->visualHeightVersionCopied = UINT64_MAX; // force re-snapshot into the new buffer
        write_descriptors(s);
    }
    // VK-TERRAIN-FENCE-DEFER-1: single-instance rare rewrite (once-per-mission bake)
    // — device-idle before writing in place (see snapshot_height).
    if (s->visualHeightVersionCopied != UINT64_MAX &&
        !replace_host_buffer(s, s->visualHeightBuf, s->visualHeightCapBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "terrain.visualHeightBuf")) return false;
    write_descriptors(s);
    void* p = nullptr;
    s->visualHeightReady = false;
    if (vmaMapMemory(s->allocator, s->visualHeightBuf.allocation(), &p) != VK_SUCCESS) return false;
    std::memcpy(p, feed.visualHeightCpu, static_cast<size_t>(feed.visualHeightBytes));
    std::memcpy(static_cast<char*>(p) + feed.visualHeightBytes, feed.waterShoreCellsCpu,
                static_cast<size_t>(2 * feed.visualHeightBytes));
    // The fragment indexes this plane at 3*V*V, so it must sit right after the shore planes (visualHeightBytes == V*V*4, gos_terrain_lod_chunk_feed.cpp).
    std::vector<float> filtered(terrain_fine_height::apronCount(side));
    terrain_fine_height::bake(feed.visualHeightCpu, side, filtered.data(), asset);
    std::memcpy(static_cast<char*>(p) + 3 * static_cast<size_t>(feed.visualHeightBytes), filtered.data(), static_cast<size_t>(filteredBytes));
    {
        MC2_LOAD_SCOPE("cook.terrain.fineGradients");
        terrain_fine_height::bakeGradients(filtered.data(), side,
                                          static_cast<float*>(p) + gradientOffset / sizeof(float));
    }
    {
        MC2_LOAD_SCOPE("cook.terrain.surfShore");
        const auto shore = mc2::surfshore::build({feed.visualHeightCpu, static_cast<size_t>(side) * side}, side, waterLevel, feed.halfMap);
        std::memcpy(static_cast<char*>(p) + surfOffset, shore.data(), shore.size() * sizeof(shore[0]));
    }
    s->cliffSurface = 0;
    if (asset) {
        const size_t surface = asset->surface.size()*sizeof(float);
        std::memcpy(static_cast<char*>(p)+cliffOffset, asset->surface.data(), surface);
        std::memcpy(static_cast<char*>(p)+cliffOffset+surface, asset->table.data(), bytes-cliffOffset-surface);
        s->cliffSurface = static_cast<int32_t>(cliffOffset/sizeof(float));
    }
    vmaUnmapMemory(s->allocator, s->visualHeightBuf.allocation());
    s->surfShoreLevel = waterLevel;
    s->visualHeightVersionCopied = feed.visualHeightVersion;
    s->visualHeightReady = true;
    static bool s_first = false;
    if (!s_first) {
        vlog("VK-TERRAIN-VISUALDISPLACE-FAR-1: snapshotted the visual-height bake "
             "(V=%d bytes=%llu ver=%llu); VK far bands now Z-swap like GL mode 2.",
             feed.visualSide, static_cast<unsigned long long>(feed.visualHeightBytes),
             static_cast<unsigned long long>(feed.visualHeightVersion));
        s_first = true;
    }
    return true;
}

// ---------------------------------------------------------------------------
bool snapshot_visual_height(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    if (!s->cliffLayout) return copyVisualHeight(s, feed, nullptr);
    const auto asset = mc2::cliff::current.load();
    const bool ready = prepareHeadland(s, feed, feed.mapSide == 100 ? asset : nullptr) &&
                       copyVisualHeight(s, feed, asset.get());
    const bool copied = ready || copyVisualHeight(s, feed, nullptr);
    if (!copied) s->visualHeightReady = false;
    if (ready != s->cliffReady) {
        s->cliffReady = ready;
        write_descriptors(s);
    }
    if (asset && !s->planar) asset->drawable.store(ready);
    return copied;
}

// Shadow maps the terrain samples: the static sun map (binding 5), the single dynamic map (binding 7) and the cascades (bindings 8, 9). All of them
// are the VK shadow island's images; this island only owns 1x1 dummies that keep each binding valid before the first product.
// ---------------------------------------------------------------------------

// Depth-COMPARE sampler: compareOp=LESS_OR_EQUAL, LINEAR HW PCF, CLAMP_TO_BORDER
// white=1.0 (out-of-map -> lit). Mirrors GL sampler2DShadow.


// A D32 depth-compare image of `dim` texels for one binding's dummy (static: shadowImg/View/Dim, dynamic: dynShadow*), idempotent when unchanged.
// Left in DEPTH SHADER_READ so the binding is always valid.




// VK-TERRAIN-CSM-NEAR-1: (Re)create a D32 depth-COMPARE ARRAY image at dim x layers
// (idempotent when unchanged). Mirrors ensure_shadow_image_slot but with arrayLayers>1
// and a 2D_ARRAY view (so the frag can bind it as sampler2DArrayShadow).




// DIRECT-VIEW-ONLY near-cascade array (binding 8) + full-map cascade (binding 9). The VK
// shadow island renders both cascades natively into VK-owned D32 depth targets
// (MC2_VK_CSM_ARRAY_INTEROP / MC2_VK_CSM_FULLMAP_INTEROP, under MC2_VK_SHADOW_INTEROP)
// and terrain binds their VkImageViews directly, with no per-frame GL depth readback.
//
// Fail-soft: on ANY decline (csm not built this frame, or the shadow-island direct producer
// not yet ready during the ~1-2 warmup frames before its first CSM product) this returns
// false, the caller forces UBO csmEnabled=0, and the frag falls back to the legacy
// single-map dynamic-shadow path. This is NEVER a hole and NEVER stale: all
// ready/external/direct flags are reset every frame at the top, so a declined frame binds
// the 1x1 dummies (ensure_dummy_csm) and the next ready frame re-points bindings 8/9 at the
// live external views. The old copy-mode gave CSM immediately during warmup via a GL
// readback; the direct-only path accepts 1-2 warmup frames on the legacy path instead.


// 1x1 dummies so bindings 5 (static) and 7 (dynamic) are valid from frame 1.


// The static sun shadow map (binding 5): the VK shadow island's own map, used only when its build is of the feed's generation, so the map and the
// static light matrix in the UBO come from the same engine build. Between a rebake and its build (one frame) terrain has no static shadow.
bool bind_static_shadow(TerrainIsland* s, const Mc2TerrainTier1Feed& feed) {
    s->shadowReady=false;
    s->staticVisibilityExternalView=VK_NULL_HANDLE;
    if (!feed.lightingEnabled || !feed.shadowsEnabled || !mc2_vk_shadow_island_bake_ready()) return false;
    s->staticVisibilityExternalView=reinterpret_cast<VkImageView>(mc2_vk_shadow_island_get_bake_mask_view());
    s->shadowReady=s->staticVisibilityExternalView!=VK_NULL_HANDLE;
    return s->shadowReady;
}

// The single dynamic shadow map (binding 7) for frames without cascades (ShadowCSM=FALSE): the VK shadow island's own depth view when it produced one this
// frame, else no dynamic shadow on terrain this frame. There is no GL-copy fallback: it was a per-frame GL depth readback, which the co-write path treats
// as fatal, so the first frame of a ShadowCSM=FALSE mission (shadow island not yet up) latched the whole terrain island off and the VK scene was never
// cleared again (objects smeared over a frame with no terrain).



// CONCRETE-ROAD-PBR-DETAIL: the concrete / road material DETAIL array (binding 18). Layer 0 = poured-concrete pad detail, layer 1 =
// asphalt road/runway detail. Each texel is (normal.x, normal.y, roughness, AO) from CC0 PBR sets; the albedo of those sets is never
// loaded, MC2's own colour stays the colour source. Cooked by tools/mc2texcook/cook_concrete_detail.py (BC7 KTX2), uploaded as one BC7 array with its authored mips (a
// mismatched or mod layer falls back to RGBA8 decode + runtime mips). Absent files leave the flat dummy bound and uT.concreteDetail = 0 (base game look).
bool create_concrete_detail_sampler(TerrainIsland* s) {
    if (s->concreteDetailSamp) return true;
    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    mc2vk::infra::materialSampler(sci, mc2vk::infra::SamplerClass::Terrain);
    s->sampBias = sci.mipLodBias;
    sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    return mc2vk::create(s->concreteDetailSamp, s->device, [&](auto* h) { return vkCreateSampler(s->device, &sci, nullptr, h); });
}

bool ensure_dummy_concrete_detail(TerrainIsland* s) {
    if (!create_concrete_detail_sampler(s)) return false;
    if (s->concreteDetailTexture) return true;
    const uint8_t px[8] = {128, 128, 200, 255, 128, 128, 200, 255};   // flat normal, mid roughness, no occlusion, x2 layers
    return upload_sampled_image_array(s, s->concreteDetailTexture, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 2, px, sizeof(px));
}

// The detail layers' own BC7 chains as one array image, or null when any layer is missing or does not stack. Layers load through
// the file/mod system.
std::shared_ptr<const RenderCore::KtxImage> concrete_bc7_array(const std::vector<const char*>& files) {
    std::vector<RenderCore::KtxImage> layers;
    for (const char* f : files) {
        std::string source(f);
        if (!source.ends_with(".ktx2")) return {};   // a biome's CliffNra can be empty or short
        source.replace(source.size() - 5, 5, ".tga");   // the sidecar loader resolves <name>.ktx2 and lets a mod TGA win
        auto img = mc2::textures::loadCookedSidecar(source);
        if (!img) return {};
        layers.push_back(std::move(*img));
    }
    return RenderCore::ktxStackBc7Layers(layers);
}

// AIRFIELD-WORN: the cooked joints and cracks (layers 0 pad, 1 asphalt) and the pad's wear slabs (layer 2), BC7 4096 KTX2
// files. The sidecar loader takes single images only, so the layers are read here and stacked like the detail layers.
// `count` = the file's layers (1 = a plain 2D image).
static bool read_airfield_layers(const char* path, RenderCore::KtxImage* layers, uint32_t count) {
    // A release carries these files inside extras.mc2pak, a source tree has them loose.
    std::vector<unsigned char> packed;
    if (File file; file.open(path) == NO_ERR && file.fileSize() > 0) {
        packed.resize(file.fileSize());
        if (file.read(packed.data(), static_cast<int>(packed.size())) != static_cast<long>(packed.size())) packed.clear();
    }
    if (packed.empty()) { vlog("AIRFIELD: %s is missing.", path); return false; }
    const auto readAt = [&](uint64_t at, void* to, size_t n) {
        if (at > packed.size() || n > packed.size() - at) return false;
        std::memcpy(to, packed.data() + at, n);
        return true;
    };
    constexpr uint32_t kEdge = 4096, kLevels = 13, kHead = 80 + 24 * kLevels;
    uint8_t head[kHead];
    const auto u32 = [&](size_t at) { uint32_t v; std::memcpy(&v, head + at, 4); return v; };
    const auto u64 = [&](size_t at) { uint64_t v; std::memcpy(&v, head + at, 8); return v; };
    // vkFormat BC7, 4096 x 4096, depth 0, 1 face, 13 levels, no supercompression
    bool ok = readAt(0, head, kHead) && std::memcmp(head + 1, "KTX 20", 6) == 0 && u32(12) == 145 && u32(20) == kEdge &&
              u32(24) == kEdge && u32(28) == 0 && std::max(u32(32), 1u) == count && u32(36) == 1 && u32(40) == kLevels && u32(44) == 0;
    for (uint32_t l = 0; l < count; ++l) {
        RenderCore::KtxImage& img = layers[l];
        img.width = img.height = static_cast<int>(kEdge); img.vkFormat = 145; img.isCompressed = true; img.blockSizeBytes = 16;
        img.mipCount = static_cast<int>(kLevels);
    }
    for (uint32_t level = 0; ok && level < kLevels; ++level) {
        const uint32_t blocks = (std::max(kEdge >> level, 1u) + 3) / 4;
        const size_t bytes = static_cast<size_t>(blocks) * blocks * 16;
        const uint64_t at = u64(80 + 24 * level);
        ok = u64(80 + 24 * level + 8) == count * bytes;
        for (uint32_t l = 0; l < count; ++l) {
            RenderCore::KtxImage& img = layers[l];
            img.mipByteOffsets.push_back(img.pixels.size());
            img.pixels.resize(img.pixels.size() + bytes);
            ok = ok && readAt(at + l * static_cast<uint64_t>(bytes), img.pixels.data() + img.mipByteOffsets.back(), bytes);
        }
    }
    if (!ok) vlog("AIRFIELD: an airfield KTX2 is not the expected 4096 BC7 file.");
    return ok;
}
static std::shared_ptr<const RenderCore::KtxImage> airfield_cracks_array(bool wear) {
    RenderCore::KtxImage layers[3];
    if (!read_airfield_layers("data/terrain_layers/airfield_cracks.ktx2", layers, 2) ||
        (wear && !read_airfield_layers("data/terrain_layers/airfield_wear.ktx2", layers + 2, 1))) return {};
    return RenderCore::ktxStackBc7Layers(std::span<const RenderCore::KtxImage>(layers, wear ? 3 : 2));
}

void import_grass_albedo(TerrainIsland* s) {
    auto& textures = mc2vk::getOrCreateEngineVulkanContext().textures();
    if (!s->shoreFoamReady && s->shoreFoamTexture && textures.ready(s->shoreFoamTexture.get())) {
        s->shoreFoamReady = true;
        write_descriptors(s);
    }
    if (s->grassAlbedoPending && textures.ready(s->grassAlbedoPending.get())) {
        s->grassAlbedoTexture = std::move(s->grassAlbedoPending);
        write_descriptors(s);
        vlog("MATERIALS: grass detail albedo is resident and bound.");
    }
    if (s->grassAlbedoTried || !mc2::options::terrainImages()) return;
    s->grassAlbedoTried = true;
    constexpr char source[] = "data/terrain_layers/grass_albedo.tga";
    auto image = mc2::textures::loadCookedSidecar(source);
    if (!image) return;
    const auto w = static_cast<uint32_t>(image->width), h = static_cast<uint32_t>(image->height);
    RenderCore::TextureKey key;
    key.source = RenderCore::makeTextureSourceId("terrain-detail-albedo", source,
        RenderCore::textureContentHash(image->pixels.data(), image->pixels.size()));
    key.format = image->vkFormat;
    key.hints = gosHint_MipmapFilter0;
    s->grassAlbedoPending = textures.acquire(key, std::make_shared<RenderCore::KtxImage>(std::move(*image)),
                                             {w, h, w, h}, 1, true);
}

// TERRAIN-CLIFF-DISPLACE S1: does layer 2 alpha (the cliff rock height the vertex shader reads) of the stacked array vary? The mip whose longer side is 64
// (level 0 when the image is that small); a constant alpha (a mod rock without a height) would swell every cliff evenly.
static bool rock_array_height_varies(const RenderCore::KtxImage& array) {
    int level = 0;
    while (level + 1 < array.mipCount && std::max(array.width >> level, array.height >> level) > 64) ++level;
    std::vector<uint8_t> rgba;
    return RenderCore::ktxDecodeBlocksToRgba8(array, level, rgba, nullptr, nullptr, 2) && mc2terrain::rockHeightVaries(rgba);
}

void import_concrete_detail(TerrainIsland* s) {
    if (!mc2::options::terrainImages()) return; // No unused 2K detail residency on shared DDR4.
    auto& tx = mc2vk::getOrCreateEngineVulkanContext().textures();
    static uint32_t lostRetries = 0;                     // a dropped upload is retried a few times, never every frame
    if (s->concreteDetailPending) {                      // the upload is asynchronous: until it lands the residency service hands out a placeholder view
        const auto live = [&](auto h) { return tx.contains(h); };
        if (mc2vk::residentTextureLost(s->concreteDetailPending, live) ||
            mc2vk::residentTextureLost(s->airfieldCracksPending, live)) {
            s->concreteDetailPending = {};
            s->airfieldCracksPending = {};
            if (lostRetries++ < 3) s->concreteDetailTried = false;   // a dropped upload is retried, not left as the base look for good
        } else if (!tx.ready(s->concreteDetailPending.get()) ||
                   (s->airfieldCracksPending && !tx.ready(s->airfieldCracksPending.get()))) return;
        else {
            s->concreteDetailTexture = std::move(s->concreteDetailPending);
            s->airfieldCracksTexture = std::move(s->airfieldCracksPending);
            s->concreteDetailReady = true;
            s->concreteDetailWorn = s->concreteDetailPendingWorn;
            s->roadLayer = s->roadLayerPending;
            s->concreteDetailRockKey = std::move(s->concreteDetailPendingRockKey);   // the rock flags follow the bound array, not the upload
            s->cliffRockPresent = s->concreteDetailPendingCliffRock;
            s->cliffRockHasHeight = s->concreteDetailPendingRockHeight;
            write_descriptors(s);
            vlog("CONCRETE-DETAIL: the pad + road detail array is resident and bound.");
            return;
        }
    }
    // TERRAIN-BIOME: the mission's biome names its own cliff rock pair; a mission that wants another pair than the resident one re-imports.
    const std::string biomeRock = g_terrainBiomeCliffAh.empty() ? std::string() : g_terrainBiomeCliffAh + "|" + g_terrainBiomeCliffNra;
    // AIRFIELD-WORN: the worn pad/road pair, on every mission; part of the re-import key. A mod's own concrete or road wins over it.
    bool worn = mc2::options::wornLook() && !LookupModOwner("data/terrain_layers/concrete_detail_pad.ktx2") &&
                !LookupModOwner("data/terrain_layers/concrete_detail_road.ktx2");
    const bool roads = s->hasAsphalt && !mc2::options::current().stockOverlayConcrete;
    const std::string request = (worn ? biomeRock + "|worn" : biomeRock) + (roads ? "|roads" : "");
    if (s->concreteDetailTried && s->concreteDetailRockRequest != request) s->concreteDetailTried = false;
    if (s->concreteDetailTried) return;
    s->concreteDetailTried = true;                       // one attempt per rock set; a missing sidecar is the base game look
    s->concreteDetailRockRequest = request;
    std::string loadedRockKey = biomeRock;               // what the imported array really holds: cleared when the biome pair fell back to the stock rock
    static const char* const kFiles1k[2] = {"data/terrain_layers/concrete_detail_pad.ktx2", "data/terrain_layers/concrete_detail_road.ktx2"};
    static const char* const kFiles2k[2] = {"data/terrain_layers/concrete_detail_pad_2k.ktx2", "data/terrain_layers/concrete_detail_road_2k.ktx2"};
    const char* const* kFiles = g_terrainBiomeDetail2k && !biomeRock.empty() ? kFiles2k : kFiles1k;   // the array stacks equal sizes
    static const char* const kWorn[2] = {"data/terrain_layers/concrete_detail_pad_worn.ktx2", "data/terrain_layers/concrete_detail_road_worn.ktx2"};
    static const char* const kWornExtra[5] = {"data/terrain_layers/concrete_detail_old_worn.ktx2", "data/terrain_layers/concrete_detail_broken_worn.ktx2",
                                             "data/terrain_layers/concrete_detail_grass_worn.ktx2", "data/terrain_layers/concrete_detail_silt_worn.ktx2",
                                             "data/terrain_layers/concrete_detail_stone_worn.ktx2"};
    static const char* const kFaceRockFiles[2] = {"data/terrain_layers/cliff_rock_face_ah.ktx2", "data/terrain_layers/cliff_rock_face_nra.ktx2"};
    static const char* const kOldRockFiles[2] = {"data/terrain_layers/cliff_rock_ah.ktx2", "data/terrain_layers/cliff_rock_nra.ktx2"};
    // The rock face pair is the standard rock; a mod's own rock under the older names wins over it, and so does the older pair when a face file is missing.
    const bool faceRock = !LookupModOwner(kOldRockFiles[0]) && !LookupModOwner(kOldRockFiles[1]) && concrete_bc7_array({kFaceRockFiles[0], kFaceRockFiles[1]});
    const char* const* kStockRockFiles = faceRock ? kFaceRockFiles : kOldRockFiles;
    vlog("CLIFF-ROCK: standard rock = %s", kStockRockFiles[0]);
    const char* kRockFiles[2] = {biomeRock.empty() ? kStockRockFiles[0] : g_terrainBiomeCliffAh.c_str(),
                                 biomeRock.empty() ? kStockRockFiles[1] : g_terrainBiomeCliffNra.c_str()};
    // The worn set is one array of nine layers (pad, road, rock pair, cracked, broken, grass, silt, stone): all of it or today's look.
    if (worn && !concrete_bc7_array({kWorn[0], kWorn[1], kRockFiles[0], kRockFiles[1],   // the mission's own rock: another size = today's look
                                     kWornExtra[0], kWornExtra[1], kWornExtra[2], kWornExtra[3], kWornExtra[4]})) {
        vlog("AIRFIELD_WORN: a layer file (data/terrain_layers/concrete_detail_*_worn.ktx2) is missing or unusable: off.");
        worn = false;
    }
    s->airfieldCracksPending = {};
    if (worn || roads) {   // no crack file = today's look; the road asphalt then has no cracks
        auto cracks = airfield_cracks_array(worn);
        if (cracks) {
            RenderCore::TextureKey key;
            key.source = RenderCore::makeTextureSourceId("terrain-airfield-cracks", "bc7-array",
                                                         RenderCore::textureContentHash(cracks->pixels.data(), cracks->pixels.size()));
            key.format = cracks->vkFormat; key.hints = gosHint_MipmapFilter0;
            const uint32_t w = static_cast<uint32_t>(cracks->width);
            s->airfieldCracksPending = tx.acquire(key, std::move(cracks), {w, w, w, w}, worn ? 3 : 2, true);
        }
        worn = worn && static_cast<bool>(s->airfieldCracksPending);
    }
    if (worn) kFiles = kWorn;
    s->concreteDetailPendingWorn = worn;
    s->roadLayerPending = -1;
    // Preferred: one BC7 array holding every layer's authored mip chain, uploaded as-is (no decode, no runtime mips).
    // A layer that is not BC7 with a full chain at the first layer's size (a mod file) sends the whole set down the decode path below.
    {
        std::vector<const char*> files{kFiles[0], kFiles[1], kRockFiles[0], kRockFiles[1]};
        if (worn) files.insert(files.end(), std::begin(kWornExtra), std::end(kWornExtra));
        // Stack once in the usual case. An incompatible road scan must never cost the map its rock pair.
        const auto stack = [&]() {
            if (roads && !worn && kFiles == kFiles1k) {
                files.push_back(kWorn[1]);
                auto withRoad = concrete_bc7_array(files);
                files.pop_back();
                if (withRoad) {
                    s->roadLayerPending = static_cast<int32_t>(files.size());
                    return withRoad;
                }
            }
            return concrete_bc7_array(files);
        };
        auto array = stack();
        if (!array && !biomeRock.empty()) {   // the biome's pair is absent or unusable: the stock rock beats no rock
            vlog("CLIFF-ROCK: biome rock %s unusable; using the stock rock.", kRockFiles[0]);
            kRockFiles[0] = kStockRockFiles[0]; kRockFiles[1] = kStockRockFiles[1];
            loadedRockKey.clear();
            kFiles = worn ? kWorn : kFiles1k;   // the stock rock is 1024: the 2K pad/road no longer stack with it
            files = {kFiles[0], kFiles[1], kRockFiles[0], kRockFiles[1]};
            if (worn) files.insert(files.end(), std::begin(kWornExtra), std::end(kWornExtra));
            array = stack();
        }
        if (!array) { files.resize(2); array = stack(); s->concreteDetailPendingWorn = false; }
        if (roads && array && worn) s->roadLayerPending = 1;
        const uint32_t extra = s->roadLayerPending > 1 ? 1u : 0u;
        if (s->roadLayerPending >= 0 && s->airfieldCracksPending) s->roadLayerPending |= 256;
        if (!s->concreteDetailPendingWorn && s->roadLayerPending < 0) s->airfieldCracksPending = {};
        if (array) {
            const bool rock = files.size() >= 4;
            const bool rockHeight = rock && rock_array_height_varies(*array);
            RenderCore::TextureKey key;
            key.source = RenderCore::makeTextureSourceId("terrain-concrete-detail", rock ? "bc7-array-rock" : "bc7-array",
                                                         RenderCore::textureContentHash(array->pixels.data(), array->pixels.size()));
            key.format = array->vkFormat; key.hints = gosHint_MipmapFilter0;
            const uint32_t w = static_cast<uint32_t>(array->width), n = static_cast<uint32_t>(files.size()) + extra;
            const int mips = array->mipCount;
            if (auto tex = tx.acquire(key, std::move(array), {w, w, w, w}, n, true)) {
                s->concreteDetailPending = std::move(tex);
                s->concreteDetailPendingCliffRock = rock;
                s->concreteDetailPendingRockHeight = rockHeight;
                s->concreteDetailPendingRockKey = rock ? loadedRockKey : std::string();
                if (rock && !rockHeight) vlog("CLIFF-ROCK: rock layer has no height; cliffs keep the flat mesh and full parallax.");
                vlog("CONCRETE-DETAIL: imported pad + road%s BC7 detail array %ux%u x%u layers, %d authored mips.", rock ? " + cliff rock" : "", w, w, n, mips);
                if (!rock) vlog("CLIFF-ROCK: rock set absent or unusable; steep faces keep the base look.");
                return;
            }
        }
    }
    // The decoded fallback lacks the appended road layer.
    s->roadLayerPending = -1;
    if (!s->concreteDetailPendingWorn) s->airfieldCracksPending = {};
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    auto appendLayer = [&](std::string_view file) {
        const std::string f(file);
        RenderCore::KtxImage img;
        std::vector<uint8_t> rgba;
        int lw = 0, lh = 0;
        if (!RenderCore::ktxLoadRgba8(f.c_str(), img) || !img.isCompressed || !RenderCore::ktxDecodeBc7ToRgba8(img, 0, rgba, &lw, &lh) ||
            lw <= 0 || lh <= 0 || (w != 0 && (lw != w || lh != h)))
            return false;
        w = lw; h = lh;
        px.insert(px.end(), rgba.begin(), rgba.end());
        return true;
    };
    for (const char* f : {kFiles[0], kFiles[1]}) {
        if (!appendLayer(f)) {
            vlog("CONCRETE-DETAIL: %s missing or unusable; concrete/road keep the base look.", f);
            return;
        }
    }
    // TERRAIN-CLIFF-ROCK: the cliff rock set (albedo ratio + height, normal + roughness + AO) rides the same array as layers 2/3.
    const auto& kRock = kRockFiles;
    const size_t concreteBytes = px.size();
    const bool rock = appendLayer(kRock[0]) && appendLayer(kRock[1]);
    if (!rock) {
        px.resize(concreteBytes);
        vlog("CLIFF-ROCK: rock set absent or unusable; steep faces keep the base look.");
    }
    const uint32_t layers = rock ? 4u : 2u;
    const bool rockHeight = rock && px.size() >= concreteBytes + static_cast<size_t>(w) * h * 4 &&
        mc2terrain::rockHeightVaries(std::span<const uint8_t>(px.data() + concreteBytes, static_cast<size_t>(w) * h * 4));   // layer 2 of the array
    if (rock && !rockHeight) vlog("CLIFF-ROCK: rock layer has no height; cliffs keep the flat mesh and full parallax.");
    auto tex = tx.acquirePixels(static_cast<uint32_t>(w), static_cast<uint32_t>(h), VK_FORMAT_R8G8B8A8_UNORM, px.data(), px.size(), true, layers, true);
    if (tex) {
        s->concreteDetailPending = std::move(tex);
        s->concreteDetailPendingCliffRock = rock;
        s->concreteDetailPendingRockHeight = rockHeight;
        s->concreteDetailPendingRockKey = rock ? loadedRockKey : std::string();
        vlog("CONCRETE-DETAIL: imported pad + road%s detail array %dx%d x%u layers.", rock ? " + cliff rock" : "", w, h, layers);
    }
}


// FSR/AA resolve state changed: rebuild every biased sampler (the old ones retire with the in-flight frames) and mark both parities' sets for one rewrite.
void refresh_biased_samplers(TerrainIsland* s) {
    if (!mc2vk::infra::materialBiasStale(s->sampBias)) return;
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    const float oldBias = s->sampBias;
    bool retry = false;
    const auto refresh = [&](auto& sampler, auto create) {
        if (!sampler) return;
        auto old = std::move(sampler);
        if (create(s)) ctx.retire(std::move(old));
        else {
            sampler = std::move(old);
            retry = true;
        }
    };
    refresh(s->colormapSamp, create_colormap_sampler);
    refresh(s->cementSamp, create_cement_sampler);
    refresh(s->matNormalSamp, create_matnormal_sampler);
    refresh(s->concreteDetailSamp, create_concrete_detail_sampler);
    if (retry) s->sampBias = oldBias;
    mc2vk::bumpDescEpoch();
    write_descriptors(s, -1);
}

} // namespace


// Called from mclib/terrain.cpp: after the dense recipe build (every cook input is final) and from Terrain::destroy (a load given up).
extern "C" void mc2_vk_terrain_colormap_early_start() { vk_terrain_detail::start_early_colormap(); }
extern "C" void mc2_vk_terrain_colormap_early_abandon() { vk_terrain_detail::early_colormap_slot().abandon(); }

// The colour map the terrain shader samples, for a read-only binding by the ray scene (same mapping: uv = (x - left, top - y) * oneOverWorldUnits). The view
// belongs to the island's resident texture and is read within the frame; 0 until the mission's colour map is live.
extern "C" int mc2_vk_terrain_get_colormap(void** view, float* params3, uint64_t* version) {
    const auto* s = vk_terrain_detail::parkedIsland();
    if (!view || !params3 || !version || !s || !s->colormapReady || !s->colormapTexture.view()) return 0;
    *view = reinterpret_cast<void*>(s->colormapTexture.view());
    for (int k = 0; k < 3; ++k) params3[k] = s->colormapCookParams[k];
    *version = s->colormapVersionImported;
    return 1;
}

// vulkan_pt_reference.cpp -- see vulkan_pt_reference.h. One compute pass (shaders/vulkan/pt_reference.comp.slang) over the ray scene, run in micro-batches.
//
// BATCHING: this PC lost the device on long submits, so every submit holds a few 64 px tiles, is fenced (blocking one-shot) and is timed; the batch
// grows while it stays under 3 ms and shrinks above 8 ms; a submit at the smallest size that still reaches 20 ms, or any submit over 50 ms, stops the
// picture and says so. One sweep over all tiles adds one sample to every pixel; the average is resolved only when a sweep is complete.
#include "vulkan_pt_reference.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include <volk.h>

#include "Gates/gate.h"
#include "Gates/own/MC2_PT_REFERENCE.h"
#include "vk_island_util.h"
#include "vk_one_shot.h"
#include "vk_render_infra.h"
#include "vk_owned.h"
#include "vk_rt_acceleration.h"
#include "vk_rt_descriptors.h"
#include "vk_rt_scene.h"
#include "vulkan_context.h"
#include "vulkan_mover_shadow.h"
#include "utils/mc2log.h"

extern void gos_GetTerrainCameraPos(float* x, float* y, float* z);
extern const float* gos_GetTerrainMVPMat4();

namespace mc2vk::pt {
namespace {

using rt::BindingDesc;
using rt::BindingKind;

constexpr std::array<BindingDesc, 16> kPtBindings = {{
    {0, BindingKind::AccelerationStructure, "tlas"},
    {1, BindingKind::StorageBuffer, "materials"},
    {2, BindingKind::StorageBuffer, "uv_index"},
    {3, BindingKind::SampledImage, "albedo_off0"},
    {4, BindingKind::SampledImage, "albedo_off1"},
    {5, BindingKind::SampledImage, "albedo_off2"},
    {6, BindingKind::SampledImage, "albedo_off3"},
    {7, BindingKind::SampledImage, "alpha_on0"},
    {8, BindingKind::SampledImage, "alpha_on1"},
    {9, BindingKind::SampledImage, "alpha_on2"},
    {10, BindingKind::SampledImage, "alpha_on3"},
    {11, BindingKind::StorageBuffer, "params"},
    {12, BindingKind::StorageBuffer, "sum"},
    {13, BindingKind::StorageBuffer, "display"},
    {14, BindingKind::StorageBuffer, "counters"},
    {15, BindingKind::AccelerationStructure, "movers_tlas"},
}};
struct Push {
    uint32_t vbo[2], stride, mode, tile[2], sampleIndex, count;
};
static_assert(sizeof(Push) == 32);

constexpr uint32_t kMinEdge = 64, kStartEdge = 64;
constexpr double kGrowBelowMs = 3.0, kShrinkAboveMs = 8.0, kStopMs = 20.0, kHardMs = 50.0;
constexpr double kLiveFrameMs = 16.0, kShotFrameMs = 40.0;   // submits per frame stop once this much wall time is spent
constexpr uint32_t kMaxBatch = 32;   // tiles differ in cost by several times: the toy scene reached 49 ms with a whole frame in one submit
constexpr bool kFlipY = false;                               // row 0 is the bottom row like the scene image, so the clip y needs no flip
constexpr uint32_t kRgba16F = 97;                            // VK_FORMAT_R16G16B16A16_SFLOAT

struct Counters { uint32_t camera, bounce, sun, normal; };

struct Shot {
    bool pending = false;
    uint32_t samples = 0;
    std::string path;
};

// An island slot of the engine context: the buffers, pipeline and set go before the device does (a function-local static would outlive it).
struct State : IslandState {
    bool paused = false, failed = false, registered = false, unsupportedLogged = false;
    Shot shot;

    // Resources (created on the first active frame).
    rt::RayQuerySet set;
    OwnedPipeline pipeline;
    OwnedBuffer params, sum, display, counters, readback;
    OwnedSampler sampler;
    uint32_t w = 0, h = 0;
    uint64_t sceneGen = 0;
    bool setWritten = false;

    // Accumulation.
    float lastParams[28]{};
    uint32_t edge = kStartEdge, pendingEdge = kStartEdge, batch = 1, cursor = 0, sampleIndex = 0, samples = 0;
    bool resolving = false, ready = false;

    // Telemetry.
    double msMax = 0.0, gatherMs = 0.0;
    uint64_t rays[4]{};
    uint32_t submits = 0;
    std::chrono::steady_clock::time_point lastLog{};
};
State* existing() {
    auto* ctx = engineVulkanContextIfValid();
    return ctx ? static_cast<State*>(ctx->islandSlot(IslandSlot::PathTracer).get()) : nullptr;
}
State& st() {
    auto& slot = getOrCreateEngineVulkanContext().islandSlot(IslandSlot::PathTracer);
    if (!slot) slot = std::make_unique<State>();
    return static_cast<State&>(*slot);
}

bool enabled() {
    static const bool on = mc2::gate::get<"MC2_PT_REFERENCE">();
    return on;
}

// 4x4 column-major helpers ------------------------------------------------------------------------------------------------------------------
double det3(const double* a, const double* b, const double* c) {
    return a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0]);
}
bool invert(const double m[16], double out[16]) {
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            a[r][c] = m[c * 4 + r];
            a[r][4 + c] = r == c ? 1.0 : 0.0;
        }
    for (int i = 0; i < 4; ++i) {
        int p = i;
        for (int r = i + 1; r < 4; ++r)
            if (std::abs(a[r][i]) > std::abs(a[p][i])) p = r;
        if (std::abs(a[p][i]) < 1e-30) return false;
        for (int c = 0; c < 8; ++c) std::swap(a[i][c], a[p][c]);
        const double inv = 1.0 / a[i][i];
        for (int c = 0; c < 8; ++c) a[i][c] *= inv;
        for (int r = 0; r < 4; ++r) {
            if (r == i) continue;
            const double f = a[r][i];
            for (int c = 0; c < 8; ++c) a[r][c] -= f * a[i][c];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[c * 4 + r] = a[r][4 + c];
    return true;
}

// The camera from the terrain MVP (axisSwap * worldToClip, column-major): the eye is the point whose clip x, y and w all vanish. The matrix may take MC2 world
// or Stuff space; the terrain camera position (Stuff) tells which, and a Stuff matrix is composed with the world -> Stuff swap so the rays live in TLAS space.
bool buildCamera(float params[28], bool& stuffSpace) {
    const float* mv = gos_GetTerrainMVPMat4();
    if (!mv) return false;
    double m[16];
    for (int i = 0; i < 16; ++i) m[i] = mv[i];
    float cam[3];
    gos_GetTerrainCameraPos(&cam[0], &cam[1], &cam[2]);
    float camWorld[3];
    rt::scene::stuffToWorld(cam, camWorld);
    auto eyeOf = [](const double q[16], double e[3]) {
        double rows[3][4];
        const int pick[3] = {0, 1, 3};
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 4; ++c) rows[r][c] = q[c * 4 + pick[r]];
        double n[4];
        for (int k = 0; k < 4; ++k) {
            double col[3][3];
            for (int r = 0; r < 3; ++r) {
                int cc = 0;
                for (int c = 0; c < 4; ++c)
                    if (c != k) col[r][cc++] = rows[r][c];
            }
            n[k] = ((k & 1) ? -1.0 : 1.0) * det3(col[0], col[1], col[2]);
        }
        if (std::abs(n[3]) < 1e-30) return false;
        for (int i = 0; i < 3; ++i) e[i] = n[i] / n[3];
        return true;
    };
    double eye[3];
    if (!eyeOf(m, eye)) return false;
    auto dist = [&](const float* p) { return std::hypot(std::hypot(eye[0] - p[0], eye[1] - p[1]), eye[2] - p[2]); };
    stuffSpace = dist(cam) < dist(camWorld);
    double mw[16];
    std::memcpy(mw, m, sizeof(m));
    if (stuffSpace) {   // M * (world -> stuff): stuff = (-x, z, y)
        for (int r = 0; r < 4; ++r) {
            mw[0 * 4 + r] = -m[0 * 4 + r];
            mw[1 * 4 + r] = m[2 * 4 + r];
            mw[2 * 4 + r] = m[1 * 4 + r];
        }
        const float e[3] = {static_cast<float>(eye[0]), static_cast<float>(eye[1]), static_cast<float>(eye[2])};
        float ew[3];
        rt::scene::stuffToWorld(e, ew);
        for (int i = 0; i < 3; ++i) eye[i] = ew[i];
    }
    if (kFlipY)   // the GL clip y points up, the image rows run down; clip y is row 1 of the column-major matrix
        for (int c = 0; c < 4; ++c) mw[c * 4 + 1] = -mw[c * 4 + 1];
    double inv[16];
    if (!invert(mw, inv)) return false;
    std::memset(params, 0, 28 * sizeof(float));
    for (int i = 0; i < 3; ++i) params[i] = static_cast<float>(eye[i]);
    float sun[4]{};
    const bool haveSun = readMoverShadowSun(sun);
    const float len = std::sqrt(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
    if (haveSun && len > 0.0f) {
        for (int i = 0; i < 3; ++i) params[4 + i] = sun[i] / len;
        params[7] = sun[2] / len > 0.01f ? 1.0f : 0.0f;
    }
    for (int i = 0; i < 16; ++i) params[12 + i] = static_cast<float>(inv[i]);
    return true;
}

bool ensureResources(VulkanContext& ctx, State& s, uint32_t w, uint32_t h) {
    const VkDevice dev = ctx.device();
    if (!s.set && !s.set.create(ctx, kPtBindings, sizeof(Push))) return false;
    if (!s.pipeline) {
        OwnedShaderModule shader(dev, vk_island_util::loadSpv(dev, vk_island_util::spvDir() + "pt_reference.comp.spv", nullptr));
        if (!shader) return false;
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = shader.get();
        ci.stage.pName = "main";
        ci.layout = s.set.pipelineLayout();
        if (!mc2vk::create(s.pipeline, dev, [&](VkPipeline* p) { return infra::compute(dev, VK_NULL_HANDLE, 1, &ci, nullptr, p); })) return false;
    }
    if (!s.params) {
        if (!s.params.createHostWritable(ctx.allocator(), dev, 28 * sizeof(float), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "pt.params")) return false;
        if (!s.counters.createHostWritable(ctx.allocator(), dev, sizeof(Counters), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "pt.counters")) return false;
    }
    if (!s.sum || s.w != w || s.h != h) {
        const VkDeviceSize px = static_cast<VkDeviceSize>(w) * h;
        ctx.waitIdle("pt_reference resize");   // the descriptor set is rewritten below
        s.sum.reset();
        s.display.reset();
        if (!s.sum.createDeviceLocal(ctx.allocator(), dev, px * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "pt.sum")) return false;
        if (!s.display.createDeviceLocal(ctx.allocator(), dev, px * 8, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "pt.display")) return false;
        s.w = w;
        s.h = h;
        s.setWritten = false;
    }
    return true;
}

void resetAccumulation(State& s) {
    s.cursor = s.sampleIndex = s.samples = 0;
    s.resolving = s.ready = false;
    s.edge = s.pendingEdge;
}

void logTelemetry(State& s, const char* why) {
    const uint64_t total = s.rays[0] + s.rays[1] + s.rays[2] + s.rays[3];
    MC2_EVENT(Vk, "PT", 1, "tile={} batch={} ms_max={:.2f} samples={} rays={} camera={} bounce={} sun={} normal={} gather_ms={:.1f} submits={} {}", s.edge, s.batch, s.msMax,
              s.samples, total, s.rays[0], s.rays[1], s.rays[2], s.rays[3], s.gatherMs, s.submits, why);
}

void stop(State& s, const char* why, double ms) {
    s.failed = true;
    s.ready = false;
    s.shot.pending = false;
    MC2_EVENT(Vk, "PT", 1, "stopped: {} (submit {:.2f} ms, tile {} batch {})", why, ms, s.edge, s.batch);
    logTelemetry(s, "final");
}

// One submit: up to `batch` tiles of the current phase. Returns false when the picture stopped.
bool runBatch(VulkanContext& ctx, State& s, const rt::scene::PtScene& ps) {
    const uint32_t tilesX = (s.w + s.edge - 1) / s.edge, tilesY = (s.h + s.edge - 1) / s.edge, tiles = tilesX * tilesY;
    const uint32_t n = std::min(s.batch, tiles - s.cursor);
    Push pc{};
    pc.vbo[0] = static_cast<uint32_t>(ps.propVbo & 0xFFFFFFFFu);
    pc.vbo[1] = static_cast<uint32_t>(ps.propVbo >> 32);
    pc.stride = ps.propStride;
    pc.mode = s.resolving ? 1u : 0u;
    pc.sampleIndex = s.sampleIndex;
    pc.count = s.sampleIndex + 1;
    const Counters zero{};
    s.counters.upload(&zero, sizeof(zero));
    const uint32_t first = s.cursor, edge = s.edge;
    const auto t0 = std::chrono::steady_clock::now();
    const bool ok = submitOneShot(ctx, [&](VkCommandBuffer cb) {
        rt::recordBarrier(ctx, cb, rt::Phase::Tlas, rt::Phase::Consumer);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline.get());
        const VkDescriptorSet set = s.set.set();
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.set.pipelineLayout(), 0, 1, &set, 0, nullptr);
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t t = first + i;
            pc.tile[0] = (t % tilesX) * edge;
            pc.tile[1] = (t / tilesX) * edge;
            vkCmdPushConstants(cb, s.set.pipelineLayout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
            vkCmdDispatch(cb, (edge + 7) / 8, (edge + 7) / 8, 1);
        }
    }, "pt_reference");
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++s.submits;
    s.msMax = std::max(s.msMax, ms);
    if (!ok) {
        stop(s, "submit failed", ms);
        return false;
    }
    if (!s.resolving) {
        Counters c{};
        s.counters.read(&c, sizeof(c));
        s.rays[0] += c.camera;
        s.rays[1] += c.bounce;
        s.rays[2] += c.sun;
        s.rays[3] += c.normal;
        s.gatherMs += ms;
    }
    if (ms >= kHardMs) {
        stop(s, "a submit reached the 50 ms hard limit", ms);
        return false;
    }
    if (ms >= kStopMs && s.batch == 1 && s.edge == kMinEdge) {
        stop(s, "a submit at the smallest tile reached 20 ms", ms);
        return false;
    }
    if (ms > kShrinkAboveMs) {
        if (s.batch > 1) s.batch = std::max(1u, s.batch / 2);
        else if (s.edge > kMinEdge) s.pendingEdge = kMinEdge;   // dormant while the start edge is the minimum; kept so a larger start edge still steps down
    } else if (ms < kGrowBelowMs && s.batch < tiles) {
        s.batch = std::min({tiles, kMaxBatch, s.batch * 2});
    }
    s.cursor += n;
    if (s.cursor >= tiles) {
        s.cursor = 0;
        if (!s.resolving) {
            s.resolving = true;
        } else {
            s.resolving = false;
            s.ready = true;
            s.samples = ++s.sampleIndex;
            s.edge = s.pendingEdge;
            const auto now = std::chrono::steady_clock::now();
            if (now - s.lastLog > std::chrono::seconds(2)) {
                s.lastLog = now;
                logTelemetry(s, "");
            }
        }
    }
    return true;
}

bool writePfm(const std::string& path, const std::vector<float>& rgba, uint32_t w, uint32_t h, uint32_t samples) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "PF\n%u %u\n-1.0\n", w, h);
    std::vector<float> row(static_cast<size_t>(w) * 3);
    const float inv = 1.0f / static_cast<float>(std::max(1u, samples));
    for (uint32_t y = 0; y < h; ++y) {   // row 0 is the bottom row (clip y = -1, as in the scene image), and PFM rows run bottom to top
        for (uint32_t x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) row[x * 3 + c] = rgba[(static_cast<size_t>(y) * w + x) * 4 + c] * inv;
        std::fwrite(row.data(), sizeof(float), row.size(), f);
    }
    return std::fclose(f) == 0;
}

void finishShot(VulkanContext& ctx, State& s) {
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(s.w) * s.h * 16;
    bool ok = s.readback || s.readback.createHostWritable(ctx.allocator(), ctx.device(), bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, "pt.readback");
    if (ok) {
        const VkBuffer src = s.sum.get(), dst = s.readback.get();
        ok = submitOneShot(ctx, [&](VkCommandBuffer cb) {
            VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.buffer = src;
            b.size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &b, 0, nullptr);
            const VkBufferCopy region{0, 0, bytes};
            vkCmdCopyBuffer(cb, src, dst, 1, &region);
        }, "pt_reference readback");
    }
    std::vector<float> data;
    if (ok) {
        data.resize(static_cast<size_t>(s.w) * s.h * 4);
        ok = s.readback.read(data.data(), bytes);
    }
    ok = ok && writePfm(s.shot.path, data, s.w, s.h, s.samples);
    MC2_EVENT(Vk, "PT", 1, "shot {} samples={} size={}x{} file={}", ok ? "written" : "FAILED", s.samples, s.w, s.h, s.shot.path);
    logTelemetry(s, "shot");
    s.readback.reset();
    s.shot = {};
}

void release(State& s) {
    if (s.registered) {
        rt::scene::setConsumer(rt::scene::Consumer::PathTracer, false);
        s.registered = false;
    }
}

}  // namespace

void setPaused(bool paused) {
    State* s = enabled() ? &st() : existing();
    if (s && (enabled() || s->shot.pending)) s->paused = paused;
}

bool requestShot(uint32_t samples, const std::string& path, std::string& why) {
    if (!engineVulkanContextValid() || !getOrCreateEngineVulkanContext().rt().rayQuery) {
        why = "this device has no ray query";
        return false;
    }
    State& s = st();
    if (s.shot.pending) {
        why = "a shot is already running";
        return false;
    }
    if (s.failed) {
        why = "the path tracer stopped earlier in this run";
        return false;
    }
    s.shot.pending = true;
    s.shot.samples = std::max(1u, samples);
    s.shot.path = path;
    resetAccumulation(s);
    return true;
}

bool recordDisplay(VkCommandBuffer_T* cb, VkImage_T* image, uint32_t width, uint32_t height, uint32_t vkFormat) {
    State* sp = enabled() ? &st() : existing();
    if (!sp) return false;
    State& s = *sp;
    const bool shotting = s.shot.pending;
    if (!enabled() && !shotting) {
        if (s.registered) release(s);
        return false;
    }
    if (s.failed) return false;
    if (!engineVulkanContextValid()) return false;
    VulkanContext& ctx = getOrCreateEngineVulkanContext();
    if (ctx.device() == VK_NULL_HANDLE) return false;
    if (!ctx.rt().accel || !ctx.rt().rayQuery) {
        if (!s.unsupportedLogged) {
            s.unsupportedLogged = true;
            MC2_EVENT(Vk, "PT", 1, "unavailable: this device has no ray query");
        }
        s.failed = true;
        s.shot = {};
        return false;
    }
    if (!s.registered) {
        rt::scene::setConsumer(rt::scene::Consumer::PathTracer, true);
        s.registered = true;
    }
    if (!shotting && !s.paused) return false;
    if (vkFormat != kRgba16F) {
        MC2_EVENT(Vk, "PT", 1, "stopped: the scene colour format {} is not RGBA16F", vkFormat);
        s.failed = true;
        s.shot = {};
        return false;
    }
    rt::scene::PtScene ps{};
    if (!rt::scene::ptScene(ps)) return false;   // the scene is still building
    void* views[8];
    void* first = nullptr;
    for (int i = 0; i < 4; ++i) {
        views[i] = ps.alphaOff[i];
        views[4 + i] = ps.alphaOn[i];
        if (!first && views[i]) first = views[i];
        if (!first && views[4 + i]) first = views[4 + i];
    }
    if (!first) return false;   // no prop texture array yet
    for (void*& v : views)
        if (!v) v = first;   // an unused slot repeats a live one: textured props keep their colour, nothing reads an absent view

    if (!ensureResources(ctx, s, width, height)) {
        s.failed = true;
        s.shot = {};
        MC2_EVENT(Vk, "PT", 1, "stopped: resources could not be created");
        return false;
    }
    float params[28];
    bool stuffSpace = false;
    if (!buildCamera(params, stuffSpace)) return false;
    params[8] = static_cast<float>(width);
    params[9] = static_cast<float>(height);
    params[10] = ps.movers ? 1.0f : 0.0f;
    const bool sceneChanged = ps.generation != s.sceneGen;
    {
        // Every binding, every frame: the submits are fenced, so the set is idle here, and a handle value that repeats after a retire says nothing
        // about the object behind it (the same rule as the sun set in writeSunCutouts).
        const VkDevice dev = ctx.device();
        s.set.writeTlas(dev, 0, reinterpret_cast<VkAccelerationStructureKHR>(ps.tlas));
        s.set.writeBuffer(dev, 1, ps.materials);
        s.set.writeBuffer(dev, 2, ps.uvIndex);
        if (!s.sampler) {
            VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
            sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            sci.maxLod = VK_LOD_CLAMP_NONE;
            mc2vk::create(s.sampler, dev, [&](VkSampler* h) { return vkCreateSampler(dev, &sci, nullptr, h); });
        }
        for (uint32_t i = 0; i < 8; ++i) s.set.writeImage(dev, 3 + i, s.sampler.get(), reinterpret_cast<VkImageView>(views[i]));
        s.set.writeBuffer(dev, 11, s.params.get());
        s.set.writeBuffer(dev, 12, s.sum.get());
        s.set.writeBuffer(dev, 13, s.display.get());
        s.set.writeBuffer(dev, 14, s.counters.get());
        s.set.writeTlas(dev, 15, reinterpret_cast<VkAccelerationStructureKHR>(ps.moverTlas));
    }
    if (sceneChanged || std::memcmp(params, s.lastParams, sizeof(params)) != 0 || !s.setWritten) {
        s.setWritten = true;
        s.sceneGen = ps.generation;
        std::memcpy(s.lastParams, params, sizeof(params));
        s.params.upload(params, sizeof(params));
        resetAccumulation(s);
        s.msMax = s.gatherMs = 0.0;
        std::memset(s.rays, 0, sizeof(s.rays));
        s.submits = 0;
        MC2_EVENT(Vk, "PT", 1, "gather restart size={}x{} eye=({:.1f},{:.1f},{:.1f}) sun={} matrix_space={} centre_dir=({:.3f},{:.3f},{:.3f}) movers={}", width, height, params[0], params[1], params[2],
                  params[7] > 0.5f ? "up" : "below_horizon", stuffSpace ? "stuff" : "world",
                  params[24] / params[27] - params[0], params[25] / params[27] - params[1], params[26] / params[27] - params[2], ps.movers);
    }

    const auto t0 = std::chrono::steady_clock::now();
    const double budget = shotting ? kShotFrameMs : kLiveFrameMs;
    do {
        if (!runBatch(ctx, s, ps)) return false;
        if (shotting && s.samples >= s.shot.samples && !s.resolving) break;
    } while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < budget);

    if (shotting && s.ready && s.samples >= s.shot.samples) {
        finishShot(ctx, s);
        if (!enabled()) release(s);
        return false;   // the normal picture returns
    }
    if (!s.ready) return false;

    VkBufferMemoryBarrier bb{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    bb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    bb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    bb.srcQueueFamilyIndex = bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bb.buffer = s.display.get();
    bb.size = VK_WHOLE_SIZE;
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ib.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ib.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = image;
    ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &bb, 1, &ib);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(cb, s.display.get(), image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    ib.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ib.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    ib.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
    return true;
}

}  // namespace mc2vk::pt

#include "vk_pipeline_warm.h"
#include "vk_pipeline_warm_checks.h"
#include "Gates/gate.h"
#include "Platform/Thread.hpp"
#include "diagnostic_trace.h"
#include "mc2fmt.h"
#include <string_view>
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <unordered_map>
#if defined(PLATFORM_WINDOWS)
#include "platform_windows.h"
#elif defined(__linux__)
#include <sched.h>
#endif

// gameosmain.cpp: the process clock of the [TIME] lines.
void startup_phase(std::string_view name);
double startup_elapsed();

namespace mc2vk::warm {
namespace {
VkFormat g_sceneColor = VK_FORMAT_UNDEFINED, g_sceneNormal = VK_FORMAT_UNDEFINED; bool g_sceneFormatsSet = false;   // setSceneFormats()
// ---- byte archive: one symmetric routine both writes and reads ----
struct Ar {
    bool writing; std::vector<uint8_t>* buf; size_t pos = 0; bool bad = false;
    void raw(void* p, size_t n) {
        if (writing) { const auto* b = static_cast<const uint8_t*>(p); buf->insert(buf->end(), b, b + n); return; }
        if (bad || pos + n > buf->size()) { bad = true; std::memset(p, 0, n); return; }
        std::memcpy(p, buf->data() + pos, n); pos += n;
    }
    template<class T> void pod(T& v) { raw(&v, sizeof v); }
    template<class T> void vec(std::vector<T>& v) {
        uint32_t n = static_cast<uint32_t>(v.size()); pod(n);
        if (!writing) { if (n > (1u << 22)) { bad = true; n = 0; } v.assign(n, T{}); }
        if (n) raw(v.data(), n * sizeof(T));
    }
};
uint64_t fnv(const void* p, size_t n, uint64_t h = 1469598103934665603ull) {
    const auto* b = static_cast<const uint8_t*>(p); for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; } return h;
}

// ---- layouts described by content ----
struct SetLayoutDesc {
    VkDescriptorSetLayoutCreateFlags flags = 0; uint32_t hasBf = 0;
    std::vector<VkDescriptorSetLayoutBinding> bindings; std::vector<VkDescriptorBindingFlags> bf;
    void ser(Ar& a) { a.pod(flags); a.pod(hasBf); a.vec(bindings); a.vec(bf); }
};
struct LayoutDesc {
    VkPipelineLayoutCreateFlags flags = 0; std::vector<SetLayoutDesc> sets; std::vector<VkPushConstantRange> push;
    void ser(Ar& a) {
        a.pod(flags); a.vec(push);
        uint32_t n = static_cast<uint32_t>(sets.size()); a.pod(n);
        if (!a.writing) { if (n > 32) { a.bad = true; n = 0; } sets.assign(n, SetLayoutDesc{}); }
        for (auto& s : sets) s.ser(a);
    }
};
// A legacy render pass described by content, so a worker can build an equivalent one: pipelines are compatible with any render pass of the same
// attachment formats, sample counts and subpass structure, and the driver compiles against that structure, not the handle.
struct SubpassDesc {
    uint32_t flags = 0, bindPoint = 0, hasDepth = 0; VkAttachmentReference depth{};
    std::vector<VkAttachmentReference> input, color, resolve; std::vector<uint32_t> preserve;
    void ser(Ar& a) { a.pod(flags); a.pod(bindPoint); a.pod(hasDepth); a.pod(depth); a.vec(input); a.vec(color); a.vec(resolve); a.vec(preserve); }
};
struct RenderPassDesc {
    VkRenderPassCreateFlags flags = 0; std::vector<VkAttachmentDescription> attachments; std::vector<SubpassDesc> subpasses; std::vector<VkSubpassDependency> deps;
    void ser(Ar& a) {
        a.pod(flags); a.vec(attachments); a.vec(deps);
        uint32_t n = static_cast<uint32_t>(subpasses.size()); a.pod(n);
        if (!a.writing) { if (n > 16) { a.bad = true; n = 0; } subpasses.assign(n, SubpassDesc{}); }
        for (auto& s : subpasses) s.ser(a);
    }
};
struct LayoutTables {
    std::mutex m; std::unordered_map<VkDescriptorSetLayout, SetLayoutDesc> sets; std::unordered_map<VkPipelineLayout, LayoutDesc> layouts;
    std::unordered_map<VkRenderPass, RenderPassDesc> passes;
};
LayoutTables& tables() { static auto* t = new LayoutTables; return *t; }
PFN_vkCreateDescriptorSetLayout origCreateSet = nullptr; PFN_vkDestroyDescriptorSetLayout origDestroySet = nullptr;
PFN_vkCreatePipelineLayout origCreateLayout = nullptr; PFN_vkDestroyPipelineLayout origDestroyLayout = nullptr;
PFN_vkCreateRenderPass origCreatePass = nullptr; PFN_vkDestroyRenderPass origDestroyPass = nullptr;
VKAPI_ATTR VkResult VKAPI_CALL hookCreatePass(VkDevice d, const VkRenderPassCreateInfo* ci, const VkAllocationCallbacks* al, VkRenderPass* out) {
    const VkResult r = origCreatePass(d, ci, al, out);
    if (r != VK_SUCCESS) return r;
    RenderPassDesc desc; bool ok = ci->pNext == nullptr; desc.flags = ci->flags;   // a pNext (multiview, fragment density) is not described: that pass is not replayable
    if (ci->attachmentCount) desc.attachments.assign(ci->pAttachments, ci->pAttachments + ci->attachmentCount);
    if (ci->dependencyCount) desc.deps.assign(ci->pDependencies, ci->pDependencies + ci->dependencyCount);
    for (uint32_t i = 0; i < ci->subpassCount; ++i) {
        const VkSubpassDescription& s = ci->pSubpasses[i]; SubpassDesc d2; d2.flags = s.flags; d2.bindPoint = s.pipelineBindPoint;
        if (s.inputAttachmentCount) d2.input.assign(s.pInputAttachments, s.pInputAttachments + s.inputAttachmentCount);
        if (s.colorAttachmentCount) d2.color.assign(s.pColorAttachments, s.pColorAttachments + s.colorAttachmentCount);
        if (s.pResolveAttachments) d2.resolve.assign(s.pResolveAttachments, s.pResolveAttachments + s.colorAttachmentCount);
        if (s.pDepthStencilAttachment) { d2.hasDepth = 1; d2.depth = *s.pDepthStencilAttachment; }
        if (s.preserveAttachmentCount) d2.preserve.assign(s.pPreserveAttachments, s.pPreserveAttachments + s.preserveAttachmentCount);
        desc.subpasses.push_back(std::move(d2));
    }
    auto& t = tables(); std::lock_guard l(t.m);
    if (ok) t.passes[*out] = std::move(desc); else t.passes.erase(*out);
    return r;
}
VKAPI_ATTR void VKAPI_CALL hookDestroyPass(VkDevice d, VkRenderPass h, const VkAllocationCallbacks* al) {
    { auto& t = tables(); std::lock_guard l(t.m); t.passes.erase(h); }
    origDestroyPass(d, h, al);
}
VKAPI_ATTR VkResult VKAPI_CALL hookCreateSet(VkDevice d, const VkDescriptorSetLayoutCreateInfo* ci, const VkAllocationCallbacks* al, VkDescriptorSetLayout* out) {
    const VkResult r = origCreateSet(d, ci, al, out);
    if (r != VK_SUCCESS) return r;
    SetLayoutDesc desc; bool ok = true; desc.flags = ci->flags;
    if (ci->bindingCount) desc.bindings.assign(ci->pBindings, ci->pBindings + ci->bindingCount);
    for (auto& b : desc.bindings) { if (b.pImmutableSamplers) ok = false; b.pImmutableSamplers = nullptr; }
    for (const auto* p = static_cast<const VkBaseInStructure*>(ci->pNext); p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO) {
            const auto* f = reinterpret_cast<const VkDescriptorSetLayoutBindingFlagsCreateInfo*>(p);
            desc.hasBf = f->bindingCount ? 1 : 0; if (f->bindingCount) desc.bf.assign(f->pBindingFlags, f->pBindingFlags + f->bindingCount);
        } else ok = false;
    }
    auto& t = tables(); std::lock_guard l(t.m);
    if (ok) t.sets[*out] = std::move(desc); else t.sets.erase(*out);
    return r;
}
VKAPI_ATTR void VKAPI_CALL hookDestroySet(VkDevice d, VkDescriptorSetLayout h, const VkAllocationCallbacks* al) {
    { auto& t = tables(); std::lock_guard l(t.m); t.sets.erase(h); }
    origDestroySet(d, h, al);
}
VKAPI_ATTR VkResult VKAPI_CALL hookCreateLayout(VkDevice d, const VkPipelineLayoutCreateInfo* ci, const VkAllocationCallbacks* al, VkPipelineLayout* out) {
    const VkResult r = origCreateLayout(d, ci, al, out);
    if (r != VK_SUCCESS) return r;
    LayoutDesc desc; bool ok = ci->pNext == nullptr; desc.flags = ci->flags;
    if (ci->pushConstantRangeCount) desc.push.assign(ci->pPushConstantRanges, ci->pPushConstantRanges + ci->pushConstantRangeCount);
    auto& t = tables(); std::lock_guard l(t.m);
    for (uint32_t i = 0; ok && i < ci->setLayoutCount; ++i) {
        const auto it = t.sets.find(ci->pSetLayouts[i]);
        if (it == t.sets.end()) ok = false; else desc.sets.push_back(std::get<1>(*it));
    }
    if (ok) t.layouts[*out] = std::move(desc); else t.layouts.erase(*out);
    return r;
}
VKAPI_ATTR void VKAPI_CALL hookDestroyLayout(VkDevice d, VkPipelineLayout h, const VkAllocationCallbacks* al) {
    { auto& t = tables(); std::lock_guard l(t.m); t.layouts.erase(h); }
    origDestroyLayout(d, h, al);
}

struct StageDesc {
    uint32_t stage = 0, flags = 0; uint64_t hash = 0; std::vector<VkSpecializationMapEntry> map; std::vector<uint8_t> data;
    void ser(Ar& a) { a.pod(stage); a.pod(flags); a.pod(hash); a.vec(map); a.vec(data); }
};
constexpr uint32_t H_VI = 1, H_IA = 2, H_TESS = 4, H_VP = 8, H_RS = 16, H_MS = 32, H_DS = 64, H_BLEND = 128, H_DYN = 256, H_RENDER = 512, H_PASS = 1024;
}  // namespace

// Pointer members of the Vulkan structs are always nulled here; the replay re-wires them from the vectors.
struct Entry {
    bool compute = false; uint32_t flags = 0, has = 0;
    LayoutDesc layout; std::vector<StageDesc> stages;
    VkPipelineVertexInputStateCreateInfo vi{}; std::vector<VkVertexInputBindingDescription> vib; std::vector<VkVertexInputAttributeDescription> via;
    VkPipelineInputAssemblyStateCreateInfo ia{}; VkPipelineTessellationStateCreateInfo tess{};
    VkPipelineViewportStateCreateInfo vp{}; std::vector<VkViewport> viewports; std::vector<VkRect2D> scissors;
    VkPipelineRasterizationStateCreateInfo rs{}; VkPipelineMultisampleStateCreateInfo ms{}; std::vector<uint32_t> sampleMask;
    VkPipelineDepthStencilStateCreateInfo ds{};
    VkPipelineColorBlendStateCreateInfo blend{}; std::vector<VkPipelineColorBlendAttachmentState> attachments;
    VkPipelineDynamicStateCreateInfo dyn{}; std::vector<VkDynamicState> dynamics;
    VkPipelineRenderingCreateInfo rendering{}; std::vector<VkFormat> formats;
    RenderPassDesc pass; uint32_t subpass = 0;   // H_PASS: a legacy render pass pipeline, replayed against an equivalent pass
    uint64_t prio = UINT64_MAX;   // first-bind sequence of the run that wrote it; unbound pipelines sort last
    uint64_t key = 0;
    void ser(Ar& a) {
        a.pod(compute); a.pod(flags); a.pod(has); layout.ser(a);
        uint32_t n = static_cast<uint32_t>(stages.size()); a.pod(n);
        if (!a.writing) { if (n > 8) { a.bad = true; n = 0; } stages.assign(n, StageDesc{}); }
        for (auto& s : stages) s.ser(a);
        a.pod(vi); a.vec(vib); a.vec(via); a.pod(ia); a.pod(tess); a.pod(vp); a.vec(viewports); a.vec(scissors);
        a.pod(rs); a.pod(ms); a.vec(sampleMask); a.pod(ds); a.pod(blend); a.vec(attachments); a.pod(dyn); a.vec(dynamics); a.pod(rendering); a.vec(formats);
        if (has & H_PASS) { pass.ser(a); a.pod(subpass); }
    }
    std::vector<uint8_t> bytes() { std::vector<uint8_t> b; Ar a{true, &b}; ser(a); return b; }
    void finish() { const auto b = bytes(); key = fnv(b.data(), b.size()); }
};
void EntryDeleter::operator()(Entry* e) const { delete e; }
uint64_t keyOf(const Entry& e) { return e.key; }

namespace {
// The archive keeps the Vulkan struct layout for manifest compatibility. Strip padding from
// captured state so equivalent descriptors from different call sites always have the same key.
void clearPaddingBetween(auto& object, const auto& left, const auto& right) {
    auto* bytes = reinterpret_cast<unsigned char*>(&object);
    const auto begin = static_cast<size_t>(reinterpret_cast<const unsigned char*>(&left) - bytes) + sizeof(left);
    const auto end = static_cast<size_t>(reinterpret_cast<const unsigned char*>(&right) - bytes);
    std::memset(bytes + begin, 0, end - begin);
}

void clearTrailingPadding(auto& object, const auto& last) {
    auto* bytes = reinterpret_cast<unsigned char*>(&object);
    const auto begin = static_cast<size_t>(reinterpret_cast<const unsigned char*>(&last) - bytes) + sizeof(last);
    std::memset(bytes + begin, 0, sizeof(object) - begin);
}

void normalizeGraphicsState(Entry& e) {
    // A dynamic viewport or scissor is set per draw: the driver ignores the create-info value, so the key must too (no window-size-bound recipes).
    dropDynamicViewportState(e.dynamics, e.viewports, e.scissors);
    clearPaddingBetween(e.vi, e.vi.sType, e.vi.pNext);
    clearPaddingBetween(e.vi, e.vi.vertexAttributeDescriptionCount, e.vi.pVertexAttributeDescriptions);
    clearPaddingBetween(e.ia, e.ia.sType, e.ia.pNext);
    clearTrailingPadding(e.ia, e.ia.primitiveRestartEnable);
    clearPaddingBetween(e.tess, e.tess.sType, e.tess.pNext);
    clearTrailingPadding(e.tess, e.tess.patchControlPoints);
    clearPaddingBetween(e.vp, e.vp.sType, e.vp.pNext);
    clearPaddingBetween(e.vp, e.vp.scissorCount, e.vp.pScissors);
    clearPaddingBetween(e.rs, e.rs.sType, e.rs.pNext);
    clearTrailingPadding(e.rs, e.rs.lineWidth);
    clearPaddingBetween(e.ms, e.ms.sType, e.ms.pNext);
    clearPaddingBetween(e.ms, e.ms.minSampleShading, e.ms.pSampleMask);
    clearTrailingPadding(e.ms, e.ms.alphaToOneEnable);
    clearPaddingBetween(e.ds, e.ds.sType, e.ds.pNext);
    clearTrailingPadding(e.ds, e.ds.maxDepthBounds);
    clearPaddingBetween(e.blend, e.blend.sType, e.blend.pNext);
    clearPaddingBetween(e.blend, e.blend.attachmentCount, e.blend.pAttachments);
    clearPaddingBetween(e.dyn, e.dyn.sType, e.dyn.pNext);
    clearPaddingBetween(e.dyn, e.dyn.dynamicStateCount, e.dyn.pDynamicStates);
    clearPaddingBetween(e.rendering, e.rendering.sType, e.rendering.pNext);
    clearPaddingBetween(e.rendering, e.rendering.colorAttachmentCount, e.rendering.pColorAttachmentFormats);
}

struct Capture {
    const ShaderFn& shaders; Entry& e; bool ok = true;
    void stage(const VkPipelineShaderStageCreateInfo& s) {
        StageDesc d; d.stage = s.stage; d.flags = s.flags;
        if (s.pNext || !s.pName || std::strcmp(s.pName, "main")) ok = false;
        const uint32_t* code = nullptr; size_t words = 0;
        if (!shaders(s.module, d.hash, code, words)) { ok = false; }
        if (const auto* si = s.pSpecializationInfo) {
            d.map.assign(si->pMapEntries, si->pMapEntries + si->mapEntryCount);
            d.data.assign(static_cast<const uint8_t*>(si->pData), static_cast<const uint8_t*>(si->pData) + si->dataSize);
        }
        e.stages.push_back(std::move(d));
    }
    void layout(VkPipelineLayout l) {
        auto& t = tables(); std::lock_guard g(t.m); const auto it = t.layouts.find(l);
        if (it == t.layouts.end()) ok = false; else e.layout = std::get<1>(*it);
    }
};
// Shader blobs: content hash -> words, shared by the session and the manifest.
struct ShaderStore { std::mutex m; std::unordered_map<uint64_t, std::shared_ptr<const std::vector<uint32_t>>> byHash; };
ShaderStore& store() { static auto* s = new ShaderStore; return *s; }
ShaderFn recording(const ShaderFn& inner) {
    return [&inner](VkShaderModule m, uint64_t& h, const uint32_t*& code, size_t& words) {
        if (!inner(m, h, code, words)) return false;
        auto& s = store(); std::lock_guard l(s.m);
        // File-supplied hashes alone cannot authorize binding a worker's shader.
        if (const auto it = s.byHash.find(h); it != s.byHash.end())
            return it->second->size() == words && std::equal(it->second->begin(), it->second->end(), code);
        s.byHash[h] = std::make_shared<const std::vector<uint32_t>>(code, code + words);
        return true;
    };
}
}  // namespace

EntryPtr captureGraphics(const VkGraphicsPipelineCreateInfo& in, const ShaderFn& shaders) {
    EntryPtr p(new Entry()); Entry& e = *p;   // value-initialised: the key hashes the structs' bytes, so unassigned members' padding must be zero, not heap garbage
    const ShaderFn rec = recording(shaders); Capture c{rec, e};
    if ((in.flags & VK_PIPELINE_CREATE_DERIVATIVE_BIT) || in.basePipelineHandle) return nullptr;
    if (in.renderPass) {
        auto& t = tables(); std::lock_guard g(t.m); const bool seen = t.passes.count(in.renderPass) != 0;
        if (!seen || in.pNext) return nullptr;   // a pass this layer did not see created, or a pass plus dynamic rendering: not replayable
        e.pass = t.passes.at(in.renderPass); e.subpass = in.subpass; e.has |= H_PASS;
    }
    e.flags = in.flags;
    for (uint32_t i = 0; i < in.stageCount; ++i) c.stage(in.pStages[i]);
    c.layout(in.layout);
    if (in.pNext) {
        const auto* base = static_cast<const VkBaseInStructure*>(in.pNext);
        if (base->sType == VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO && !base->pNext) {
            const auto& src = *static_cast<const VkPipelineRenderingCreateInfo*>(in.pNext);
            std::memset(&e.rendering, 0, sizeof e.rendering);   // field by field: a struct copy carries the source's padding bytes, which the key hashes
            e.rendering.sType = src.sType; e.rendering.viewMask = src.viewMask; e.rendering.colorAttachmentCount = src.colorAttachmentCount;
            e.rendering.pColorAttachmentFormats = src.pColorAttachmentFormats;
            e.rendering.depthAttachmentFormat = src.depthAttachmentFormat; e.rendering.stencilAttachmentFormat = src.stencilAttachmentFormat;
            e.has |= H_RENDER;
            if (e.rendering.colorAttachmentCount) e.formats.assign(e.rendering.pColorAttachmentFormats, e.rendering.pColorAttachmentFormats + e.rendering.colorAttachmentCount);
            e.rendering.pColorAttachmentFormats = nullptr;
        } else return nullptr;
    }
    if (in.pVertexInputState) { e.vi = *in.pVertexInputState; e.has |= H_VI; if (e.vi.pNext) return nullptr;
        if (e.vi.vertexBindingDescriptionCount) e.vib.assign(e.vi.pVertexBindingDescriptions, e.vi.pVertexBindingDescriptions + e.vi.vertexBindingDescriptionCount);
        if (e.vi.vertexAttributeDescriptionCount) e.via.assign(e.vi.pVertexAttributeDescriptions, e.vi.pVertexAttributeDescriptions + e.vi.vertexAttributeDescriptionCount);
        e.vi.pVertexBindingDescriptions = nullptr; e.vi.pVertexAttributeDescriptions = nullptr; }
    if (in.pInputAssemblyState) { e.ia = *in.pInputAssemblyState; e.has |= H_IA; if (e.ia.pNext) return nullptr; }
    if (in.pTessellationState) { e.tess = *in.pTessellationState; e.has |= H_TESS; if (e.tess.pNext) return nullptr; }
    if (in.pViewportState) { e.vp = *in.pViewportState; e.has |= H_VP; if (e.vp.pNext) return nullptr;
        if (e.vp.pViewports) e.viewports.assign(e.vp.pViewports, e.vp.pViewports + e.vp.viewportCount);
        if (e.vp.pScissors) e.scissors.assign(e.vp.pScissors, e.vp.pScissors + e.vp.scissorCount);
        e.vp.pViewports = nullptr; e.vp.pScissors = nullptr; }
    if (in.pRasterizationState) { e.rs = *in.pRasterizationState; e.has |= H_RS; if (e.rs.pNext) return nullptr; }
    if (in.pMultisampleState) { e.ms = *in.pMultisampleState; e.has |= H_MS; if (e.ms.pNext) return nullptr;
        if (e.ms.pSampleMask) e.sampleMask.assign(e.ms.pSampleMask, e.ms.pSampleMask + (static_cast<uint32_t>(e.ms.rasterizationSamples) + 31) / 32);
        e.ms.pSampleMask = nullptr; }
    if (in.pDepthStencilState) { e.ds = *in.pDepthStencilState; e.has |= H_DS; if (e.ds.pNext) return nullptr; }
    if (in.pColorBlendState) { e.blend = *in.pColorBlendState; e.has |= H_BLEND; if (e.blend.pNext) return nullptr;
        if (e.blend.attachmentCount) e.attachments.assign(e.blend.pAttachments, e.blend.pAttachments + e.blend.attachmentCount);
        e.blend.pAttachments = nullptr; }
    if (in.pDynamicState) { e.dyn = *in.pDynamicState; e.has |= H_DYN; if (e.dyn.pNext) return nullptr;
        if (e.dyn.dynamicStateCount) e.dynamics.assign(e.dyn.pDynamicStates, e.dyn.pDynamicStates + e.dyn.dynamicStateCount);
        e.dyn.pDynamicStates = nullptr; }
    if (!c.ok) return nullptr;
    normalizeGraphicsState(e);
    e.finish(); return p;
}
EntryPtr captureCompute(const VkComputePipelineCreateInfo& in, const ShaderFn& shaders) {
    EntryPtr p(new Entry()); Entry& e = *p;   // value-initialised: the key hashes the structs' bytes, so unassigned members' padding must be zero, not heap garbage
    const ShaderFn rec = recording(shaders); Capture c{rec, e};
    if ((in.flags & VK_PIPELINE_CREATE_DERIVATIVE_BIT) || in.basePipelineHandle || in.pNext) return nullptr;
    e.compute = true; e.flags = in.flags; c.stage(in.stage); c.layout(in.layout);
    if (!c.ok) return nullptr;
    e.finish(); return p;
}

namespace {
// ---- session + manifest + workers ----
struct Job {
    std::unique_ptr<Entry> e;
    ReplaySlot<VkPipeline> slot;
    bool stale = false;
    int island = -1;
    std::string variant{};
    bool recorded = false;
    bool cached = false;   // a worker compiled it: creating it again reads the pipeline cache
};
struct Pool {
    std::mutex m; std::condition_variable cv;
    VkDevice dev = VK_NULL_HANDLE; VkPipelineCache cache = VK_NULL_HANDLE;
    std::filesystem::path path; uint64_t buildId = 0; bool running = false, stopping = false;
    bool awaitingScene = false;
    std::deque<Job> jobs;   // publishing scene recipes cannot invalidate a worker or claim's Job reference
    std::unordered_map<uint64_t, size_t> byKey;
    std::deque<Job*> work;   // order can change without moving a live job
    std::packaged_task<void()> specialization;
    struct Module { std::once_flag once; VkShaderModule handle = VK_NULL_HANDLE; };
    std::unordered_map<uint64_t, Module> modules;   // stable references until stop joins every worker
    std::vector<std::thread> threads; Stats st;
    std::atomic<bool> firstJobLogged{false}, drainedLogged{false}; double startedAt = 0;   // startedAt: process clock of startup_phase(), seconds
    unsigned inFlight = 0;   // jobs a worker has taken and not finished, under m
    // This run: key -> entry, with the order pipelines were first bound.
    std::map<uint64_t, std::unique_ptr<Entry>> session; uint64_t bindSeq = 0; bool changed = false;
    std::unordered_map<uint64_t, uint64_t> userPriority;
    std::vector<IslandStats> islands;   // registry accounting, indexed by Job::island
};
Pool& pool() { static auto* p = new Pool; return *p; }
std::atomic<void (*)()> g_cacheFilled{nullptr};
constexpr uint32_t kMagic = 0x57324D43;
constexpr uint32_t kVersion = 2;

// ---- device validation: a recipe is replayed only when everything it names exists and is enabled on this device ----
struct Device {
    VkPhysicalDevice phys = VK_NULL_HANDLE; DeviceCaps caps; uint64_t capsHash = 0; bool set = false;
    uint32_t maxPush = 128, maxSets = 4, maxPerStageSampled = 16, maxPerStageSampledUab = 0;
    uint32_t vendorId = 0; VkSubgroupFeatureFlags subgroupOps = 0; VkShaderStageFlags subgroupStages = 0;
};
Device& device() { static auto* d = new Device; return *d; }
// The stage list shape a replay indexes (checked for every recipe, also one this device recorded: the file is still just bytes).
const char* structuralProblem(const Entry& e) {
    std::vector<uint32_t> st; st.reserve(e.stages.size());
    for (auto& s : e.stages) st.push_back(static_cast<uint32_t>(s.stage));
    return stageShapeProblem(e.compute, st);
}
// What capture never writes, so only a damaged file holds it: a pointer in a stored struct, a count that differs from the array beside it, an index past its table.
// Checked before either trust path: replay hands all of it to the driver.
const char* recordProblem(const Entry& e) {
    if (const auto bad = recordShapeProblem({e.vi.pNext, e.vi.pVertexBindingDescriptions, e.vi.pVertexAttributeDescriptions, e.ia.pNext, e.tess.pNext,
            e.vp.pNext, e.vp.pViewports, e.vp.pScissors, e.rs.pNext, e.ms.pNext, e.ms.pSampleMask, e.ds.pNext, e.blend.pNext, e.blend.pAttachments,
            e.dyn.pNext, e.dyn.pDynamicStates, e.rendering.pNext, e.rendering.pColorAttachmentFormats},
            {{e.vi.vertexBindingDescriptionCount, e.vib.size()}, {e.vi.vertexAttributeDescriptionCount, e.via.size()},
             {e.vp.viewportCount, e.viewports.size(), true}, {e.vp.scissorCount, e.scissors.size(), true},
             {(static_cast<uint64_t>(e.ms.rasterizationSamples) + 31) / 32, e.sampleMask.size(), true},
             {e.blend.attachmentCount, e.attachments.size()}, {e.dyn.dynamicStateCount, e.dynamics.size()},
             {e.rendering.colorAttachmentCount, e.formats.size()}}))
        return bad;
    for (auto& s : e.layout.sets) {
        for (auto& b : s.bindings) if (b.pImmutableSamplers) return "serialized_pointer";
        if (s.hasBf && s.bf.size() != s.bindings.size()) return "array_count";
    }
    for (auto& st : e.stages) if (!specializationFits(st.map, st.data.size())) return "specialization";
    const size_t n = e.pass.attachments.size();
    for (auto& sp : e.pass.subpasses) {
        if (!sp.resolve.empty() && sp.resolve.size() != sp.color.size()) return "array_count";
        if (sp.hasDepth && !attachmentFits(sp.depth.attachment, n)) return "attachment_index";
        for (const auto* refs : {&sp.input, &sp.color, &sp.resolve})
            for (auto& r : *refs) if (!attachmentFits(r.attachment, n)) return "attachment_index";
        for (const uint32_t i : sp.preserve) if (i >= n) return "attachment_index";
    }
    if ((e.has & H_PASS) && e.subpass >= e.pass.subpasses.size()) return "render_pass";
    return nullptr;
}
// nullptr when the device can run the recipe, else the reason (fail closed: anything not recognised is a reason).
const char* validate(const Entry& e) {
    const Device& d = device(); const DeviceCaps& c = d.caps;
    if (e.flags != 0) return "pipeline_flags";
    if (e.has & H_TESS) return "tessellation";
    if (const auto bad = structuralProblem(e)) return bad;
    VkShaderStageFlags stagesSeen = 0;
    for (auto& st : e.stages) {
        if (st.stage != VK_SHADER_STAGE_VERTEX_BIT && st.stage != VK_SHADER_STAGE_FRAGMENT_BIT && st.stage != VK_SHADER_STAGE_COMPUTE_BIT) return "stage";
        stagesSeen |= st.stage;
        std::shared_ptr<const std::vector<uint32_t>> code;
        { auto& s = store(); std::lock_guard l(s.m); const auto it = s.byHash.find(st.hash); if (it == s.byHash.end()) return "missing_spirv"; code = std::get<1>(*it); }
        const SpvReq rq = scanSpv(*code);
        if (!rq.ok) return "spv_malformed";
        for (const uint32_t cap : rq.caps) switch (cap) {
            case 1: case 49: case 50: break;   // Shader, StorageImageExtendedFormats, ImageQuery
            case 61: if (!(d.subgroupOps & VK_SUBGROUP_FEATURE_BASIC_BIT) || !(d.subgroupStages & st.stage)) return "spv_subgroup"; break;
            case 63: if (!(d.subgroupOps & VK_SUBGROUP_FEATURE_ARITHMETIC_BIT) || !(d.subgroupStages & st.stage)) return "spv_subgroup"; break;
            case 64: if (!(d.subgroupOps & VK_SUBGROUP_FEATURE_BALLOT_BIT) || !(d.subgroupStages & st.stage)) return "spv_subgroup"; break;
            case 11: if (!c.shaderInt64) return "spv_int64"; break;   // Int64 (the Slang terrain sun shader's VBO load)
            case 25: if (!c.shaderImageGatherExtended) return "spv_image_gather_extended"; break;   // ImageGatherExtended (terrain_tier1_baked.frag); needs the device feature enabled
            case 4427: if (!c.drawParameters) return "spv_draw_parameters"; break;
            case 4472: if (!c.rayQuery) return "spv_ray_query"; break;
            case 5301: case 5302: case 5307: if (!c.runtimeDescriptorArray || !c.sampledImageNonUniform) return "spv_descriptor_indexing"; break;
            case 5347: if (!c.bufferDeviceAddress) return "spv_buffer_device_address"; break;
            default: return "spv_capability";
        }
        for (auto& x : rq.exts) {
            if (x == "SPV_KHR_storage_buffer_storage_class") continue;
            if (x == "SPV_KHR_ray_query") { if (!c.rayQuery) return "spv_ray_query"; continue; }
            if (x == "SPV_KHR_physical_storage_buffer") { if (!c.bufferDeviceAddress) return "spv_buffer_device_address"; continue; }
            if (x == "SPV_KHR_shader_draw_parameters") { if (!c.drawParameters) return "spv_draw_parameters"; continue; }
            if (x == "SPV_EXT_descriptor_indexing") { if (!c.runtimeDescriptorArray) return "spv_descriptor_indexing"; continue; }
            return "spv_extension";
        }
    }
    if (e.layout.flags != 0) return "layout_flags";
    if (e.layout.sets.size() > d.maxSets) return "layout_sets";
    for (auto& r : e.layout.push) if (r.offset + r.size > d.maxPush) return "layout_push";
    for (auto& s : e.layout.sets) {
        if (s.flags & ~VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT) return "set_flags";
        if ((s.flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT) && !c.updateAfterBindSampled) return "set_update_after_bind";
        bool anyFlags = false;
        for (auto f : s.bf) {
            if (f & ~(VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT)) return "binding_flags";
            if (f) anyFlags = true;
            if ((f & VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT) && !c.updateAfterBindSampled) return "binding_update_after_bind";
            if ((f & VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT) && !c.partiallyBound) return "binding_partially_bound";
            if ((f & VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT) && !c.runtimeDescriptorArray) return "binding_variable_count";
        }
        for (auto& b : s.bindings) {
            if (b.descriptorType == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR) { if (!c.rayQuery) return "descriptor_accel_struct"; }
            else if (static_cast<uint32_t>(b.descriptorType) > static_cast<uint32_t>(VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT)) return "descriptor_type";
            if (b.descriptorCount > 1) {
                const uint32_t limit = anyFlags ? d.maxPerStageSampledUab : d.maxPerStageSampled;
                if (b.descriptorCount > std::max(limit, 1u)) return "descriptor_count";
            }
        }
    }
    if (e.compute) return nullptr;
    if (stagesSeen & VK_SHADER_STAGE_COMPUTE_BIT) return "stage_mix";
    if (e.has & H_RENDER) {
        for (auto f : e.formats) {
            if (f == VK_FORMAT_UNDEFINED) continue;   // an unused colour slot
            VkFormatProperties fp{}; vkGetPhysicalDeviceFormatProperties(d.phys, f, &fp);
            if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) return "color_format";
        }
        for (size_t ai = 0; ai < e.attachments.size(); ++ai) if (const auto& at = e.attachments[ai]; at.blendEnable) {
            // Attachment ai blends into colour format ai (an attachment past the format list or on an unused slot blends nothing).
            const VkFormat bf = ai < e.formats.size() ? e.formats[ai] : VK_FORMAT_UNDEFINED;
            if (bf != VK_FORMAT_UNDEFINED) { VkFormatProperties fp{}; vkGetPhysicalDeviceFormatProperties(d.phys, bf, &fp); if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)) return "blend_format"; }
            for (VkBlendFactor f : {at.srcColorBlendFactor, at.dstColorBlendFactor, at.srcAlphaBlendFactor, at.dstAlphaBlendFactor})
                if (f >= VK_BLEND_FACTOR_SRC1_COLOR && f <= VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA) return "dual_source_blend";
        }
        for (const VkFormat f : {e.rendering.depthAttachmentFormat, e.rendering.stencilAttachmentFormat}) if (f != VK_FORMAT_UNDEFINED) {
            VkFormatProperties fp{}; vkGetPhysicalDeviceFormatProperties(d.phys, f, &fp);
            if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) return "depth_format";
        }
        if (e.rendering.viewMask) return "multiview";
    }
    if (e.has & H_PASS) {
        if (e.subpass >= e.pass.subpasses.size() || e.pass.flags != 0) return "render_pass";
        for (auto& at : e.pass.attachments) {
            if (at.flags != 0 || at.samples != VK_SAMPLE_COUNT_1_BIT) return "render_pass_attachment";
            VkFormatProperties fp{}; vkGetPhysicalDeviceFormatProperties(d.phys, at.format, &fp);
            if (!(fp.optimalTilingFeatures & (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))) return "render_pass_format";
        }
        const SubpassDesc& sp = e.pass.subpasses[e.subpass];
        for (size_t ai = 0; ai < e.attachments.size(); ++ai) if (e.attachments[ai].blendEnable) {
            const uint32_t ref = ai < sp.color.size() ? sp.color[ai].attachment : VK_ATTACHMENT_UNUSED;
            if (ref != VK_ATTACHMENT_UNUSED && ref < e.pass.attachments.size()) {
                VkFormatProperties fp{}; vkGetPhysicalDeviceFormatProperties(d.phys, e.pass.attachments[ref].format, &fp);
                if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)) return "blend_format";
            }
            for (VkBlendFactor f : {e.attachments[ai].srcColorBlendFactor, e.attachments[ai].dstColorBlendFactor, e.attachments[ai].srcAlphaBlendFactor, e.attachments[ai].dstAlphaBlendFactor})
                if (f >= VK_BLEND_FACTOR_SRC1_COLOR && f <= VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA) return "dual_source_blend";
        }
    }
    for (auto& a : e.via) { VkFormatProperties fp{}; vkGetPhysicalDeviceFormatProperties(d.phys, a.format, &fp); if (!(fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)) return "vertex_format"; }
    if ((e.has & H_RS) && e.rs.depthClampEnable && !c.depthClamp) return "depth_clamp";
    if ((e.has & H_RS) && e.rs.polygonMode != VK_POLYGON_MODE_FILL && !c.fillModeNonSolid) return "polygon_mode";
    if ((e.has & H_RS) && e.rs.lineWidth != 1.0f) return "line_width";
    if ((e.has & H_DS) && e.ds.depthBoundsTestEnable) return "depth_bounds";
    if ((e.has & H_MS) && (e.ms.rasterizationSamples != VK_SAMPLE_COUNT_1_BIT || e.ms.sampleShadingEnable || e.ms.alphaToOneEnable)) return "multisample";
    if (e.has & H_BLEND) {
        if (e.blend.logicOpEnable) return "logic_op";
        for (size_t i = 1; i < e.attachments.size(); ++i) if (std::memcmp(&e.attachments[i], &e.attachments[0], sizeof e.attachments[0]) && !c.independentBlend) return "independent_blend";
    }
    return nullptr;
}

// Variants share their vertex or fragment code. Serialize creation only for
// identical SPIR-V, keeping driver calls outside the queue and blob locks.
static VkShaderModule replayModule(Pool& p, uint64_t hash) {
    auto& module = [&]() -> Pool::Module& {
        std::lock_guard l(p.m);
        return p.modules[hash];
    }();
    std::call_once(module.once, [&] {
        std::shared_ptr<const std::vector<uint32_t>> code;
        {
            auto& s = store(); std::lock_guard l(s.m);
            const auto it = s.byHash.find(hash);
            if (it == s.byHash.end()) return;
            code = it->second;
        }
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = code->size() * sizeof(uint32_t);
        ci.pCode = code->data();
        VkShaderModule h = VK_NULL_HANDLE;
        if (vkCreateShaderModule(p.dev, &ci, nullptr, &h) == VK_SUCCESS) module.handle = h;
    });
    return module.handle;
}

VkPipeline replay(Pool& p, const Entry& e) {
    std::vector<VkDescriptorSetLayout> sets; VkPipelineLayout pl = VK_NULL_HANDLE; VkPipeline pipe = VK_NULL_HANDLE; VkRenderPass rp = VK_NULL_HANDLE; bool ok = true;
    std::vector<VkPipelineShaderStageCreateInfo> stages(e.stages.size()); std::vector<VkSpecializationInfo> specs(e.stages.size());
    for (size_t i = 0; ok && i < e.stages.size(); ++i) {
        const VkShaderModule m = replayModule(p, e.stages[i].hash);
        if (!m) { ok = false; break; }
        auto& d = e.stages[i]; stages[i] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}; stages[i].flags = d.flags; stages[i].stage = static_cast<VkShaderStageFlagBits>(d.stage);
        stages[i].module = m; stages[i].pName = "main";
        if (!d.map.empty()) { specs[i] = {static_cast<uint32_t>(d.map.size()), d.map.data(), d.data.size(), d.data.data()}; stages[i].pSpecializationInfo = &specs[i]; }
    }
    for (size_t i = 0; ok && i < e.layout.sets.size(); ++i) {
        auto& sd = e.layout.sets[i];
        VkDescriptorSetLayoutBindingFlagsCreateInfo bfi{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO}; bfi.bindingCount = static_cast<uint32_t>(sd.bf.size()); bfi.pBindingFlags = sd.bf.data();
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; ci.flags = sd.flags; ci.bindingCount = static_cast<uint32_t>(sd.bindings.size()); ci.pBindings = sd.bindings.data();
        if (sd.hasBf && !sd.bf.empty()) ci.pNext = &bfi;
        VkDescriptorSetLayout l = VK_NULL_HANDLE; if (origCreateSet(p.dev, &ci, nullptr, &l) != VK_SUCCESS) { ok = false; break; } sets.push_back(l);
    }
    if (ok) {
        VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; ci.flags = e.layout.flags; ci.setLayoutCount = static_cast<uint32_t>(sets.size()); ci.pSetLayouts = sets.data();
        ci.pushConstantRangeCount = static_cast<uint32_t>(e.layout.push.size()); ci.pPushConstantRanges = e.layout.push.data();
        ok = origCreateLayout(p.dev, &ci, nullptr, &pl) == VK_SUCCESS;
    }
    if (e.compute && stages.size() != 1) ok = false;   // a compute recipe is one stage (never index an empty list)
    if (ok && e.compute) {
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; ci.flags = e.flags; ci.stage = stages[0]; ci.layout = pl;
        ok = vkCreateComputePipelines(p.dev, p.cache, 1, &ci, nullptr, &pipe) == VK_SUCCESS;
    } else if (ok) {
        if (e.has & H_PASS) {   // an equivalent render pass: compatible by structure, so the driver compiles the same pipeline
            std::vector<VkSubpassDescription> subs(e.pass.subpasses.size());
            for (size_t i = 0; i < subs.size(); ++i) {
                const SubpassDesc& sd = e.pass.subpasses[i]; VkSubpassDescription& s = subs[i];
                s.flags = sd.flags; s.pipelineBindPoint = static_cast<VkPipelineBindPoint>(sd.bindPoint);
                s.inputAttachmentCount = static_cast<uint32_t>(sd.input.size()); s.pInputAttachments = sd.input.data();
                s.colorAttachmentCount = static_cast<uint32_t>(sd.color.size()); s.pColorAttachments = sd.color.data();
                s.pResolveAttachments = sd.resolve.empty() ? nullptr : sd.resolve.data();
                s.pDepthStencilAttachment = sd.hasDepth ? &sd.depth : nullptr;
                s.preserveAttachmentCount = static_cast<uint32_t>(sd.preserve.size()); s.pPreserveAttachments = sd.preserve.data();
            }
            VkRenderPassCreateInfo rci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; rci.flags = e.pass.flags;
            rci.attachmentCount = static_cast<uint32_t>(e.pass.attachments.size()); rci.pAttachments = e.pass.attachments.data();
            rci.subpassCount = static_cast<uint32_t>(subs.size()); rci.pSubpasses = subs.data();
            rci.dependencyCount = static_cast<uint32_t>(e.pass.deps.size()); rci.pDependencies = e.pass.deps.data();
            ok = origCreatePass(p.dev, &rci, nullptr, &rp) == VK_SUCCESS;
        }
        // Local copies: the stored structs get their pointers wired here.
        auto vi = e.vi; auto vp = e.vp; auto ms = e.ms; auto blend = e.blend; auto dyn = e.dyn; auto rendering = e.rendering;
        vi.pVertexBindingDescriptions = e.vib.data(); vi.pVertexAttributeDescriptions = e.via.data();
        vp.pViewports = e.viewports.empty() ? nullptr : e.viewports.data(); vp.pScissors = e.scissors.empty() ? nullptr : e.scissors.data();
        ms.pSampleMask = e.sampleMask.empty() ? nullptr : e.sampleMask.data(); blend.pAttachments = e.attachments.data(); dyn.pDynamicStates = e.dynamics.data();
        rendering.pColorAttachmentFormats = e.formats.data();
        VkGraphicsPipelineCreateInfo g{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; g.flags = e.flags; g.stageCount = static_cast<uint32_t>(stages.size()); g.pStages = stages.data(); g.layout = pl;
        if (e.has & H_RENDER) g.pNext = &rendering;
        g.renderPass = rp; g.subpass = e.subpass;
        if (e.has & H_VI) g.pVertexInputState = &vi;
        if (e.has & H_IA) g.pInputAssemblyState = &e.ia;
        if (e.has & H_TESS) g.pTessellationState = &e.tess;
        if (e.has & H_VP) g.pViewportState = &vp;
        if (e.has & H_RS) g.pRasterizationState = &e.rs;
        if (e.has & H_MS) g.pMultisampleState = &ms;
        if (e.has & H_DS) g.pDepthStencilState = &e.ds;
        if (e.has & H_BLEND) g.pColorBlendState = &blend;
        if (e.has & H_DYN) g.pDynamicState = &dyn;
        if (ok) ok = vkCreateGraphicsPipelines(p.dev, p.cache, 1, &g, nullptr, &pipe) == VK_SUCCESS;
    }
    if (!ok && pipe) vkDestroyPipeline(p.dev, pipe, nullptr);
    if (rp) origDestroyPass(p.dev, rp, nullptr);
    if (pl) origDestroyLayout(p.dev, pl, nullptr);
    for (auto l : sets) origDestroySet(p.dev, l, nullptr);
    return ok ? pipe : VK_NULL_HANDLE;
}
void workerMain(bool serveRequests) {
    Pool& p = pool();
    mc2::platform::BelowNormalThreadPriority();   // on a few-core CPU the main thread's loading work wins
    for (;;) {
        Job* job = nullptr;
        size_t jobCount = 0;
        {   std::unique_lock l(p.m);
            p.cv.wait(l, [&] {
                while (!p.work.empty() && !p.work.front()->slot.pending()) p.work.pop_front();
                return p.stopping || !p.work.empty() || p.specialization.valid() || (!p.awaitingScene && !serveRequests);
            });
            if (!p.stopping && p.work.empty() && p.specialization.valid()) {
                // Compilation re-enters infra and may claim a replayed recipe.
                // Never hold the pool lock across either call.
                auto task = std::move(p.specialization);
                l.unlock();
                task();
                continue;
            }
            if (p.stopping || p.work.empty()) return;
            job = p.work.front(); p.work.pop_front(); job->slot.begin(); ++p.inFlight;
            jobCount = p.jobs.size();
        }
        const auto t0 = std::chrono::steady_clock::now();
        if (!p.firstJobLogged.exchange(true) && (mc2::gate::get<"MC2_DIAG_VERBOSE">() || mc2_diag::tagRequested("VK_BG_PIPE")))
            std::fprintf(stderr, "[VK_BG_PIPE v1] first_worker_job_ms_after_device_init=%.1f jobs=%zu\n", (startup_elapsed() - p.startedAt) * 1000.0, jobCount);
        const VkPipeline pipe = replay(p, *job->e);
        const bool ok = pipe != VK_NULL_HANDLE;
        // The worker only fills the pipeline cache. Its pipeline is made with its own short-lived layouts, which NVIDIA drivers still read when the
        // pipeline is bound (crash in record_terrain_cmds on two cards): it is never handed to the game.
        if (ok) vkDestroyPipeline(p.dev, pipe, nullptr);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        bool drained = false;
        {   std::lock_guard l(p.m); job->slot.finish(VK_NULL_HANDLE); job->cached = ok; ++(ok ? p.st.compiled : p.st.failed); p.st.workerMs += ms;
            --p.inFlight;
            while (!p.work.empty() && !p.work.front()->slot.pending()) p.work.pop_front();
            drained = p.inFlight == 0 && p.work.empty() && !p.awaitingScene && !p.drainedLogged.exchange(true);
            if (job->island >= 0) {
                auto& island = p.islands[job->island];
                ++(ok ? island.completed : island.failed);
                island.workerMs += ms;
            }
        }
        if (drained) startup_phase("shader_queue_drained");
        p.cv.notify_all();
        if (const auto mark = g_cacheFilled.load(std::memory_order_acquire); ok && mark) mark();
    }
}
// `damaged`: a manifest of this format that does not read clean (truncated, a shader whose bytes are not its id, a record capture never writes). Nothing of it is used.
std::optional<uint64_t> loadManifest(Pool& p, const std::filesystem::path& file, std::vector<std::unique_ptr<Entry>>& out, const std::unordered_set<uint64_t>& current, bool& stale, bool& damaged) {
    stale = false; damaged = false;
    std::ifstream in(file, std::ios::binary | std::ios::ate); if (!in) return std::nullopt; // data-path-seam: own cache/seed manifest file, not game data
    const auto size = static_cast<size_t>(in.tellg()); if (size < 8 || size > (256u << 20)) return std::nullopt;
    std::vector<uint8_t> buf(size); in.seekg(0); in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size)); if (!in) return std::nullopt;
    Ar a{false, &buf}; uint32_t magic = 0, ver = 0, nShaders = 0, nEntries = 0; uint64_t build = 0, capsHash = 0;
    a.pod(magic); a.pod(ver);
    if (magic != kMagic || ver != kVersion) return std::nullopt;
    a.pod(build); a.pod(capsHash); a.pod(nShaders); a.pod(nEntries);
    if (a.bad || nShaders > (1u << 16) || nEntries > (1u << 16)) { damaged = true; return std::nullopt; }
    stale = build != p.buildId;
    if (stale && current.empty()) return std::nullopt;
    // Shaders reach the shared store only once the whole file has read clean.
    std::unordered_map<uint64_t, std::shared_ptr<const std::vector<uint32_t>>> shaders;
    for (uint32_t i = 0; i < nShaders && !a.bad; ++i) {
        uint64_t h = 0; std::vector<uint32_t> code; a.pod(h); a.vec(code);
        if (a.bad) break;
        if (spvId(code) != h) { damaged = true; return std::nullopt; }
        if (stale && !current.count(h)) continue;   // a module this build no longer ships: its recipes are dropped below
        shaders.try_emplace(h, std::make_shared<const std::vector<uint32_t>>(std::move(code)));
    }
    auto& s = store(); std::lock_guard l(s.m);
    for (uint32_t i = 0; i < nEntries && !a.bad; ++i) {
        auto e = std::make_unique<Entry>(); e->ser(a); a.pod(e->prio);
        if (a.bad) break;
        if (recordProblem(*e)) { damaged = true; return std::nullopt; }
        if (stale) { bool all = true; for (auto& st : e->stages) all = all && current.count(st.hash) && (shaders.count(st.hash) || s.byHash.count(st.hash)); if (!all) continue; }
        if (!e->compute) normalizeGraphicsState(*e);
        e->finish(); out.push_back(std::move(e));
    }
    if (a.bad) { damaged = true; return std::nullopt; }
    for (auto& [h, code] : shaders) s.byHash.try_emplace(h, std::move(code));
    return capsHash;   // a stale list is never trusted as this device's own (listUse gives Validate), but its hash still tells a foreign chip
}
}  // namespace

void installHooks() {
    if (origCreateSet) return;
    origCreateSet = vkCreateDescriptorSetLayout; origDestroySet = vkDestroyDescriptorSetLayout; origCreateLayout = vkCreatePipelineLayout; origDestroyLayout = vkDestroyPipelineLayout;
    origCreatePass = vkCreateRenderPass; origDestroyPass = vkDestroyRenderPass;
    if (!origCreateSet || !origDestroySet || !origCreateLayout || !origDestroyLayout || !origCreatePass || !origDestroyPass) {
        origCreateSet = nullptr; origDestroySet = nullptr; origCreateLayout = nullptr; origDestroyLayout = nullptr; origCreatePass = nullptr; origDestroyPass = nullptr;
        std::fprintf(stderr, "[VK_BG_PIPE v1] hook install skipped: missing Vulkan entry point\n");
        return;
    }
    vkCreateDescriptorSetLayout = hookCreateSet; vkDestroyDescriptorSetLayout = hookDestroySet; vkCreatePipelineLayout = hookCreateLayout; vkDestroyPipelineLayout = hookDestroyLayout;
    vkCreateRenderPass = hookCreatePass; vkDestroyRenderPass = hookDestroyPass;
}

static std::atomic<void (*)()> g_waitPump{nullptr};
void setWaitPump(void (*pump)()) { g_waitPump.store(pump, std::memory_order_release); }
void setCacheFilled(void (*mark)()) { g_cacheFilled.store(mark, std::memory_order_release); }

static VkPipeline takeMatching(Pool& p, Job& j, Entry& entry) {
    // Compare complete normalized descriptions including layouts, pass and
    // specialization data. The hash is only an index. recording() checked SPIR-V.
    if (p.stopping || !j.slot.handle || entry.flags || j.e->bytes() != entry.bytes()) return VK_NULL_HANDLE;
    ++p.st.adopted;
    if (j.island >= 0) ++p.islands[j.island].adopted;
    return j.slot.take();
}

bool trySpecialization(std::packaged_task<void()> task) {
    Pool& p = pool();
    std::unique_lock l(p.m, std::try_to_lock);
    // Leave first-use work ahead of optional compiles. One waiting slot
    // bounds the backlog when both terrain views change together.
    if (!l || p.stopping || !p.st.workers || !p.work.empty() || p.specialization.valid()) return false;
    p.specialization = std::move(task);
    p.cv.notify_all();   // claim waiters share this condition variable
    return true;
}

bool canDefer(std::string_view island, std::string_view variant) {
    Pool& p = pool(); std::lock_guard l(p.m);
    if (p.stopping || !p.st.workers) return false;
    for (const Job& job : p.jobs) {
        if (job.island >= 0 && p.islands[job.island].name == island && job.variant == variant)
            return job.slot.state != ReplaySlot<VkPipeline>::State::Finished || job.slot.handle;
    }
    return false;
}

VkResult request(VkDevice dev, Entry& entry, VkPipeline* out) {
    Pool& p = pool(); std::unique_lock l(p.m, std::try_to_lock);
    if (!l) return VK_NOT_READY;
    const auto it = p.byKey.find(entry.key);
    if (p.stopping || dev != p.dev || !p.st.workers || it == p.byKey.end()) return VK_INCOMPLETE;
    Job& j = p.jobs[it->second];
    if (j.slot.request()) {
        p.work.push_front(&j);
        p.cv.notify_all();
    }
    if (j.slot.pending() || j.slot.running()) return VK_NOT_READY;
    *out = takeMatching(p, j, entry);
    return *out || j.cached ? VK_SUCCESS : VK_INCOMPLETE;
}

VkPipeline claim(VkDevice dev, Entry& entry, bool canTake) {
    Pool& p = pool(); std::unique_lock l(p.m);
    const auto it = p.byKey.find(entry.key);
    if (p.stopping || dev != p.dev || it == p.byKey.end()) return VK_NULL_HANDLE;
    Job& j = p.jobs[std::get<1>(*it)];   // deque references survive publication of scene recipes during an unlocked pump
    if (j.slot.claimPending()) { ++p.st.claimedByMain; if (j.island >= 0) ++p.islands[j.island].claimedByMain; return VK_NULL_HANDLE; }
    if (j.slot.running()) {
        const auto t0 = std::chrono::steady_clock::now();
        const auto pump = g_waitPump.load(std::memory_order_acquire);
        if (!pump) p.cv.wait(l, [&] { return !j.slot.running(); });
        else while (j.slot.running()) {
            if (p.cv.wait_for(l, std::chrono::milliseconds(25), [&] { return !j.slot.running(); })) break;
            l.unlock(); pump(); l.lock();   // the pump may redraw the loading screen, which can create pipelines and claim again
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        ++p.st.waitedOnWorker; p.st.waitMs += ms;
        if (j.island >= 0) { ++p.islands[j.island].waited; p.islands[j.island].waitMs += ms; }
    }
    return canTake ? takeMatching(p, j, entry) : VK_NULL_HANDLE;
}
// The parts of an entry's key, for finding which part differs between a registry recipe and the runtime pipeline that should equal it.
static std::string keyParts(const Entry& src) {
    Entry e = src; normalizeGraphicsState(e); char buf[512]; std::string out;
    const auto h = [&](auto&& f) { std::vector<uint8_t> b; Ar a{true, &b}; f(a); return fnv(b.data(), b.size()); };
    std::snprintf(buf, sizeof buf, "key=%016llx layout=%016llx fmts=%016llx has=%u state=%016llx", static_cast<unsigned long long>(e.key), static_cast<unsigned long long>(h([&](Ar& a) { e.layout.ser(a); })),
        static_cast<unsigned long long>(h([&](Ar& a) { a.vec(e.formats); a.pod(e.rendering); })), e.has,
        static_cast<unsigned long long>(h([&](Ar& a) { a.pod(e.vi); a.vec(e.vib); a.vec(e.via); a.pod(e.ia); a.pod(e.vp); a.pod(e.rs); a.pod(e.ms); a.pod(e.ds); a.pod(e.blend); a.vec(e.attachments); a.pod(e.dyn); a.vec(e.dynamics); })));
    out = buf;
    std::snprintf(buf, sizeof buf, " rest=%016llx(compute=%d flags=%u subpass=%u tess=%016llx)", static_cast<unsigned long long>(h([&](Ar& a) { a.pod(e.compute); a.pod(e.flags); a.pod(e.tess); a.vec(e.viewports); a.vec(e.scissors); a.vec(e.sampleMask); a.pod(e.subpass); e.pass.ser(a); })),
        e.compute ? 1 : 0, e.flags, e.subpass, static_cast<unsigned long long>(fnv(&e.tess, sizeof e.tess)));
    out += buf;
    for (auto& st : e.stages) { std::snprintf(buf, sizeof buf, " st%u[flags=%u map=%016llx]", st.stage, st.flags, static_cast<unsigned long long>(h([&](Ar& a) { std::vector<VkSpecializationMapEntry> m = st.map; a.vec(m); }))); out += buf; }
    for (auto& st : e.stages) { std::snprintf(buf, sizeof buf, " stage%u=%016llx/spec=%016llx(n=%zu)", st.stage, static_cast<unsigned long long>(st.hash), static_cast<unsigned long long>(fnv(st.data.data(), st.data.size())), st.map.size()); out += buf; }
    return out;
}
void created(EntryPtr entry) {
    if (!entry) return;
    Pool& p = pool(); std::lock_guard l(p.m);
    const uint64_t key = entry->key; if (p.session.count(key)) return;
    const auto match = p.byKey.find(key);
    const int island = match == p.byKey.end() ? -1 : p.jobs[std::get<1>(*match)].island;
    if (island >= 0) ++p.islands[island].runtimeMatched;
    if (mc2_diag::tagRequested("VK_PIPEREG") && !entry->compute && !entry->stages.empty()) {
        for (const Job& job : p.jobs) {
            if (job.island < 0 || p.islands[job.island].name != "terrain" || job.e->stages.empty() ||
                job.e->stages.front().hash != entry->stages.front().hash) continue;
            const bool matched = job.e->key == key;
            if (!matched && island >= 0) continue;
            std::fprintf(stderr, "[VK_PIPEREG v1] island=terrain variant=%s matched=%d registry={%s} runtime={%s}\n",
                job.variant.c_str(), matched ? 1 : 0, keyParts(*job.e).c_str(), keyParts(*entry).c_str());
        }
    }
    entry->prio = UINT64_MAX; p.session[key] = std::unique_ptr<Entry>(entry.release());
    // A registry or shipped seed hit says nothing about the user file. In
    // particular the release recorder starts with that file deliberately absent.
    if (!p.userPriority.contains(key)) p.changed = true;
}
void firstBound(uint64_t key) {
    Pool& p = pool(); std::lock_guard l(p.m);
    const auto it = p.session.find(key); if (it == p.session.end() || it->second->prio != UINT64_MAX) return;
    it->second->prio = ++p.bindSeq;
    // Mission prewarm saves before the first play frame. Persist a newly
    // observed bind on shutdown even if every pipeline was already created.
    auto previous = p.userPriority.find(key);
    if (previous == p.userPriority.end() || previous->second == UINT64_MAX) p.changed = true;
}
std::vector<IslandStats> islandStats() { Pool& p = pool(); std::lock_guard l(p.m); return p.islands; }
Stats stats() {
    Pool& p = pool(); std::lock_guard l(p.m); Stats s = p.st;
    s.manifest = 0;   // the jobs that are or were queued; a deferred recipe (other preset, on demand) is not work of this start
    for (const Job& j : p.jobs) s.manifest += j.slot.state != ReplaySlot<VkPipeline>::State::Dormant;
    return s;
}

// Cores this process may run on (affinity-aware: a pinned or containerised run sees only its own).
static unsigned usableCores() {
#if defined(PLATFORM_WINDOWS)
    DWORD_PTR allowed = 0, systemMask = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &allowed, &systemMask) && allowed)
        return static_cast<unsigned>(std::popcount(allowed));
#elif defined(__linux__)
    cpu_set_t set; CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0) return static_cast<unsigned>(CPU_COUNT(&set));
#endif
    return std::max(1u, std::thread::hardware_concurrency());
}
void setDeviceCaps(VkPhysicalDevice physical, const DeviceCaps& caps) {
    Device& d = device(); d.phys = physical; d.caps = caps; d.set = true;
    VkPhysicalDeviceSubgroupProperties sg{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceVulkan12Properties p12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES}; p12.pNext = &sg;
    VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2}; p2.pNext = &p12;
    vkGetPhysicalDeviceProperties2(physical, &p2);
    d.maxPush = p2.properties.limits.maxPushConstantsSize; d.maxSets = p2.properties.limits.maxBoundDescriptorSets;
    d.maxPerStageSampled = p2.properties.limits.maxPerStageDescriptorSampledImages; d.maxPerStageSampledUab = p12.maxPerStageDescriptorUpdateAfterBindSampledImages;
    d.vendorId = p2.properties.vendorID; d.subgroupOps = sg.supportedOperations; d.subgroupStages = sg.supportedStages;
    uint64_t h = fnv(&p2.properties.vendorID, sizeof(uint32_t)); h = fnv(&p2.properties.deviceID, sizeof(uint32_t), h); h = fnv(&p2.properties.driverVersion, sizeof(uint32_t), h);
    h = fnv(&p2.properties.apiVersion, sizeof(uint32_t), h); h = fnv(&caps, sizeof caps, h); d.capsHash = h;
}
// The caller holds the pool lock, including when scene recipes arrive while workers are live.
static void addRegistryRecipes(Pool& p, std::vector<RegistryRecipe>& registry) {
    for (auto& r : registry) {
        int idx = -1;
        for (size_t i = 0; i < p.islands.size(); ++i) if (p.islands[i].name == r.island) idx = static_cast<int>(i);
        if (idx < 0) { idx = static_cast<int>(p.islands.size()); IslandStats fresh; fresh.name = r.island; p.islands.push_back(fresh); }
        IslandStats& is = p.islands[idx]; ++is.enumerated;
        if (!r.entry) { ++is.uncapturable; continue; }
        // A scene can arrive after its first synchronous creation.
        if (p.session.contains(r.entry->key)) { ++is.duplicate; ++is.runtimeMatched; continue; }
        if (const auto why = validate(*r.entry)) { ++is.dropped; if (mc2_diag::tagRequested("VK_PIPEREG")) std::fprintf(stderr, "[VK_PIPEREG v1] island=%s variant=%s dropped=%s\n", r.island.c_str(), r.variant.c_str(), why); continue; }
        if (const auto found = p.byKey.find(r.entry->key); found != p.byKey.end()) {
            ++is.duplicate;
            auto& existing = p.jobs[std::get<1>(*found)];
            if (existing.island < 0) {
                existing.island = idx;
                existing.variant = std::move(r.variant);
            }
            continue;
        }
        p.byKey[r.entry->key] = p.jobs.size(); ++is.accepted; p.jobs.push_back(Job{std::unique_ptr<Entry>(r.entry.release()), {}, false, idx, std::move(r.variant)});
        if (r.onDemand) p.jobs.back().slot.defer();
        else p.work.push_back(&p.jobs.back());
    }
}

void publishSceneRecipes(std::vector<RegistryRecipe> registry) {
    Pool& p = pool();
    {
        std::lock_guard l(p.m);
        if (!p.awaitingScene || p.stopping) return;
        addRegistryRecipes(p, registry);
        // The scene extent arrives after the seed. Don't put its VFX behind
        // every recorded pipeline from other missions and quality settings.
        std::stable_partition(p.work.begin(), p.work.end(), [](const Job* j) { return j->island >= 0; });
        p.awaitingScene = false;
    }
    p.cv.notify_all();
}

void setSceneFormats(VkFormat color, VkFormat normal) { g_sceneColor = color; g_sceneNormal = normal; g_sceneFormatsSet = true; }

void start(VkDevice device_, VkPipelineCache cache, const std::filesystem::path& manifest, const std::filesystem::path& seed, uint64_t buildId, bool enabled, const std::unordered_set<uint64_t>& currentShaders, std::vector<RegistryRecipe> registry, bool awaitScene) {
    Pool& p = pool();
    p.startedAt = startup_elapsed(); p.drainedLogged = false;
    { std::lock_guard l(p.m);
      // Device recreation follows stop/save. No finished slot or first-bind
      // order from the old device may suppress work on its replacement.
      p.work.clear(); p.jobs.clear(); p.byKey.clear(); p.islands.clear(); p.st = {};
      p.session.clear(); p.userPriority.clear(); p.bindSeq = 0; p.changed = false; p.firstJobLogged = false;
      p.dev = device_; p.cache = cache; p.path = manifest; p.buildId = buildId; p.running = true; p.stopping = false; }
    if (!origCreateSet || !device().set) return;
    // A recipe recorded by this same device and configuration is trusted; anything else must pass validate().
    std::vector<std::unique_ptr<Entry>> loaded;
    uint32_t fromUser = 0, fromSeed = 0, dropped = 0, fromOlderBuild = 0, otherPresetKept = 0;
    std::map<std::string, uint32_t> reasons;
    std::unordered_set<uint64_t> freshKeys;
    std::unordered_map<uint64_t, uint64_t> userPriority;
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<std::unique_ptr<Entry>> raw; bool stale = false, damaged = false;
        const auto capsHash = loadManifest(p, pass ? seed : manifest, raw, currentShaders, stale, damaged);
        if (damaged) {
            // The user file is set aside once, so it is not refused again at every start; the shipped seed is never moved.
            const auto aside = std::filesystem::path(manifest).concat(".bad");
            std::error_code ec;
            if (!pass) std::filesystem::rename(manifest, aside, ec);
            mc2::fmt::print_err("[VK_PIPE_WARM] damaged recipe file refused: {}{}\n", mc2::fmt::safe((pass ? seed : manifest).string().c_str()),
                mc2::fmt::safe(pass ? "" : ec ? " (could not be moved)" : " (moved to .bad)"));
        }
        if (!capsHash) continue;
        const ListUse use = listUse(pass != 0, stale, *capsHash, device().capsHash, device().vendorId);
        if (use == ListUse::Skip) {
            std::fprintf(stderr, "[VK_PIPE_WARM] recipe list not replayed: %s\n", pass ? "shipped seed on Intel graphics" : "recorded on another graphics chip or driver");
            continue;
        }
        const bool trusted = use == ListUse::Trusted;
        for (auto& e : raw) {
            if (const auto why = trusted ? structuralProblem(*e) : validate(*e)) { ++dropped; ++reasons[why]; continue; }
            if (!pass && !stale) userPriority.emplace(e->key, e->prio);
            (pass ? fromSeed : fromUser) += 1;
            if (stale) ++fromOlderBuild;
            else freshKeys.insert(e->key);
            loaded.push_back(std::move(e));
        }
    }
    if (dropped && (mc2::gate::get<"MC2_DIAG_VERBOSE">() || mc2_diag::tagRequested("VK_BG_PIPE"))) {
        std::string r; for (auto& [k, v] : reasons) r += (r.empty() ? "" : ",") + k + ":" + std::to_string(v);
        std::fprintf(stderr, "[VK_BG_PIPE v1] dropped=%u (recipe not runnable on this device: %s) user=%u seed=%u\n", dropped, r.c_str(), fromUser, fromSeed); }
    std::stable_sort(loaded.begin(), loaded.end(), [](const auto& a, const auto& b) { return a->prio < b->prio; });
    const unsigned n = workerBudget(usableCores());
    // Start the long water compiles alongside terrain, not behind the entire
    // props list. On a narrow pool preserve terrain's head start.
    if (n >= 6) std::stable_partition(registry.begin(), registry.end(), [](const RegistryRecipe& r) {
        return r.island == "hzb" || (r.island == "water" && (r.variant == "main" || r.variant == "sun"));
    });
    {   std::lock_guard l(p.m); p.st.dropped = dropped;
        p.userPriority = std::move(userPriority);
        p.awaitingScene = enabled && awaitScene;
        // Device-time recipes have priority over recorded manifest entries.
        addRegistryRecipes(p, registry);
        for (auto& e : loaded) {
            const bool stale = !freshKeys.contains(e->key);
            if (const auto it = p.byKey.find(e->key); it != p.byKey.end()) {
                // Keep the first-use order and coverage of earlier maps even
                // when the registry already scheduled their pipelines.
                auto& job = p.jobs[it->second];
                if (!stale) {
                    job.recorded = true;
                    job.stale = false;
                    job.e->prio = std::min(job.e->prio, e->prio);
                    if (job.slot.request()) p.work.push_back(&job);
                }
                continue;
            }
            const bool otherPreset = !e->compute && g_sceneFormatsSet &&
                otherPresetScene<VkFormat>(e->formats, g_sceneColor, g_sceneNormal, {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_B10G11R11_UFLOAT_PACK32});
            p.byKey[e->key] = p.jobs.size();
            p.jobs.push_back(Job{std::move(e), {}, stale, -1, {}, true});
            if (otherPreset) { p.jobs.back().slot.defer(); ++otherPresetKept; }
            else p.work.push_back(&p.jobs.back());
        }
    }
    // Workers leave two cores to the game; with two or fewer cores one below-normal worker still compiles ahead of first use.
    const unsigned workers = enabled && (!p.jobs.empty() || p.awaitingScene) ? n : 0u;
    // Thread exhaustion must leave a usable synchronous path.
    std::lock_guard l(p.m);
    for (unsigned i = 0; i < workers; ++i) {
        // One sleeping worker can still accept an optional variant after load.
        try { p.threads.emplace_back(workerMain, i == 0); }
        catch (const std::system_error&) { break; }
    }
    p.st.workers = static_cast<uint32_t>(p.threads.size());
    if (workers) startup_phase("shader_workers_started");
    if (mc2::gate::get<"MC2_DIAG_VERBOSE">() || mc2_diag::tagRequested("VK_BG_PIPE"))
        std::fprintf(stderr, "[VK_BG_PIPE v1] when=start enabled=%d manifest_jobs=%zu user=%u seed=%u older_build=%u dropped=%u other_preset_kept=%u workers=%u\n", enabled ? 1 : 0, p.jobs.size() - otherPresetKept, fromUser, fromSeed, fromOlderBuild, dropped, otherPresetKept, p.st.workers);
}
void stop() {
    Pool& p = pool();
    {
        std::lock_guard l(p.m);
        p.stopping = true;
        // Break an unstarted task's promise so its owner can drain. Running
        // tasks finish before the join below releases any Vulkan objects.
        p.specialization = {};
    }
    p.cv.notify_all();
    for (auto& t : p.threads) if (t.joinable()) t.join();
    p.threads.clear();
    // A seed may include missions the player never visits. Only unclaimed
    // results still belong to this device's pool after the workers join.
    std::vector<VkPipeline> unused;
    { std::lock_guard l(p.m);
      for (auto& job : p.jobs) if (auto h = job.slot.take()) unused.push_back(h); }
    for (auto h : unused) vkDestroyPipeline(p.dev, h, nullptr);
    for (const auto& [hash, module] : p.modules)
        if (module.handle) vkDestroyShaderModule(p.dev, module.handle, nullptr);
    p.modules.clear();
}
void save() {
    Pool& p = pool(); std::lock_guard l(p.m);
    if (!p.running || !p.changed || p.path.empty() || p.session.empty()) return;
    // Merge: this run's pipelines in first-bind order, then manifest entries this run never created (kept, lower priority).
    std::vector<const Entry*> order;
    for (auto& [k, e] : p.session) order.push_back(e.get());
    std::stable_sort(order.begin(), order.end(), [](const Entry* a, const Entry* b) { return a->prio < b->prio; });
    for (auto& j : p.jobs) if (!j.stale && j.recorded && !p.session.count(j.e->key)) order.push_back(j.e.get());   // an older build's recipe this run never built is not carried forward
    std::vector<uint8_t> out; Ar a{true, &out};
    uint32_t magic = kMagic, ver = kVersion, nShaders = 0, nEntries = static_cast<uint32_t>(order.size()); uint64_t build = p.buildId;
    std::map<uint64_t, std::shared_ptr<const std::vector<uint32_t>>> used;
    {   auto& s = store(); std::lock_guard sl(s.m);
        for (const Entry* e : order) for (auto& st : e->stages) { const auto it = s.byHash.find(st.hash); if (it != s.byHash.end()) used[st.hash] = it->second; } }
    nShaders = static_cast<uint32_t>(used.size());
    uint64_t capsHash = device().capsHash;
    a.pod(magic); a.pod(ver); a.pod(build); a.pod(capsHash); a.pod(nShaders); a.pod(nEntries);
    for (auto& [h, code] : used) { uint64_t hh = h; std::vector<uint32_t> c(*code); a.pod(hh); a.vec(c); }
    // A prewarm save on a different map must not erase a previous first use.
    const auto priority = [&](const Entry* e) {
        auto old = p.userPriority.find(e->key);
        return e->prio == UINT64_MAX && old != p.userPriority.end() ? old->second : e->prio;
    };
    for (const Entry* e : order) { Entry copy = *e; uint64_t prio = priority(e); copy.ser(a); a.pod(prio); }
    const auto tmp = std::filesystem::path(p.path).concat(".tmp");
    { std::ofstream f(tmp, std::ios::binary | std::ios::trunc); if (!f) { mc2::fmt::print_err("[VK_PIPE_WARM] manifest not saved: cannot write {}\n", mc2::fmt::safe(tmp.string().c_str())); std::fflush(stderr); return; } f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size())); f.close(); if (!f) { std::error_code rm; std::filesystem::remove(tmp, rm); mc2::fmt::print_err("[VK_PIPE_WARM] manifest not saved: write failed for {} ({:d} bytes)\n", mc2::fmt::safe(tmp.string().c_str()), mc2::fmt::as_size(out.size())); std::fflush(stderr); return; } }
    std::error_code ec; std::filesystem::rename(tmp, p.path, ec);
    if (ec) {
        const auto old = std::filesystem::path(p.path).concat(".old");
        std::error_code moved;
        std::filesystem::rename(p.path, old, moved);
        if (!moved) {
            std::filesystem::rename(tmp, p.path, ec);
            if (ec) { std::error_code back; std::filesystem::rename(old, p.path, back); }
            else { std::error_code rm; std::filesystem::remove(old, rm); }
        } else {
            std::filesystem::rename(tmp, p.path, ec);
        }
    }
    if (ec) {
        std::error_code rm; std::filesystem::remove(tmp, rm);
        mc2::fmt::print_err("[VK_PIPE_WARM] manifest not saved: {}\n", mc2::fmt::safe(p.path.string().c_str()));
        std::fflush(stderr);
        return;
    }
    p.changed = false;
    for (const auto* entry : order) p.userPriority[entry->key] = priority(entry);
}
std::vector<uint8_t> serializeForTest(const Entry& e) { std::vector<uint8_t> b; Ar a{true, &b}; Entry c = e; c.ser(a); return b; }
EntryPtr deserializeForTest(const std::vector<uint8_t>& b) {
    EntryPtr e(new Entry); std::vector<uint8_t> copy = b; Ar a{false, &copy}; e->ser(a); if (a.bad) return nullptr; e->finish(); return e;
}
}  // namespace mc2vk::warm

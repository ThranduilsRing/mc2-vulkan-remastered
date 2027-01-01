#include "Platform/Memory.hpp"
// GameOS/gameos/gpu_memory_report.cpp -- see gpu_memory_report.h.
#include "gpu_memory_report.h"
#include "mc2_alloc_backend.h"
#include "battle_bench.h"

#include "gos_profiler.h"          // TracyPlot
#include "gos_smoke.h"
#include "mc2_diag_verbose.h"
#include "render_backend_select.h"


#include <cstdio>
#include <cstring>
#include <future>
#include <string_view>
#include "mc2fmt.h"

#ifdef MC2_VULKAN
#include "vulkan_context.h"
#include "vk_texture_residency.h"
#include "vk_render_infra.h"
#endif

#include "Platform/GpuMemory.hpp"

namespace mc2::gpumem {

namespace {



#ifdef MC2_VULKAN
void readVulkan(Snapshot& s, const mc2vk::VulkanContext& context) {
    uint64_t budget = 0, usage = 0, allocated = 0;
    if (context.deviceLocalMemory(budget, usage, allocated)) {
        s.vkBudgetBytes = static_cast<int64_t>(budget);
        s.vkUsageBytes = static_cast<int64_t>(usage);
        s.vkAllocatedBytes = static_cast<int64_t>(allocated);
    }
}
#endif

bool renderAdapterLuid(uint8_t (&luid)[8]) {
#ifdef MC2_VULKAN
    if (auto* ctx = mc2vk::engineVulkanContextIfValid()) return ctx->adapterLuid(luid);
#endif
    return false;
}

void readDxgi(Snapshot& s) {
    const auto memory = mc2::platform::QueryGpuMemory(renderAdapterLuid);
    s.dxgiAdapterDedicatedBytes = memory.dedicated;
    s.dxgiProcessUsageBytes = memory.usage;
    s.dxgiProcessBudgetBytes = memory.budget;
}

int64_t bytesToMib(int64_t v) { return v < 0 ? kUnavailable : v / (1024 * 1024); }

std::future<Snapshot> pendingSnapshot;
uint64_t sampleFrame = 0;
unsigned long long peakWorkingSet = 0;

void publishSnapshot() {
    const Snapshot snapshot = pendingSnapshot.get();
    ZoneScopedN("GpuMemory.BattlebenchOutput");
    std::fprintf(mc2::battlebench::output, "{\"type\":\"memory\",\"frame\":%llu,\"working_set_peak_bytes\":%llu,\"gpu\":%s}\n",
        static_cast<unsigned long long>(sampleFrame), peakWorkingSet, toJson(snapshot).c_str());
    std::fflush(mc2::battlebench::output);
    if (TracyIsConnected && snapshot.dxgiProcessUsageBytes >= 0)
        TracyPlot("VRAM.Process.MB", snapshot.dxgiProcessUsageBytes / (1024 * 1024));

}

}  // namespace

Snapshot take() {
    Snapshot s;
    s.backend = "vk";
#ifdef MC2_VULKAN
    { ZoneScopedN("GpuMemory.VulkanQuery");
      if (auto* ctx = mc2vk::engineVulkanContextIfValid()) readVulkan(s, *ctx); }
#endif
    { ZoneScopedN("GpuMemory.DxgiQuery"); readDxgi(s); }

    return s;
}

std::string format(std::string_view phase, const Snapshot& s) {
    char buf[640];
    (*std::format_to_n(buf, (sizeof(buf)) - 1,
                  "[VRAM v1] phase={} backend={} vk_budget_mb={:d} vk_usage_mb={:d} vk_allocated_mb={:d} adapter_dedicated_mb={:d} proc_dedicated_mb={:d} proc_budget_mb={:d}",
                  std::string(phase).c_str(), mc2::fmt::safe(s.backend ? s.backend : "unavailable"),
                  mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.vkBudgetBytes))), mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.vkUsageBytes))), mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.vkAllocatedBytes))),
                  mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.dxgiAdapterDedicatedBytes))), mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.dxgiProcessUsageBytes))),
                  mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.dxgiProcessBudgetBytes)))).out = '\0');
    return buf;
}

std::string toJson(const Snapshot& s) {
    char buf[640];
    (*std::format_to_n(buf, (sizeof(buf)) - 1,
                  "{{\"backend\": \"{}\", \"vk_budget_mb\": {:d}, \"vk_usage_mb\": {:d}, \"vk_allocated_mb\": {:d}, \"adapter_dedicated_mb\": {:d}, \"proc_dedicated_mb\": {:d}, \"proc_budget_mb\": {:d}}}",
                  mc2::fmt::safe(s.backend ? s.backend : "unavailable"),
                  mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.vkBudgetBytes))), mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.vkUsageBytes))), mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.vkAllocatedBytes))),
                  mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.dxgiAdapterDedicatedBytes))), mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.dxgiProcessUsageBytes))),
                  mc2::fmt::as_i64(static_cast<long long>(bytesToMib(s.dxgiProcessBudgetBytes)))).out = '\0');
    return buf;
}

uint64_t drainRetired(std::string_view why) {
#ifdef MC2_VULKAN
    if (!mc2vk::engineVulkanContextValid()) return 0;
    auto& ctx = mc2vk::getOrCreateEngineVulkanContext();
    const auto before = mc2vk::infra::deferredBytes();
    const auto entries = ctx.deferred().size();
    ctx.flushUploads();
    ctx.drainDeferred(why);
    const auto after = mc2vk::infra::deferredBytes();
    const auto released = before > after ? before - after : 0;
    if (SmokeMode::state().enabled || mc2DiagVerbose())
        std::fprintf(stderr, "[VK_RESIDENCY v1] phase=reload_drain why=%.*s entries=%zu released_bytes=%llu deferred_after=%llu\n",
        static_cast<int>(why.size()), why.data(), entries, static_cast<unsigned long long>(released),
        static_cast<unsigned long long>(after));
    return released;
#else
    return 0;
#endif
}

void log(std::string_view phase) {
    if (!SmokeMode::state().enabled && !mc2DiagVerbose()) return;
    const Snapshot snapshot = take();
#ifdef MC2_VULKAN
    if (mc2vk::engineVulkanContextValid())
        std::fprintf(stderr, "[VK_RESIDENCY v1] phase=%.*s %s\n", static_cast<int>(phase.size()), phase.data(), mc2vk::infra::ledgerJson().c_str());
    if (mc2vk::engineVulkanContextValid())
        std::fprintf(stderr,"[TEXTURE_RESIDENT] phase=%.*s bytes=%llu\n",static_cast<int>(phase.size()),phase.data(),
            static_cast<unsigned long long>(mc2vk::getOrCreateEngineVulkanContext().textures().residentBytes()));
#endif
    static bool adapterLogged = false;                          // the rule that picked the DXGI adapter, once, after the first take() resolved it
    if (const char* rule = mc2::platform::GpuAdapterRule(); !adapterLogged && rule) {
        adapterLogged = true;
        std::printf("[VRAM_ADAPTER v1] rule=%s adapter_dedicated_mb=%lld\n", rule, static_cast<long long>(bytesToMib(snapshot.dxgiAdapterDedicatedBytes)));
    }

    const std::string line = format(phase, snapshot);
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
}

void logMission(std::string_view phase) {
    const auto process = mc2::platform::QueryProcessMemory();
    const auto mib = [](int64_t bytes) { return bytes < 0 ? kUnavailable : bytes / (1024 * 1024); };
    int64_t gpu = 0, host = 0;
#ifdef MC2_VULKAN
    if (auto* ctx = mc2vk::engineVulkanContextIfValid()) {
        uint64_t budget = 0, usage = 0, allocated = 0;
        if (ctx->deviceLocalMemory(budget, usage, allocated)) gpu = static_cast<int64_t>(usage);
        host = static_cast<int64_t>(ctx->hostMemoryUsage());
    }
#endif
    const int64_t commit = static_cast<int64_t>(process.pagefile), heap = mc2a_committed(), own = commit > 0 ? commit - gpu : kUnavailable;   // no commit figure (POSIX): unavailable, and the row expects a number
    mc2::fmt::print_out("[MEM v1] phase={} commit_mb={} ws_mb={} peak_ws_mb={} own_mb={} gpu_mb={} gpu_host_mb={} heap_mb={} other_mb={} limit_mb={} over={}\n", phase,
        mib(commit), mib(static_cast<int64_t>(process.workingSet)), mib(static_cast<int64_t>(process.peakWorkingSet)), mib(own), mib(gpu), mib(host), mib(heap),
        mib(own - host - (heap > 0 ? heap : 0)), kMissionOwnLimitMb, mib(own) > kMissionOwnLimitMb ? 1 : 0);
}

void finish() {
    // The allocator and benchmark FILE must outlive the last driver query.
    if (pendingSnapshot.valid()) publishSnapshot();
}

void tick(unsigned long frame) {
    if (pendingSnapshot.valid() && pendingSnapshot.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        publishSnapshot();
    if (frame % kPlotEveryFrames != 0) return;
    Snapshot snapshot;
    if (mc2::battlebench::output) {
        // Never wait for a driver query in a measured frame, even if it spans a cadence.
        if (pendingSnapshot.valid()) return;
        sampleFrame = mc2::battlebench::frame;
        peakWorkingSet = 0;
        { ZoneScopedN("GpuMemory.BattlebenchSnapshot");
        peakWorkingSet = mc2::platform::QueryProcessMemory().peakWorkingSet;
        }
        { ZoneScopedN("GpuMemory.DxgiQuery"); readDxgi(snapshot); }

        snapshot.backend = "vk";
#ifdef MC2_VULKAN
        // Read-only VMA statistics need no present-owner fence; finish() guards lifetime.
        const auto* context = &mc2vk::engineVulkanContextNoWait();
        pendingSnapshot = std::async(std::launch::async, [snapshot, context]() mutable {
            tracy::SetThreadName("GpuMemory");
            ZoneScopedN("GpuMemory.VulkanQuery");
            if (context->valid()) readVulkan(snapshot, *context);
            return snapshot;
        });
#else
        pendingSnapshot = std::async(std::launch::async, [snapshot] { return snapshot; });
#endif
        return;
    }
    if (!TracyIsConnected || !mc2::platform::GpuAdapterRule()) return;
    ZoneScopedN("GpuMemory.TracyPoll");
    if (!mc2::battlebench::output) {
        // A benchmark snapshot already queried DXGI on this cadence; reuse it.
        snapshot.dxgiProcessUsageBytes = mc2::platform::QueryGpuMemory(renderAdapterLuid, true).usage;
    }
    if (snapshot.dxgiProcessUsageBytes >= 0)
        TracyPlot("VRAM.Process.MB", snapshot.dxgiProcessUsageBytes / (1024 * 1024));

}

}  // namespace mc2::gpumem

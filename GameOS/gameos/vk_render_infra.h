#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
// Layout does not depend on MC2_VULKAN: no Vulkan type is a member, so every target sees the same class.
namespace mc2vk::infra {
// Holds admission across driver allocation; a failed allocation returns its reservation.
class Admission {
public:
    Admission(uint64_t bytes, std::string_view name);
    ~Admission();
    Admission(const Admission&) = delete;
    Admission& operator=(const Admission&) = delete;
    explicit operator bool() const { return bytes_ != 0; }
    void commit(uint64_t key, std::string_view name, bool raw = false);
private:
    uint64_t bytes_ = 0;
};
// Tune-mode hot reload: {spv file name, SPIR-V words} per module. Every live pipeline using any of them is rebuilt at the next
// frame(), all or nothing (define variants of one source publish together); a failure keeps the old pipelines.
void requestModuleReload(std::vector<std::pair<std::string, std::vector<uint32_t>>> modules);
std::string moduleReloadStatus();   // "idle", "pending", "reloaded ..." or "failure_keeps_old <reason>"
// The file-request reload is a developer tool: without MC2_SHADER_HOT_RELOAD the game never looks for shader_reload.request.
constexpr bool pollsReloadRequestFile(bool hotReloadGate) { return hotReloadGate; }
}
// Game-side load hook; no Vulkan types cross into the simulation target.
void mc2PrewarmMissionPipelines();
#ifdef MC2_VULKAN
#include <volk.h>
namespace mc2vk { class VulkanContext; }
#include <cstdint>
#include <string>
#include <string_view>
#include <span>

namespace mc2vk::infra {
void init(VkDevice device, VkPhysicalDevice physical, uint32_t extCacheKey);   // extCacheKey: the tier key in effect (0 = none), part of the pipeline cache file name
// The texture class whose player anisotropy option (Options > Graphics > ADVANCED) a material sampler follows; None keeps it isotropic.
enum class SamplerClass : uint8_t { None, Terrain, Props, Mechs };
void materialSampler(VkSamplerCreateInfo& info, SamplerClass cls = SamplerClass::None);
bool materialBiasStale(float usedBias);   // the sampler was built at usedBias; the effective resolve state has since changed
void materialBiasTick();                  // once per present frame: logs [VK_PRESENT] material_mip_bias on every change
// Publishes the per-island registry's recipes and starts the warm-up workers. Call once, right after init() and before the first scene exists.
void startWarmup(VkDriverId driverId, bool shaderInt64, bool rayQuery, const VulkanContext& ctx);
// Queues recipes with static viewport state as soon as the real scene targets exist.
void warmScenePipelines(int width, int height, VkFormat color, VkFormat normal, VkFormat depth);
void reportPipereg(std::string_view when);   // one [VK_PIPEREG v1] row per registered island
void shutdown();
void frame();
void prewarm(int width, int height);
void saveCache();
VkPipelineCache cacheHandle();
// Pass a string literal. WSI only publishes the failure. The render owner captures it and exits.
VkResult checkDeviceResult(VkResult result, const char* operation);
[[noreturn]] void deviceLost();
bool deviceLostLatched();
// A timing sample may be missing. A lost device reported by that same read ends the session.
inline VkResult queryPoolResults(VkDevice device, VkQueryPool pool, uint32_t first, uint32_t count, size_t bytes,
                                 void* data, VkDeviceSize stride, VkQueryResultFlags flags) {
    return checkDeviceResult(vkGetQueryPoolResults(device, pool, first, count, bytes, data, stride, flags), "vkGetQueryPoolResults");
}
VkResult graphics(VkDevice, VkPipelineCache, uint32_t, const VkGraphicsPipelineCreateInfo*, const VkAllocationCallbacks*, VkPipeline*, uint64_t frame = UINT64_MAX);
// For draws with an equivalent general pipeline. Only adopt a ready worker
// result, never compile inline. Retry VK_NOT_READY on a later frame.
VkResult requestGraphics(VkDevice, const VkGraphicsPipelineCreateInfo&, VkPipeline*, uint64_t frame);
VkResult compute(VkDevice, VkPipelineCache, uint32_t, const VkComputePipelineCreateInfo*, const VkAllocationCallbacks*, VkPipeline*, uint64_t frame = UINT64_MAX);
void shader(VkShaderModule, std::string_view path, std::span<const uint32_t> code);
void forgetShader(VkShaderModule);
void bind(VkCommandBuffer, VkPipelineBindPoint, VkPipeline);
// Scene debug view Wireframe (RenderCore::ViewMode::Wireframe): the line-fill twin of a scene pipeline, built from its
// recipe on first use; other pipelines (post, HUD, depth-only) come back unchanged.
VkPipeline wireframeTwin(VkPipeline fill);
// Dynamic full-target viewport carrying this frame's temporal-AA jitter (zero with no consumer); scissor stays baked.
void setSceneViewport(VkCommandBuffer, uint32_t w, uint32_t h);
uint64_t adoptPipeline(VkDevice, VkPipeline);
VkPipeline currentPipeline(uint64_t token);
void destroyOwnedPipeline(uint64_t token);
void deferPipeline(uint64_t token);
void release(uint64_t key);
void defer(uint64_t key);
template<class Owner> void retiring(Owner& owner) {
    if constexpr(requires { owner.markDeferred(); }) owner.markDeferred();
    else if constexpr(requires { owner->markDeferred(); }) { if(owner) owner->markDeferred(); }
    else if constexpr(requires { owner.begin(); owner.end(); }) { for(auto& item:owner) retiring(item); }
}
bool admit(uint64_t bytes);
uint64_t physicalBudget();   // what the device can hold after the driver/other-process margin (0 before the context is born)
uint64_t deferredBytes();   // ledger bytes parked for deferred destruction
uint64_t budget();   // the game's whole limit: device, preset and MC2_GPU_BUDGET_MB
uint64_t headroom();   // budget - live - pending, clamped at 0
bool imageSupported(const VkImageCreateInfo&, std::string_view name);
uint32_t imageLimit();
uint32_t shadowTier(uint32_t requested, uint64_t bytesPerTexel, uint32_t copies = 1);
std::string ledgerJson();
void panel();
void breadcrumb(std::string_view kind, std::string_view name, uint64_t hash = 0, VkCommandBuffer cb = VK_NULL_HANDLE, uint64_t frame = UINT64_MAX);
// Crash-path safe: copies preformatted snapshots, never calls the driver or allocates.
void crashSnapshot(std::string_view folder);
}
#endif

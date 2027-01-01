#pragma once
// Background pipeline warm-up. WHAT: a worker pool that replays the pipelines a previous run created (the "recipe manifest": full
// create state, layouts and SPIR-V) into the VkPipelineCache while the game sits in the intro and menu, in the order the game first
// bound them. WHY: a driver-cold first mission load spends tens of seconds compiling ~110 pipelines on the main thread; replayed
// early on other threads, single creations can take the actual handle and other calls benefit from the driver cache.
#include <volk.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <string>
#include <string_view>
#include <memory>
#include <unordered_set>
#include <vector>

namespace mc2vk::warm {
// Everything a replay needs for one pipeline; opaque to callers.
struct Entry;
struct EntryDeleter { void operator()(Entry*) const; };
using EntryPtr = std::unique_ptr<Entry, EntryDeleter>;
// Resolves a live shader module to {content hash, SPIR-V words}; false when the module is not registered with the infra layer.
using ShaderFn = std::function<bool(VkShaderModule, uint64_t& hash, const uint32_t*& code, size_t& words)>;

// Wraps vkCreate/DestroyDescriptorSetLayout, vkCreate/DestroyPipelineLayout and vkCreate/DestroyRenderPass so layouts and legacy render passes can be described by content
// (a worker replays a render-pass pipeline against an equivalent pass: pipelines are compatible by structure). Call once after volkLoadDevice, before any of them is created.
void installHooks();
// Describe a pipeline about to be created. Null when it cannot be replayed (a render pass the hooks did not see, unknown pNext, immutable samplers, unregistered module).
EntryPtr captureGraphics(const VkGraphicsPipelineCreateInfo& info, const ShaderFn& shaders);
EntryPtr captureCompute(const VkComputePipelineCreateInfo& info, const ShaderFn& shaders);
uint64_t keyOf(const Entry&);
// Take a matching worker result once. Null means the caller still owns creation.
// Batches and custom allocators participate in scheduling but cannot take a handle.
VkPipeline claim(VkDevice device, Entry& entry, bool canTake);
// Optional specializations only. A request queues work once and never waits
// for a driver call. VK_INCOMPLETE leaves the general pipeline in use.
// VK_SUCCESS without a handle: the pipeline cache holds it, the caller creates it.
VkResult request(VkDevice device, Entry& entry, VkPipeline* out);
bool canDefer(std::string_view island, std::string_view variant);
// Only for optimizations with a complete general pipeline. The caller
// retains its inputs until the associated future is ready or abandoned.
bool trySpecialization(std::packaged_task<void()> task);
// Called every ~25 ms while claim() waits on a worker, with no lock held, so a loading screen keeps presenting through the wait.
void setWaitPump(void (*pump)());
// Called by a worker, no lock held, after a replay filled the pipeline cache: the cache owner marks it for saving.
void setCacheFilled(void (*mark)());
// The pipeline now exists (creation order records criticality for the manifest).
void created(EntryPtr entry);
// First bind of the pipeline with this key: the bind order is the priority order of the next run.
void firstBound(uint64_t key);

// The device features this run enabled, as far as a recipe can depend on them. A recipe recorded on another GPU or configuration (the seed
// shipped with the install, or a user manifest from before an RT or driver change) is replayed only when every requirement it names holds here.
struct DeviceCaps {
    bool drawParameters = false, rayQuery = false, runtimeDescriptorArray = false, sampledImageNonUniform = false, bufferDeviceAddress = false,
         partiallyBound = false, updateAfterBindSampled = false, depthClamp = false, fillModeNonSolid = false, independentBlend = false, shaderInt64 = false,
         shaderImageGatherExtended = false;
};
void setDeviceCaps(VkPhysicalDevice physical, const DeviceCaps& caps);   // once, after the device exists and before start()

// Loads the user manifest and the shipped seed (each ignored when its build id differs), drops every recipe this device cannot run, and starts the
// workers (none on <= 2 usable cores). `buildId` is the pipeline definition fingerprint.
// A manifest or seed recorded by an OLDER build (build id differs) is not discarded: its recipes carry their own SPIR-V, so each one whose every stage hash is in
// `currentShaders` (the content hashes of this build's shipped modules) still names a pipeline this build builds, and is replayed. Empty set = old behaviour (reject).
// One pipeline the per-island registry (vk_pipeline_registry.h) describes without any recorded run. A null `entry` is a variant whose description could not be replayed.
struct RegistryRecipe { std::string island, variant; EntryPtr entry; bool onDemand = false; };
// Per-island accounting of registry recipes: enumerated is not prewarmed (completed is). claimedByMain = the game needed it before a worker took it (a synchronous
// compile on the main thread); waited = a worker was mid-compile on it; runtimeMatched = the runtime created a pipeline with the identical content key.
struct IslandStats {
    std::string name;
    uint32_t enumerated = 0, accepted = 0, dropped = 0, duplicate = 0, uncapturable = 0;
    uint32_t completed = 0, failed = 0, claimedByMain = 0, waited = 0, runtimeMatched = 0, adopted = 0;
    double workerMs = 0, waitMs = 0;
};
std::vector<IslandStats> islandStats();
void start(VkDevice device, VkPipelineCache cache, const std::filesystem::path& manifest, const std::filesystem::path& seed, uint64_t buildId, bool enabled,
           const std::unordered_set<uint64_t>& currentShaders = {}, std::vector<RegistryRecipe> registry = {}, bool awaitScene = false);
// Publishes the one batch that needs the first scene extent and lets idle workers finish.
void publishSceneRecipes(std::vector<RegistryRecipe> registry);
// This run's scene colour and normal formats, before start(): recorded scene recipes of another preset's formats are kept in the file, not queued.
void setSceneFormats(VkFormat color, VkFormat normal);
void save();   // merge this run's pipelines into the user manifest when the set changed
void stop();   // joins the workers; call before the pipeline cache and device go away
// Counters for the diagnostic row.
struct Stats { uint32_t manifest = 0, compiled = 0, claimedByMain = 0, waitedOnWorker = 0, failed = 0, dropped = 0, workers = 0, adopted = 0; double workerMs = 0, waitMs = 0; };
Stats stats();
// Test hooks: serialise one entry to bytes and read it back (round-trip check); returns the key.
std::vector<uint8_t> serializeForTest(const Entry&);
EntryPtr deserializeForTest(const std::vector<uint8_t>&);
}

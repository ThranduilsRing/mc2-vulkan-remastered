#define NOMINMAX
#include "vk_render_infra.h"
#include "vk_device_loss.h"
#include "../../mclib/sim_overlap.h"
#include "build_identity.h"
#include "hitch_stats.h"
#include "gos_profiler.h"
#include "vulkan_context.h"
#include "vk_upscalers.h"
#include "diagnostic_trace.h"
#include "load_scope.h"
#include "load_status.h"
#include "load_plan.h"
#include "engine_present_vk.h"
#include "render_backend_select.h"
#include "vk_owned.h"
#include "vk_pipeline_warm.h"
#include "vk_pipeline_registry.h"
#include "vk_island_util.h"
#include "vk_material_sampler.h"
#include "../../RenderCore/TemporalInputs.h"
#include "../../RenderCore/UpscalerProvider.h"
#include "../../RenderCore/EngineView.h"
extern uint32_t g_mc2RenderFrame;   // mclib/tgl.cpp
#include "vk_texture_residency.h"
#include "imgui.h"
#include "gos_crashbundle.h"
#include "crash_content.h"
#include "Gates/render_options.h"
#include "Gates/gate_cold.h"
#include "gos_postprocess.h"
#include "gos_render.h"
#include "diagnostic_trace.h"
#include "RenderCore/GpuResidencyPolicy.h"
#include "platform_windows.h"
#undef min
#undef max
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include "Platform/FileSystem.hpp"
#include <fstream>
#include <mutex>
#include <optional>
#include <string_view>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <utility>
#include "mc2fmt.h"

extern "C" int mc2_vk_terrain_island_prewarm(int,int);
extern "C" int mc2_vk_sky_island_prewarm(int,int);
extern "C" int mc2_vk_mech_island_prewarm(int,int);
extern "C" int mc2_vk_color_prop_island_prewarm(int,int);
extern "C" int mc2_vk_legacy_shape_island_prewarm(int,int);
extern "C" int mc2_vk_vfx_island_prewarm(int,int);
extern "C" int mc2_vk_water_island_prewarm(int,int);
extern "C" int mc2_vk_shadow_island_prewarm(int,int);
extern "C" int mc2_vk_shadow_island_load_bake(int,int);
extern "C" int mc2_vk_overlay_prewarm(int,int);
extern "C" int mc2_vk_impact_decals_prewarm(int,int);
extern "C" int mc2_vk_imgui_prewarm(int,int);

namespace mc2vk::infra {
namespace {
float effectiveMipBias(bool& provider) {
    // Provider bias only when a temporal resolve will run (present's condition: temporal AA, no render-scale composite, and an
    // available provider; each provider probes its own SDK, so this holds before present first prepares it and goes
    // false once a real context or dispatch fails). The provider reports its own bias for the ratio; native keeps
    // log2(renderScale). Vendor-neutral: only the IUpscalerProvider seam is named here.
    mc2vk::registerBuiltinUpscalers();
    const float scale = static_cast<float>(mc2::options::sceneScale(mc2::gate::get<"MC2_RENDER_SCALE">()));
    const RenderCore::IUpscalerProvider* up =
        ((scale == 1.0f && mc2::options::current().temporalAA()) || (scale < 1.0f && mc2vk::fsrBelowNative())) ? RenderCore::effectiveUpscaler() : nullptr;
    provider = up != nullptr;
    const auto& o = mc2::options::current();
    // Owners rebuild only when this value changes, so the per-class anisotropy levels ride in it as a sub-1/64 mip offset
    // (invisible), next to the player's own mip bias.
    const float filterKey = static_cast<float>(o.texAnisoTerrain * 25 + o.texAnisoProps * 5 + o.texAnisoMechs) / 8192.0f;
    return (up ? up->mipLodBias(scale) : RenderCore::temporal::mipBias(scale, false)) + o.texMipBias + filterKey;
}
int anisoLevel(SamplerClass cls) {
    const auto& o = mc2::options::current();
    switch (cls) {
    case SamplerClass::Terrain: return o.texAnisoTerrain;
    case SamplerClass::Props: return o.texAnisoProps;
    case SamplerClass::Mechs: return o.texAnisoMechs;
    default: return 0;
    }
}
}  // namespace
void materialSampler(VkSamplerCreateInfo& info, SamplerClass cls) {
    bool provider; info.mipLodBias = effectiveMipBias(provider);
    {   // a bias beyond the device limit is invalid usage: clamp to +/- maxSamplerLodBias
        VkPhysicalDeviceProperties lim{};
        vkGetPhysicalDeviceProperties(getOrCreateEngineVulkanContext().physicalDevice(), &lim);
        info.mipLodBias = std::clamp(info.mipLodBias, -lim.limits.maxSamplerLodBias, lim.limits.maxSamplerLodBias);
    }
    if (cls == SamplerClass::None) return;   // the owner sets its own filtering
    const int level = std::clamp(anisoLevel(cls), 0, 4);
    auto& ctx = getOrCreateEngineVulkanContext();
    info.anisotropyEnable = VK_FALSE; info.maxAnisotropy = 1.0f;
    if (level > 0 && ctx.featureEnabled("samplerAnisotropy")) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(ctx.physicalDevice(), &props);
        info.anisotropyEnable = VK_TRUE;
        info.maxAnisotropy = std::min(static_cast<float>(1 << level), props.limits.maxSamplerAnisotropy);
    }
}
// Samplers bake the bias at creation: an owner whose sampler was built at `used` rebuilds it (retire the old one, rewrite its sets)
// when the effective resolve state has since changed.
bool materialBiasStale(float used) { bool provider; return used != effectiveMipBias(provider); }
bool makeMaterialSampler(VkDevice device, OwnedSampler& samp, VkSamplerAddressMode address, float& usedBias, SamplerClass cls) {
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    materialSampler(sci, cls);
    usedBias = sci.mipLodBias;
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = address;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    return create(samp, device, [&](VkSampler* h) { return vkCreateSampler(device, &sci, nullptr, h); });
}
bool refreshSamplers(float& usedBias, std::initializer_list<SamplerRebuild> items) {
    if (!materialBiasStale(usedBias)) return false;
    bool provider;
    usedBias = effectiveMipBias(provider);
    for (const auto& it : items)
        if (*it.samp) { getOrCreateEngineVulkanContext().retire(std::move(*it.samp)); it.make(); }
    return true;
}
void materialBiasTick() {
    static RenderCore::temporal::MipBiasState state;
    bool provider;
    const float bias = effectiveMipBias(provider);
    if (state.observe(bias) && mc2_diag::tagRequested("VK_PRESENT"))
        mc2::fmt::print_err("[VK_PRESENT] material_mip_bias={:.2f} upscaler={}\n", bias,
                             provider ? RenderCore::effectiveUpscaler()->name() : std::string_view("native"));
}
namespace {
uint64_t hashBytes(const void* data, size_t n) {
    auto p = static_cast<const unsigned char*>(data);
    uint64_t h = 14695981039346656037ull;
    for (size_t i=0;i<n;++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
// Digest of every shipped SPIR-V module (name and bytes, in name order): half of the pipeline definition fingerprint that keys the on-disk cache.
uint64_t spirvDigest(uint32_t* modules, std::unordered_set<uint64_t>* moduleHashes=nullptr) {
    std::string dir=mc2::gate::str<"MC2_VULKAN_SPV_DIR">();
    if(!dir.empty() && dir.back()!='/' && dir.back()!='\\') dir+='/';
    std::vector<std::filesystem::path> files; std::error_code ec;
    // A release install lists its shipped shaders in SPV-MANIFEST.txt ("<sha256>  <name>"). That list, not the folder, defines the
    // set: an update extracted over an older install cannot delete the .spv files this build dropped, and they must not change the
    // id (the pipeline seed shipped in the release is keyed on the clean set). Without a manifest (dev installs) every .spv counts.
    std::ifstream manifest(std::filesystem::path(dir)/"SPV-MANIFEST.txt"); // data-path-seam: the engine's own shader list, never mod data
    if(manifest) {
        for(std::string line; std::getline(manifest,line); ) {
            while(!line.empty() && (line.back()=='\r' || line.back()==' ')) line.pop_back();
            if(line.size()<=66 || line[64]!=' ' || (line[65]!=' ' && line[65]!='*')) continue;
            const std::filesystem::path f=std::filesystem::path(dir)/line.substr(66);
            if(f.extension()==".spv" && std::filesystem::is_regular_file(f,ec)) files.push_back(f);
        }
    } else
        for(std::filesystem::directory_iterator it(dir,ec),end; !ec && it!=end; it.increment(ec)) if(it->path().extension()==".spv") files.push_back(it->path());
    std::sort(files.begin(),files.end());
    uint64_t digest=14695981039346656037ull; std::vector<char> bytes;
    for(const auto& f:files) {
        const std::string name=f.filename().generic_string(); digest^=hashBytes(name.data(),name.size()); digest*=1099511628211ull;
        std::ifstream in(f,std::ios::binary|std::ios::ate); if(!in) continue;   // data-path-seam: the engine's own SPIR-V files, never mod data
        bytes.resize(static_cast<size_t>(in.tellg())); in.seekg(0); in.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        const uint64_t content=hashBytes(bytes.data(),bytes.size());
        if(moduleHashes) moduleHashes->insert(content);   // the module hash a pipeline recipe names (Shader::hash)
        digest^=content; digest*=1099511628211ull;
    }
    if(modules) *modules=static_cast<uint32_t>(files.size());
    return digest;
}
constexpr uint64_t MiB=1024ull*1024;
constexpr uint64_t maxCache=64*MiB;
using CacheHeader=mc2vk::profile::PipeCacheHeader;
static_assert(VK_UUID_SIZE==16);
struct Allocation { uint64_t bytes; size_t category; bool raw; bool deferred=false; };
constexpr const char* categories[]={"textures","shadows","terrain","vegetation","geometry","staging","targets"};
constexpr const char* fallbacks[]={"placeholder","off","skip_terrain","off","skip_draw","skip_upload","skip_pass"};
struct Shader { std::string path; std::vector<uint32_t> code; uint64_t hash=0; };
struct State {
    VkDevice dev=VK_NULL_HANDLE; VkPhysicalDevice phys=VK_NULL_HANDLE; VkPipelineCache cache=VK_NULL_HANDLE;
    CacheHeader identity; std::filesystem::path cachePath;
    std::mutex mutex; bool dirty=false; uint64_t creations=0; double creationMs=0;
    bool creationFeedback=false;   // Vulkan 1.3 device: per-pipeline driver compile time + cache-hit bit (MC2_DIAG_VERBOSE rows)
    // Driver compiles run outside `mutex` against `cache`; shutdown() waits here until none is in flight before destroying it.
    std::condition_variable compileIdle; uint32_t compiling=0;
    // Driver counters are sampled by explicit diagnostics and at load completion.
    // Crash snapshots refresh owned counters every 120 frames and name both ages.
    uint64_t ledgerBudget=0, ledgerUsage=0, ledgerAllocated=0, ledgerMemoryFrame=0;
    std::unordered_map<uint64_t,Allocation> allocations;
    std::unordered_map<VkShaderModule,Shader> shaders;
    std::unordered_map<std::string,Shader> overrides;
    std::array<uint64_t,7> current{}, peaks{};
    uint64_t live=0,peak=0,raw=0,budget=0,denied=0,pending=0,physicalBudget=0;
    uint32_t imageEdge=0;
    std::unordered_set<std::string> refusedLogged;
    uint64_t deferredBytes=0;
    uint64_t prewarmCreations=0; std::vector<double> firstFrames; bool measureFrames=false, firstFrameStarted=false;
    std::chrono::steady_clock::time_point previousFrame;
    char driver[512]{}, ledger[2048]{};
    char packages[4096]{};
    char deviceFault[4096]{};   // VK_EXT_device_fault report lines (newline-separated), read once in deviceLost
    // Interlocked publication means the crash handler can skip a slot being written.
    struct Crumb { volatile LONG writing=0; char text[384]{}; };
    std::array<Crumb,256> crumbs; volatile LONG cursor=0;
    // GPU slots advance only for passes, so per-draw bind logging cannot overwrite queued checkpoint identities.
    std::array<Crumb,1024> gpuCrumbs; volatile LONG gpuCursor=0;
    std::array<Crumb,128> identities; volatile LONG identityCursor=0;
    std::array<Crumb,256> resources; volatile LONG resourceCursor=0;
    bool checkpoints=false;
    DeviceLoss loss;
    VkBuffer marker=VK_NULL_HANDLE; VkDeviceMemory markerMemory=VK_NULL_HANDLE; volatile uint32_t* markerMap=nullptr;
};
State* statePtr=nullptr;
// The crash filter can run after normal renderer teardown; this process-lifetime storage deliberately survives it.
State& state() { static auto* s=[] { auto* p=std::make_unique<State>().release(); statePtr=p; return p; }(); return *s; }
size_t category(std::string_view name) {
    if (name.find("staging")!=name.npos || name.find("stage")!=name.npos || name.find("framering")!=name.npos || name.find("readback")!=name.npos) return 5;
    if (name.find("shadow")!=name.npos) return 1;
    if (name.find("terrain")!=name.npos) return 2;
    if (name.find("vegetation")!=name.npos || name.find("veg.")!=name.npos) return 3;
    if (name.find("texture")!=name.npos || name.find("atlas")!=name.npos) return 0;
    if (name.find("scene")!=name.npos || name.find("post")!=name.npos || name.find("target")!=name.npos) return 6;
    return 4;
}
void saveLocked(State& s) {
    if (!s.cache || !s.dirty) return;
    ZoneScopedN("VKInfra.Cache.Persist");
    size_t bytes=0;
    if (vkGetPipelineCacheData(s.dev,s.cache,&bytes,nullptr)!=VK_SUCCESS || bytes>maxCache) return;
    std::vector<unsigned char> data(bytes);
    if (vkGetPipelineCacheData(s.dev,s.cache,&bytes,data.data())!=VK_SUCCESS) return;
    CacheHeader h=s.identity; h.bytes=bytes; h.hash=hashBytes(data.data(),bytes);
    auto tmp=s.cachePath;
    tmp += ".tmp";
    { std::ofstream out(tmp,std::ios::binary|std::ios::trunc); out.write(reinterpret_cast<const char*>(&h),sizeof(h)); out.write(reinterpret_cast<const char*>(data.data()),bytes); out.flush(); if (!out) return; }
    std::error_code ec; std::filesystem::rename(tmp,s.cachePath,ec);
    if (!ec) {
        s.dirty=false;
        if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[VK_PIPELINE_CACHE v1] saved_bytes={:d} pipelines={:d} creation_ms={:.3f}\n",mc2::fmt::as_size(bytes),mc2::fmt::as_u64(s.creations),s.creationMs);
    }
}
}

namespace {
struct PendingWarm { std::filesystem::path manifest, seed; uint64_t buildId=0; bool enabled=false, pending=false; std::unordered_set<uint64_t> shaders; };
PendingWarm g_pendingWarm;
}
static mc2vk::warm::ShaderFn registryShaderLookup() {
    // Described under the infra lock only for the lookup: the island loads shader modules (which register here) while it builds each description.
    return [](VkShaderModule m,uint64_t& hash,const uint32_t*& code,size_t& words) {
        auto& st=state(); std::lock_guard l(st.mutex); const auto it=st.shaders.find(m); if(it==st.shaders.end()) return false;
        hash=it->second.hash; code=it->second.code.data(); words=it->second.code.size(); return true; };
}
static std::atomic<bool> g_sceneWarmPending{false};

void startWarmup(VkDriverId driverId, bool shaderInt64, bool rayQuery, const VulkanContext& ctx) {
    if(!g_pendingWarm.pending) return;
    g_pendingWarm.pending=false;
    if(driverId==VK_DRIVER_ID_MESA_DOZEN) g_pendingWarm.enabled=false;   // Vulkan over Direct3D 12: the replay crashes inside the driver; pipelines are made on first use
    auto& s=state();
    std::vector<mc2vk::warm::RegistryRecipe> recipes;
    if(g_pendingWarm.enabled) {
        mc2vk::pipereg::Environment env; env.device=s.dev; env.physical=s.phys; env.driverId=driverId; env.shaderInt64=shaderInt64; env.rayQuery=rayQuery;
        env.sceneColor=mc2SharedSceneFormatFor(0); env.sceneNormal=mc2SharedSceneFormatFor(1); env.sceneDepth=mc2vk::pipereg::kSceneDepthFormat;
        env.spvDir=vk_island_util::spvDir();
        const auto t0=std::chrono::steady_clock::now();
        recipes=mc2vk::pipereg::enumerateAll(env,registryShaderLookup());
        // Viewport and scissor are dynamic, so the effect pipelines no longer wait for a scene size.
        mc2vk::pipereg::enumerateVfx(env,ctx,0,0,registryShaderLookup(),recipes);
        if (mc2_diag::tagRequested("VK_PIPEREG")) mc2::fmt::print_err("[VK_PIPEREG v1] when=enumerate recipes={:d} ms={:.2f}\n",mc2::fmt::as_u32(static_cast<uint32_t>(recipes.size())),std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count());
    }
    g_sceneWarmPending = g_pendingWarm.enabled;
    mc2vk::warm::setSceneFormats(mc2SharedSceneFormatFor(0), mc2SharedSceneFormatFor(1));
    mc2vk::warm::start(s.dev,s.cache,g_pendingWarm.manifest,g_pendingWarm.seed,g_pendingWarm.buildId,g_pendingWarm.enabled,g_pendingWarm.shaders,std::move(recipes),g_pendingWarm.enabled);
    reportPipereg("start");
}
void warmScenePipelines(int width, int height, VkFormat color, VkFormat normal, VkFormat depth) {
    if (!g_sceneWarmPending.exchange(false)) return;
    const auto& ctx = getOrCreateEngineVulkanContext();
    mc2vk::pipereg::Environment env;
    env.device = ctx.device();
    env.physical = ctx.physicalDevice();
    env.sceneColor = color;
    env.sceneNormal = normal;
    env.sceneDepth = depth;
    env.spvDir = vk_island_util::spvDir();
    std::vector<mc2vk::warm::RegistryRecipe> recipes;
    if (ctx.rt().accel && ctx.rt().rayQuery && !mc2::gate::get<"MC2_BG_PIPELINE_TEST_NO_RT">())
        mc2vk::pipereg::enumerateTerrainSun(env, ctx, registryShaderLookup(), recipes);
    mc2vk::warm::publishSceneRecipes(std::move(recipes));
    reportPipereg("scene");
}
void reportPipereg(std::string_view when) {
    if (!mc2_diag::tagRequested("VK_PIPEREG")) return;   // quiet by default: MC2_DIAG_TAGS=VK_PIPEREG prints the per-island rows
    const std::string whenStr(when);
    for(const auto& i:mc2vk::warm::islandStats())
        mc2::fmt::print_err("[VK_PIPEREG v1] when={} island={} enumerated={:d} accepted={:d} dropped={:d} duplicate={:d} uncapturable={:d} prewarmed={:d} failed={:d} claimed_by_main={:d} waited_on_worker={:d} runtime_matched={:d} adopted={:d} worker_ms={:.1f} wait_ms={:.1f}\n",
            mc2::fmt::safe(whenStr.c_str()),mc2::fmt::safe(i.name.c_str()),mc2::fmt::as_u32(i.enumerated),mc2::fmt::as_u32(i.accepted),mc2::fmt::as_u32(i.dropped),mc2::fmt::as_u32(i.duplicate),mc2::fmt::as_u32(i.uncapturable),
            mc2::fmt::as_u32(i.completed),mc2::fmt::as_u32(i.failed),mc2::fmt::as_u32(i.claimedByMain),mc2::fmt::as_u32(i.waited),mc2::fmt::as_u32(i.runtimeMatched),
            mc2::fmt::as_u32(i.adopted),i.workerMs,i.waitMs);
}

// The wait pump while a claim waits on a worker: the shader line's N follows the workers, then the screen redraws.
static void warmWaitPump() {
    const auto st=mc2::load::status();
    if(st.step==mc2::load::Step::Shaders) {
        const auto w=mc2vk::warm::stats();
        const uint32_t done=(std::max)(st.done,w.compiled+w.failed+w.claimedByMain);
        mc2::load::setStatus(mc2::load::Step::Shaders,done,w.manifest ? (std::max)(w.manifest,done) : 0);
    }
    ::graphics::loading_live_tick();
}

void init(VkDevice device, VkPhysicalDevice physical, uint32_t extKey) {
    mc2vk::warm::installHooks();   // before any layout is created: layouts are described by content for the warm-up manifest
    auto& s=state(); s.dev=device; s.phys=physical;
    VkPhysicalDeviceProperties p{}; vkGetPhysicalDeviceProperties(physical,&p);
    s.creationFeedback=p.apiVersion>=VK_API_VERSION_1_3;
    s.identity.vendor=p.vendorID; s.identity.device=p.deviceID; s.identity.driver=p.driverVersion; std::memcpy(s.identity.uuid,p.pipelineCacheUUID,VK_UUID_SIZE);
    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2}; props.pNext=&driver; vkGetPhysicalDeviceProperties2(physical,&props);
    std::snprintf(s.driver,sizeof(s.driver),"device=%s vendor=%x device_id=%x driver_version=%u driver=%s info=%s",p.deviceName,p.vendorID,p.deviceID,p.driverVersion,driver.driverName,driver.driverInfo);
    breadcrumb("driver",s.driver);
    { char card[300]; std::snprintf(card,sizeof card,"%s, %s %s (%u)",p.deviceName,driver.driverName,driver.driverInfo,p.driverVersion); crashbundle_note_system("card",card); }
    std::snprintf(s.packages,sizeof(s.packages),"active_mod=%s dependencies=%s",mc2::gate::str<"MC2_ACTIVE_MOD">().c_str(),mc2::gate::str<"MC2_MOD_DEPS">().c_str());
    s.imageEdge=p.limits.maxImageDimension2D;
    uint32_t n=0; vkEnumerateDeviceExtensionProperties(physical,nullptr,&n,nullptr);
    std::vector<VkExtensionProperties> extensions(n); vkEnumerateDeviceExtensionProperties(physical,nullptr,&n,extensions.data());
    const bool memoryBudget=std::any_of(extensions.begin(),extensions.end(),[](const auto& e) {
        return !std::strcmp(e.extensionName,VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    });
    VkPhysicalDeviceMemoryBudgetPropertiesEXT mb{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 memory{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    if(memoryBudget) memory.pNext=&mb;
    vkGetPhysicalDeviceMemoryProperties2(physical,&memory);
    const auto& mp=memory.memoryProperties; uint64_t available=0;
    // Unified memory: integrated/virtual device, or a single heap that is both the device and the host heap.
    const bool uma=p.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU || p.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU || mp.memoryHeapCount==1;
    const bool apple=p.vendorID==0x106B || std::strncmp(p.deviceName,"Apple",5)==0;   // 0x106B is Apple's PCI vendor id
    uint64_t total=0, heapTotal=0;   // the card's size, independent of what other programs hold at launch
    for(uint32_t i=0;i<mp.memoryHeapCount;++i) if(mp.memoryHeaps[i].flags&VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
        heapTotal+=mp.memoryHeaps[i].size;
        available+=RenderCore::gpuHeapAvailable(mp.memoryHeaps[i].size,memoryBudget?mb.heapBudget[i]:0,memoryBudget?mb.heapUsage[i]:0,memoryBudget,uma,apple);
        total+=RenderCore::gpuHeapAvailable(mp.memoryHeaps[i].size,mp.memoryHeaps[i].size,0,true,uma,apple);
    }
    total=RenderCore::gpuDeviceTextureBytes(heapTotal,total,uma,apple,memoryBudget);
    s.physicalBudget=RenderCore::gpuBudget(available,UINT64_MAX);
    // Texture tier Auto (Gates/render_options.h) follows the card, not the free memory at launch: a program holding VRAM must not drop a player a tier.
    mc2::options::g_deviceVramBytes=total;
    if(mc2_diag::tagRequested("TEXTURE_TIER")) std::fprintf(stderr,"[TEXTURE_TIER] vram_mib=%llu option=%d tier=%d\n",static_cast<unsigned long long>(available>>20),mc2::options::current().textureQuality,mc2::options::textureTier());
    s.budget=std::min(s.physicalBudget,RenderCore::gpuResidencyPolicy(mc2::options::current().shadowQuality).total);
    // Diagnostic clamp only: it cannot raise either the physical or preset budget.
    const int mbOverride=mc2::gate::get<"MC2_GPU_BUDGET_MB">();
    if(mbOverride>0) s.budget=std::min(s.budget,static_cast<uint64_t>(mbOverride)*MiB);
    if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[VK_RESIDENCY v1] budget_bytes={:d} physical_bytes={:d} source={} safety_bytes={:d} quality={:d} maxImageDimension2D={:d}\n",
        mc2::fmt::as_u64(s.budget),mc2::fmt::as_u64(s.physicalBudget),mc2::fmt::safe(memoryBudget?(uma?"VK_EXT_memory_budget+uma":"VK_EXT_memory_budget"):(uma?"heap_half+uma":"heap_half")),mc2::fmt::as_u64(available-s.physicalBudget),mc2::fmt::as_i32(mc2::options::current().shadowQuality),mc2::fmt::as_u32(s.imageEdge));
    const auto cacheDir = mc2::platform::runtimeCacheRoot / "cache/vulkan";
    std::error_code ec; std::filesystem::create_directories(cacheDir,ec);
    s.cachePath=cacheDir/(mc2vk::profile::pipelineCacheStem(p.vendorID,p.deviceID,p.driverVersion,std::span<const uint8_t>(p.pipelineCacheUUID,VK_UUID_SIZE),extKey)+".bin");
    if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[VK_PIPELINE_CACHE v1] file={} ext_key={:08x}\n",mc2::fmt::safe(s.cachePath.filename().string().c_str()),mc2::fmt::as_u32(extKey));
    std::vector<unsigned char> data; const char* status="cold"; const char* reason="none"; uint64_t fileBuild=0; bool dropFile=false;
    uint32_t spvModules=0;
    std::unordered_set<uint64_t> spvHashes;
    s.identity.buildId=mc2vk::profile::pipelineDefinitionFingerprint(spirvDigest(&spvModules,&spvHashes),MC2_PIPELINE_SRC_HASH);
    const bool discardRequested=mc2::gate::get<"MC2_PIPELINE_CACHE_DISCARD">();   // escape hatch: a cache that misrenders is recompiled from scratch
    { std::ifstream in(s.cachePath,std::ios::binary|std::ios::ate); if(in) {
        const auto total=in.tellg(); in.seekg(0); CacheHeader h{}; in.read(reinterpret_cast<char*>(&h),sizeof(h));
        const char* bad=discardRequested ? "discard_requested" : mc2vk::profile::pipelineCacheEnvelopeReject(in?&h:nullptr,static_cast<uint64_t>(total),s.identity,maxCache);
        fileBuild=in?h.buildId:0;
        if(!bad) {
            data.resize(static_cast<size_t>(h.bytes)); in.read(reinterpret_cast<char*>(data.data()),data.size());
            // Validate the Vulkan header as well as our envelope before giving bytes to the ICD.
            uint32_t v[4]{}; std::memcpy(v,data.data(),sizeof(v));
            if(!in || hashBytes(data.data(),data.size())!=h.hash || v[0]<32 || v[0]>data.size() || v[1]!=VK_PIPELINE_CACHE_HEADER_VERSION_ONE || v[2]!=p.vendorID || v[3]!=p.deviceID || std::memcmp(data.data()+16,p.pipelineCacheUUID,VK_UUID_SIZE)) { data.clear(); bad="blob_invalid"; }
        }
        status=bad?"rejected":"warm"; reason=bad?bad:"none"; dropFile=bad!=nullptr;
    }}
    // A rejected file is deleted: it can never be accepted by this exe, and the next save writes a fresh one.
    bool removed=false;
    if(dropFile) { std::error_code rc; removed=std::filesystem::remove(s.cachePath,rc); }
    // Sweep stale siblings of this GPU in the game's pipeline cache directory.
    uint32_t sweptFiles=0;
    {   const std::string current=s.cachePath.filename().string(), prefix=mc2vk::profile::pipelineCacheDevicePrefix(p.vendorID,p.deviceID);
        const std::string driverStem=mc2vk::profile::pipelineCacheStem(p.vendorID,p.deviceID,p.driverVersion,std::span<const uint8_t>(p.pipelineCacheUUID,VK_UUID_SIZE),0);
        std::error_code dc; std::vector<std::filesystem::path> stale;
        for(std::filesystem::directory_iterator it(s.cachePath.parent_path(),dc),end; !dc && it!=end; it.increment(dc)) {
            if(mc2vk::profile::pipelineCacheSiblingStale(it->path().filename().string(),current,prefix,driverStem)) stale.push_back(it->path());
        }
        for(const auto& f:stale) { std::error_code rc; if(std::filesystem::remove(f,rc)) { ++sweptFiles; mc2::fmt::print_err("[VK_PIPECACHE] deleted_stale file={}\n",mc2::fmt::safe(f.filename().string().c_str())); } }
    }
    mc2::fmt::print_err("[VK_PIPECACHE] status={} reason={}{} file_def={:016x} exe_def={:016x} spv_modules={:d} swept={:d}\n",mc2::fmt::safe(status),mc2::fmt::safe(reason),
        mc2::fmt::safe(dropFile?(removed?" deleted=1":" deleted=0"):""),mc2::fmt::as_u64(fileBuild),mc2::fmt::as_u64(s.identity.buildId),mc2::fmt::as_u32(spvModules),mc2::fmt::as_u32(sweptFiles));
    VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO}; ci.initialDataSize=data.size(); ci.pInitialData=data.data();
    if(vkCreatePipelineCache(device,&ci,nullptr,&s.cache)!=VK_SUCCESS) { ci.initialDataSize=0; ci.pInitialData=nullptr; status="driver_rejected"; vkCreatePipelineCache(device,&ci,nullptr,&s.cache); }
    if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[VK_PIPELINE_CACHE v1] status={} initial_bytes={:d} {}\n",mc2::fmt::safe(status),mc2::fmt::as_size(data.size()),mc2::fmt::safe(s.driver));
    // Background warm-up: replay last run's pipelines into the cache while the intro and menu run (the manifest is written at shutdown).
    mc2vk::warm::setWaitPump(&warmWaitPump);   // a claim that waits on a worker keeps the loading screen presenting
    // A replay fills the cache without a runtime creation: without this, work finishing after the last save is lost at shutdown.
    mc2vk::warm::setCacheFilled([] { auto& st=state(); std::lock_guard l(st.mutex); st.dirty=true; });
    {   // The seed ships beside the SPIR-V (tools/make_pipeline_seed.py writes it at release time); the user manifest wins where both name a pipeline.
        // The workers start in startWarmup(), after the per-island registry has described the pipelines it can name without any recorded run.
        g_pendingWarm.manifest=cacheDir/"pipeline_recipes.bin";
        g_pendingWarm.seed=std::filesystem::path(mc2::gate::str<"MC2_VULKAN_SPV_DIR">())/"pipeline_recipes.seed";
        g_pendingWarm.buildId=s.identity.buildId; g_pendingWarm.enabled=mc2::gate::get<"MC2_BG_PIPELINE_COMPILE">(); g_pendingWarm.shaders=spvHashes; g_pendingWarm.pending=true;
    }
    bool amd=false;
    for(auto& e:extensions) {
        if(!std::strcmp(e.extensionName,VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME)) s.checkpoints=vkCmdSetCheckpointNV!=nullptr;
        if(!std::strcmp(e.extensionName,VK_AMD_BUFFER_MARKER_EXTENSION_NAME)) amd=vkCmdWriteBufferMarkerAMD!=nullptr;
    }
    if(amd) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size=s.gpuCrumbs.size()*sizeof(uint32_t); bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if(vkCreateBuffer(device,&bi,nullptr,&s.marker)==VK_SUCCESS) {
            VkMemoryRequirements req{}; vkGetBufferMemoryRequirements(device,s.marker,&req);
            for(uint32_t i=0;i<mp.memoryTypeCount;++i) if((req.memoryTypeBits&(1u<<i)) && (mp.memoryTypes[i].propertyFlags&(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize=req.size; ai.memoryTypeIndex=i;
                Admission admission(req.size,"staging.gpuCrashMarkers");
                if(admission && vkAllocateMemory(device,&ai,nullptr,&s.markerMemory)==VK_SUCCESS) {
                    admission.commit(reinterpret_cast<uint64_t>(s.markerMemory),"staging.gpuCrashMarkers",true);
                    if(vkBindBufferMemory(device,s.marker,s.markerMemory,0)!=VK_SUCCESS) break;
                    void* mapped=nullptr; if(vkMapMemory(device,s.markerMemory,0,VK_WHOLE_SIZE,0,&mapped)==VK_SUCCESS) {
                        std::memset(mapped,0,static_cast<size_t>(bi.size)); s.markerMap=static_cast<volatile uint32_t*>(mapped);
                    }
                }
                break;
            }
        }
    }
    if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[VK_BREADCRUMBS v1] sink={} cpu_ring=256 {}\n",mc2::fmt::safe(s.markerMap?"AMD_buffer_marker":s.checkpoints?"NV_checkpoints":"CPU"),mc2::fmt::safe(s.packages));
}
static void warmReport(std::string_view when);
void saveCache() { auto& s=state(); { std::lock_guard lock(s.mutex); saveLocked(s); } warmReport("save"); mc2vk::warm::save(); }
VkPipelineCache cacheHandle() { return state().cache; }
void dumpPipelineBinds();
static void warmReport(std::string_view when) {
    if(!mc2::gate::get<"MC2_DIAG_VERBOSE">()) return;
    const auto w=mc2vk::warm::stats();
    mc2::fmt::print_err("[VK_BG_PIPE v1] when={} workers={:d} dropped={:d} manifest={:d} compiled={:d} failed={:d} claimed_by_main={:d} waited_on_worker={:d} worker_ms={:.1f} wait_ms={:.1f} adopted={:d}\n",when,mc2::fmt::as_u32(w.workers),mc2::fmt::as_u32(w.dropped),mc2::fmt::as_u32(w.manifest),mc2::fmt::as_u32(w.compiled),mc2::fmt::as_u32(w.failed),mc2::fmt::as_u32(w.claimedByMain),mc2::fmt::as_u32(w.waitedOnWorker),w.workerMs,w.waitMs,mc2::fmt::as_u32(w.adopted));
}
void shutdown() { dumpPipelineBinds(); auto& s=state();
    mc2vk::warm::stop(); warmReport("shutdown"); reportPipereg("shutdown"); mc2vk::warm::save();   // workers joined before the cache and device go
    {   // a worker may still be inside vkCreate*Pipelines with s.cache: the cache goes only once every compile returned
        std::unique_lock lock(s.mutex); s.compileIdle.wait(lock,[&]{ return s.compiling==0; });
        saveLocked(s); if(s.cache) vkDestroyPipelineCache(s.dev,s.cache,nullptr); s.cache=VK_NULL_HANDLE;
    }
    if(s.markerMap) { vkUnmapMemory(s.dev,s.markerMemory); s.markerMap=nullptr; }
    if(s.marker) { vkDestroyBuffer(s.dev,s.marker,nullptr); s.marker=VK_NULL_HANDLE; }
    if(s.markerMemory) { release(reinterpret_cast<uint64_t>(s.markerMemory)); vkFreeMemory(s.dev,s.markerMemory,nullptr); s.markerMemory=VK_NULL_HANDLE; }
    s.dev=VK_NULL_HANDLE;
}
static void recordAllocation(State& s,uint64_t key,uint64_t bytes,std::string_view name,bool raw) {
    auto c=category(name);
    const auto [entry,inserted]=s.allocations.emplace(key,Allocation{bytes,c,raw});
    if(!inserted) return;
    s.live+=bytes; s.raw+=raw?bytes:0; s.current[c]+=bytes;
    s.peaks[c]=std::max(s.peaks[c],s.current[c]);
    s.peak=std::max(s.peak,s.live);
}
void release(uint64_t key) {
    auto& s=state(); std::lock_guard lock(s.mutex); auto it=s.allocations.find(key);
    if(it==s.allocations.end()) return;
    const auto& [allocationKey,a]=*it;
    s.live-=a.bytes; s.raw-=a.raw?a.bytes:0;
    if(a.deferred) s.deferredBytes-=a.bytes;
    s.current[a.category]-=a.bytes; s.allocations.erase(it);
}
void defer(uint64_t key) {
    auto& s=state(); std::lock_guard lock(s.mutex); auto it=s.allocations.find(key);
    if(it==s.allocations.end()) return;
    auto& [allocationKey,a]=*it;
    assert(!a.deferred && "GPU allocation retired twice");
    if(!a.deferred) { a.deferred=true; s.deferredBytes+=a.bytes; }
}
bool admit(uint64_t bytes) {
    auto& s=state(); std::lock_guard lock(s.mutex);
    return RenderCore::gpuFits(s.budget,s.live,s.pending,bytes);
}
uint64_t physicalBudget() { auto& s=state(); std::lock_guard lock(s.mutex); return s.physicalBudget; }
uint64_t deferredBytes() {
    auto& s=state(); std::lock_guard lock(s.mutex);
    return s.deferredBytes;
}
uint64_t budget() { auto& s=state(); std::lock_guard lock(s.mutex); return s.budget; }
uint64_t headroom() {
    auto& s=state(); std::lock_guard lock(s.mutex);
    const uint64_t used=s.live+s.pending;
    return s.budget>used ? s.budget-used : 0;
}
Admission::Admission(uint64_t bytes,std::string_view name) {
    auto& s=state(); std::lock_guard lock(s.mutex);
    if(bytes && RenderCore::gpuFits(s.budget,s.live,s.pending,bytes)) { s.pending+=bytes; bytes_=bytes; }
    else {
        ++s.denied;
        const auto [loggedIt,firstRefusal]=s.refusedLogged.insert(std::string(name)); // once per resource name; the count stays in denials
        if(firstRefusal) std::fprintf(stderr,"[VK_RESIDENCY v1] refused=%.*s bytes=%llu live=%llu pending=%llu budget=%llu fallback=%s\n",
            static_cast<int>(name.size()),name.data(),bytes,s.live,s.pending,s.budget,fallbacks[category(name)]);
        if(firstRefusal && mc2_diag::tagEnabled("LOAD_TRACE")) {
            char json[320];
            std::snprintf(json,sizeof json,"{\"stage\":\"vk_residency_refused\",\"name\":\"%.*s\",\"bytes\":%llu,\"live\":%llu,\"budget\":%llu}",
                static_cast<int>(std::min<size_t>(name.size(),120)),name.data(),static_cast<unsigned long long>(bytes),static_cast<unsigned long long>(s.live),static_cast<unsigned long long>(s.budget));
            mc2_diag::writeEvent("LOAD_TRACE",1,0,json);
        }
    }
}
Admission::~Admission() {
    if(bytes_) { auto& s=state(); std::lock_guard lock(s.mutex); s.pending-=bytes_; }
}
void Admission::commit(uint64_t key,std::string_view name,bool raw) {
    auto& s=state(); std::lock_guard lock(s.mutex);
    s.pending-=bytes_;
    recordAllocation(s,key,bytes_,name,raw); bytes_=0;
}
uint32_t imageLimit() { return state().imageEdge; }
bool imageSupported(const VkImageCreateInfo& info,std::string_view name) {
    VkImageFormatProperties p{};
    auto& s=state();
    const auto result=vkGetPhysicalDeviceImageFormatProperties(s.phys,info.format,info.imageType,info.tiling,info.usage,info.flags,&p);
    if(result==VK_SUCCESS && info.extent.width<=p.maxExtent.width && info.extent.height<=p.maxExtent.height &&
        info.extent.depth<=p.maxExtent.depth && info.arrayLayers<=p.maxArrayLayers && info.mipLevels<=p.maxMipLevels && (info.samples&p.sampleCounts)) return true;
    { std::lock_guard lock(s.mutex); ++s.denied; }
    std::fprintf(stderr,"[VK_RESIDENCY v1] refused=%.*s extent=%ux%u layers=%u reason=device_limits fallback=%s\n",
        static_cast<int>(name.size()),name.data(),info.extent.width,info.extent.height,info.arrayLayers,fallbacks[category(name)]);
    return false;
}
uint32_t shadowTier(uint32_t requested,uint64_t bpp,uint32_t copies) {
    uint32_t tier=requested; while(tier>512 && (tier>imageLimit() || !admit(static_cast<uint64_t>(tier)*tier*bpp*copies))) tier/=2;
    if(!admit(static_cast<uint64_t>(tier)*tier*bpp*copies)) {
        mc2::fmt::print_err("[VK_RESIDENCY v1] refused=shadow_map side={:d} fallback=off\n",mc2::fmt::as_u32(requested));
        return 0;
    }
    if(tier!=requested) mc2::fmt::print_err("[VK_RESIDENCY v1] refused=shadow_map side={:d} fallback=side_{:d}\n",mc2::fmt::as_u32(requested),mc2::fmt::as_u32(tier));
    return tier;
}
namespace {
void refreshLedgerLocked(State& s, uint64_t frame, size_t deferredEntries) {
    ZoneScopedN("VKInfra.Ledger.CrashSnapshot");
    int len=std::snprintf(s.ledger,sizeof(s.ledger),
        "{\"budget_bytes\":%llu,\"physical_budget_bytes\":%llu,\"pending_bytes\":%llu,\"within_budget\":%s,\"live_bytes\":%llu,\"peak_bytes\":%llu,"
        "\"vma_budget_bytes\":%llu,\"vma_usage_bytes\":%llu,\"vma_allocated_bytes\":%llu,\"dedicated_bytes\":%llu,\"deferred_bytes\":%llu,\"deferred_entries\":%zu,"
        "\"deferred_is_subset\":true,\"transition_overlap_included\":true,\"denials\":%llu,\"snapshot_frame\":%llu,\"vma_sample_frame\":%llu,\"categories\":{",
        static_cast<unsigned long long>(s.budget),static_cast<unsigned long long>(s.physicalBudget),static_cast<unsigned long long>(s.pending),s.peak<=s.budget?"true":"false",
        static_cast<unsigned long long>(s.live),static_cast<unsigned long long>(s.peak),static_cast<unsigned long long>(s.ledgerBudget),static_cast<unsigned long long>(s.ledgerUsage),
        static_cast<unsigned long long>(s.ledgerAllocated),static_cast<unsigned long long>(s.raw),static_cast<unsigned long long>(s.deferredBytes),deferredEntries,
        static_cast<unsigned long long>(s.denied),static_cast<unsigned long long>(frame),static_cast<unsigned long long>(s.ledgerMemoryFrame));
    for(size_t i=0;i<7 && len>0 && static_cast<size_t>(len)<sizeof(s.ledger)-3;++i)
        len+=std::snprintf(s.ledger+len,sizeof(s.ledger)-len,"%s\"%s\":{\"live\":%llu,\"peak\":%llu}",i?",":"",categories[i],
            static_cast<unsigned long long>(s.current[i]),static_cast<unsigned long long>(s.peaks[i]));
    if(len>0 && static_cast<size_t>(len)<sizeof(s.ledger)-2) std::snprintf(s.ledger+len,sizeof(s.ledger)-len,"}}");
}
}
std::string ledgerJson() {
    ZoneScopedN("VKInfra.Ledger.Sample");
    auto& s=state(); uint64_t os=0,usage=0,allocated=0;
    auto& ctx=getOrCreateEngineVulkanContext();
    { ZoneScopedN("VKInfra.Ledger.MemoryQuery"); ctx.deviceLocalMemory(os,usage,allocated); }
    std::lock_guard lock(s.mutex);
    s.ledgerBudget=os; s.ledgerUsage=usage; s.ledgerAllocated=allocated; s.ledgerMemoryFrame=ctx.tracker().frameNo();
    refreshLedgerLocked(s,ctx.tracker().frameNo(),ctx.deferred().size());
    return s.ledger;
}
void panel() {
    if(!ImGui::CollapsingHeader("Vulkan residency")) return;
    ledgerJson(); auto& s=state(); std::lock_guard lock(s.mutex);
    ImGui::Text("Live %.1f / %.0f MiB; peak %.1f MiB",static_cast<double>(s.live)/MiB,static_cast<double>(s.budget)/MiB,static_cast<double>(s.peak)/MiB);
    for(size_t i=0;i<7;++i) ImGui::Text("%s: %.1f MiB (peak %.1f)",categories[i],static_cast<double>(s.current[i])/MiB,static_cast<double>(s.peaks[i])/MiB);
    ImGui::Text("Deferred entries: %zu; allocation denials: %llu",getOrCreateEngineVulkanContext().deferred().size(),s.denied);
    ImGui::TextUnformatted("Live includes resources awaiting GPU completion and transition overlap.");
}
// xtick is the newest EXTRACTED sim tick, not the tick the recorded frame was built from: the present worker can still be recording
// frame N-1 when extract has already stamped N. Read it as "sim was at least this far"; the frame= field names the GPU frame.
void breadcrumb(std::string_view kind,std::string_view name,uint64_t hash,VkCommandBuffer cb, uint64_t frame) {
    auto& s=state(); const LONG sequence=InterlockedIncrement(&s.cursor); auto& crumb=s.crumbs[static_cast<uint32_t>(sequence)%s.crumbs.size()];
    if(InterlockedCompareExchange(&crumb.writing,1,0)!=0) return;
    std::snprintf(crumb.text,sizeof(crumb.text),"seq=%ld xtick=%ld frame=%llu kind=%.*s name=%.*s hash=%016llx",sequence,mc2::overlap::g_extractedTick.load(std::memory_order_relaxed),(frame == UINT64_MAX ? engineVulkanContextNoWait().tracker().frameNo() : frame),static_cast<int>(kind.size()),kind.data(),static_cast<int>(std::min<size_t>(name.size(),230)),name.data(),hash);
    InterlockedExchange(&crumb.writing,0);
    auto retain=[&](auto& ring,volatile LONG& cursor) {
        auto& entry=ring[static_cast<uint32_t>(InterlockedIncrement(&cursor))%ring.size()];
        if(InterlockedCompareExchange(&entry.writing,1,0)==0) { std::memcpy(entry.text,crumb.text,sizeof(entry.text)); InterlockedExchange(&entry.writing,0); }
    };
    if(kind=="shader" || kind=="pipeline") retain(s.identities,s.identityCursor);
    if(kind=="resource") retain(s.resources,s.resourceCursor);
    if(cb) {
        const auto index=static_cast<uint32_t>(InterlockedIncrement(&s.gpuCursor))%s.gpuCrumbs.size();
        auto& gpu=s.gpuCrumbs[index];
        InterlockedExchange(&gpu.writing,1); std::memcpy(gpu.text,crumb.text,sizeof(gpu.text)); InterlockedExchange(&gpu.writing,0);
        if(s.checkpoints) vkCmdSetCheckpointNV(cb,&gpu);
        if(s.markerMap) vkCmdWriteBufferMarkerAMD(cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,s.marker,VkDeviceSize(index)*sizeof(uint32_t),static_cast<uint32_t>(sequence));
    }
}
void crashSnapshot(std::string_view folder) {
    if(!statePtr) return;
    auto& s=*statePtr; char path[MAX_PATH]{}; std::snprintf(path,sizeof(path),"%.*s/gpu_breadcrumbs.txt",static_cast<int>(folder.size()),folder.data());
    HANDLE f=CreateFileA(path,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr); if(f==INVALID_HANDLE_VALUE) return;
    DWORD wrote=0; auto write=[&](std::string_view p) { WriteFile(f,p.data(),DWORD(std::min<size_t>(p.size(),2048)),&wrote,nullptr); WriteFile(f,"\r\n",2,&wrote,nullptr); };
    write(s.driver); write(s.packages); write(s.ledger);
    write("Recent shader/pipeline identities:");
    for(auto& c:s.identities) if(!c.writing && c.text[0]) write(c.text);
    write("Recent resource names (including retired resources):");
    for(auto& c:s.resources) if(!c.writing && c.text[0]) write(c.text);
    write("Recent recording ticks and GPU pass markers:");
    LONG end=s.cursor; for(LONG i=std::max<LONG>(1,end-255);i<=end;++i) { auto& c=s.crumbs[static_cast<uint32_t>(i)%s.crumbs.size()]; if(!c.writing) {
        write(c.text);
    }}
    write("GPU pass slots and completed sequences (zero means not reached):");
    for(size_t i=0;i<s.gpuCrumbs.size();++i) if(!s.gpuCrumbs[i].writing && s.gpuCrumbs[i].text[0]) {
        write(s.gpuCrumbs[i].text);
        if(s.markerMap) { char gpu[64]{}; std::snprintf(gpu,sizeof(gpu),"gpu_completed_sequence=%u",s.markerMap[i]); write(gpu); }
    }
    for(auto* p=s.deviceFault;*p;) {   // the VK_EXT_device_fault report of a lost device, after the pass slots
        const auto* e=std::strchr(p,'\n'); const size_t n=e?static_cast<size_t>(e-p):std::strlen(p);
        write(std::string_view(p,n)); p+=e?n+1:n;
    }
    CloseHandle(f);
    if(folder=="debug_state") return; // The device-loss snapshot already lives beside the latest state.
    std::snprintf(path,sizeof(path),"%.*s/latest_render_state.json",static_cast<int>(folder.size()),folder.data());
    // Keep crash-time copying independent of the C++ heap, just like the bundle's existing file writer.
    HANDLE input=CreateFileA("debug_state/latest_render_state.json",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(input==INVALID_HANDLE_VALUE) return;
    HANDLE output=CreateFileA(path,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(output!=INVALID_HANDLE_VALUE) {
        char block[4096]; DWORD count=0;
        while(ReadFile(input,block,sizeof(block),&count,nullptr) && count) {
            if(!WriteFile(output,block,count,&wrote,nullptr) || wrote!=count) break;
        }
        CloseHandle(output);
    }
    CloseHandle(input);
}
namespace {
// Recipes own the arrays referenced by Vulkan's temporary creation structures. Layouts/render passes belong to
// the original pipeline owner and remain alive until that owner removes this recipe.
struct Recipe {
    VkPipeline original=VK_NULL_HANDLE;
    bool isCompute=false, reloadable=true, retired=false;
    VkGraphicsPipelineCreateInfo g{}; VkComputePipelineCreateInfo c{};
    VkPipelineVertexInputStateCreateInfo vi{}; VkPipelineInputAssemblyStateCreateInfo ia{};
    VkPipelineTessellationStateCreateInfo tess{}; VkPipelineViewportStateCreateInfo vp{};
    VkPipelineRasterizationStateCreateInfo rs{}; VkPipelineMultisampleStateCreateInfo ms{};
    VkPipelineDepthStencilStateCreateInfo ds{}; VkPipelineColorBlendStateCreateInfo blend{};
    VkPipelineDynamicStateCreateInfo dyn{}; VkPipelineRenderingCreateInfo rendering{};
    std::vector<VkVertexInputBindingDescription> bindings; std::vector<VkVertexInputAttributeDescription> attributes;
    std::vector<VkViewport> viewports; std::vector<VkRect2D> scissors;
    std::vector<VkPipelineColorBlendAttachmentState> attachments; std::vector<VkDynamicState> dynamics;
    std::vector<VkFormat> formats; std::vector<VkSampleMask> sampleMasks;
    std::vector<VkPipelineShaderStageCreateInfo> stages; std::vector<Shader> shaders;
    // Specialization constants per stage (kept for the Wireframe twin: the fill pipeline's constants, re-wired by wire()).
    std::vector<std::vector<VkSpecializationMapEntry>> specMaps; std::vector<std::vector<unsigned char>> specBytes; std::vector<VkSpecializationInfo> specs;
    VkPipeline line=VK_NULL_HANDLE;   // Wireframe twin (scene debug view), built lazily by wireframeTwin()
    std::string diagName; uint64_t binds=0, firstBindFrame=0;   // MC2_DIAG_VERBOSE bind counter (name = shader paths)
    bool wireLogged=false, wireFailed=false;   // MC2_DIAG_VERBOSE report once per pipeline; a failed line pipeline is not retried
    uint64_t hash=0, warmKey=0;   // warmKey: background-warm manifest key (0 = not replayable)
    void stage(VkPipelineShaderStageCreateInfo info) {
        if(info.pNext || !info.pName || std::strcmp(info.pName,"main")) reloadable=false;
        auto it=state().shaders.find(info.module);
        if(it==state().shaders.end()) { reloadable=false; shaders.emplace_back(); }
        else { const auto& [module,sh]=*it; shaders.push_back(sh); hash^=sh.hash; }
        specMaps.emplace_back(); specBytes.emplace_back();
        if(const VkSpecializationInfo* si=info.pSpecializationInfo) {
            specMaps.back().assign(si->pMapEntries,si->pMapEntries+si->mapEntryCount);
            specBytes.back().assign(static_cast<const unsigned char*>(si->pData),static_cast<const unsigned char*>(si->pData)+si->dataSize);
        }
        info.pName="main"; info.pSpecializationInfo=nullptr; info.pNext=nullptr; stages.push_back(info);
    }
    // The capture saw LatestStages' temporary modules (destroyed when graphics()/compute() return): keep the caller's live handles.
    void keepCallerModules(std::span<const VkPipelineShaderStageCreateInfo> caller) {
        for(size_t i=0;i<stages.size() && i<caller.size();++i) stages[i].module=caller[i].module;
        wire();
    }
    void capture(const VkGraphicsPipelineCreateInfo& in) {
        g=in;
        for(uint32_t i=0;i<in.stageCount;++i) stage(in.pStages[i]);
        if(in.pNext) {
            const auto* base=static_cast<const VkBaseInStructure*>(in.pNext);
            if(base->sType==VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO && !base->pNext) {
                rendering=*static_cast<const VkPipelineRenderingCreateInfo*>(in.pNext);
                if(rendering.colorAttachmentCount) formats.assign(rendering.pColorAttachmentFormats,rendering.pColorAttachmentFormats+rendering.colorAttachmentCount);
            } else reloadable=false;
        }
        if(in.flags&VK_PIPELINE_CREATE_DERIVATIVE_BIT) reloadable=false;
        if(in.pVertexInputState) { vi=*in.pVertexInputState;
            if(vi.vertexBindingDescriptionCount) bindings.assign(vi.pVertexBindingDescriptions,vi.pVertexBindingDescriptions+vi.vertexBindingDescriptionCount);
            if(vi.vertexAttributeDescriptionCount) attributes.assign(vi.pVertexAttributeDescriptions,vi.pVertexAttributeDescriptions+vi.vertexAttributeDescriptionCount); }
        if(in.pInputAssemblyState) ia=*in.pInputAssemblyState;
        if(in.pTessellationState) tess=*in.pTessellationState;
        if(in.pViewportState) { vp=*in.pViewportState;
            if(vp.pViewports) viewports.assign(vp.pViewports,vp.pViewports+vp.viewportCount);
            if(vp.pScissors) scissors.assign(vp.pScissors,vp.pScissors+vp.scissorCount); }
        if(in.pRasterizationState) rs=*in.pRasterizationState;
        if(in.pMultisampleState) { ms=*in.pMultisampleState; if(ms.pSampleMask) sampleMasks.assign(ms.pSampleMask,ms.pSampleMask+(static_cast<uint32_t>(ms.rasterizationSamples)+31)/32); }
        if(in.pDepthStencilState) ds=*in.pDepthStencilState;
        if(in.pColorBlendState) { blend=*in.pColorBlendState; if(blend.attachmentCount) attachments.assign(blend.pAttachments,blend.pAttachments+blend.attachmentCount); }
        if(in.pDynamicState) { dyn=*in.pDynamicState; if(dyn.dynamicStateCount) dynamics.assign(dyn.pDynamicStates,dyn.pDynamicStates+dyn.dynamicStateCount); }
        if(vi.pNext || ia.pNext || tess.pNext || vp.pNext || rs.pNext || ms.pNext || ds.pNext || blend.pNext || dyn.pNext) reloadable=false;
    }
    void wire() {
        g.pStages=stages.data(); c.stage=stages.front();
        specs.resize(stages.size());
        for(size_t i=0;i<stages.size();++i) {
            if(specMaps[i].empty()) { stages[i].pSpecializationInfo=nullptr; continue; }
            specs[i]=VkSpecializationInfo{static_cast<uint32_t>(specMaps[i].size()),specMaps[i].data(),specBytes[i].size(),specBytes[i].data()};
            stages[i].pSpecializationInfo=&specs[i];
        }
        if(g.pVertexInputState) { vi.pVertexBindingDescriptions=bindings.data(); vi.pVertexAttributeDescriptions=attributes.data(); g.pVertexInputState=&vi; }
        if(g.pInputAssemblyState) g.pInputAssemblyState=&ia;
        if(g.pTessellationState) g.pTessellationState=&tess;
        if(g.pViewportState) { vp.pViewports=viewports.empty()?nullptr:viewports.data(); vp.pScissors=scissors.empty()?nullptr:scissors.data(); g.pViewportState=&vp; }
        if(g.pRasterizationState) g.pRasterizationState=&rs;
        if(g.pMultisampleState) { ms.pSampleMask=sampleMasks.empty()?nullptr:sampleMasks.data(); g.pMultisampleState=&ms; }
        if(g.pDepthStencilState) g.pDepthStencilState=&ds;
        if(g.pColorBlendState) { blend.pAttachments=attachments.data(); g.pColorBlendState=&blend; }
        if(g.pDynamicState) { dyn.pDynamicStates=dynamics.data(); g.pDynamicState=&dyn; }
        if(rendering.sType) { rendering.pColorAttachmentFormats=formats.data(); g.pNext=&rendering; }
    }
    // A scene pipeline: vertex-fed or procedural depth-tested geometry rasterized into colour. Post, present and HUD
    // pipelines use a render pass; depth-only casters write no colour.
    bool sceneColour() const {
        return rendering.sType && rendering.colorAttachmentCount && (vi.vertexAttributeDescriptionCount || ds.depthTestEnable) &&
               std::any_of(attachments.begin(),attachments.end(),[](const VkPipelineColorBlendAttachmentState& a){ return a.colorWriteMask!=0; });
    }
};
auto& recipes() { static auto* r=std::make_unique<std::unordered_map<uint64_t,std::unique_ptr<Recipe>>>().release(); return *r; }
auto& pipelineTokens() { static auto* r=std::make_unique<std::unordered_map<VkPipeline,uint64_t>>().release(); return *r; }
uint64_t nextPipelineToken=0;
struct RetiredPipeline { VkDevice device; VkPipeline handle; ~RetiredPipeline() { if(handle) vkDestroyPipeline(device,handle,nullptr); }
    RetiredPipeline(VkDevice d,VkPipeline p):device(d),handle(p){} RetiredPipeline(RetiredPipeline&& o) noexcept:device(o.device),handle(std::exchange(o.handle,VK_NULL_HANDLE)){} };
// Swaps every live pipeline that uses any module in `updates` (matched by .spv file name), all or nothing, so define variants
// of one source publish together. Caller holds state().mutex; runs at the render-thread frame boundary.
bool swapModules(const std::vector<Shader>& updates,std::string& why,size_t& swapped) {
    auto& s=state();
    auto updateFor=[&](std::string_view path) -> const Shader* {
        const auto name=std::filesystem::path(path).filename();
        for(const auto& u:updates) if(std::filesystem::path(u.path).filename()==name) return &u;
        return nullptr;
    };
    struct Pending { Recipe* recipe; VkPipeline pipeline; std::vector<Shader> shaders; };
    std::vector<Pending> pending; bool ok=true; size_t affected=0;
    for(auto& [handle,r]:recipes()) {
        if(r->retired) continue;
        bool match=false; for(auto& shader:r->shaders) if(updateFor(shader.path)) { match=true; }
        if(!match) continue; ++affected;
        if(!r->reloadable || !ok) { ok=false; break; }
        auto updated=r->shaders; std::vector<VkShaderModule> modules; r->wire();
        // The recipe keeps the caller's original module handles (the Wireframe twin recompiles from them); the temporary
        // modules below are destroyed after pipeline creation, so the originals are restored whatever the outcome.
        std::vector<VkShaderModule> originals; originals.reserve(r->stages.size()); for(const auto& st:r->stages) originals.push_back(st.module);
        for(size_t i=0;i<updated.size();++i) {
            if(const Shader* u=updateFor(updated[i].path)) { updated[i].code=u->code; updated[i].hash=u->hash; }
            VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; ci.codeSize=updated[i].code.size()*4; ci.pCode=updated[i].code.data(); VkShaderModule m=VK_NULL_HANDLE;
            if(vkCreateShaderModule(s.dev,&ci,nullptr,&m)!=VK_SUCCESS) { ok=false; break; }
            modules.push_back(m); r->stages[i].module=m;
        }
        r->wire(); VkPipeline replacement=VK_NULL_HANDLE;
        const ::graphics::HangLoadScope reloadLoad;
        if(ok) ok=(r->isCompute?vkCreateComputePipelines(s.dev,s.cache,1,&r->c,nullptr,&replacement):vkCreateGraphicsPipelines(s.dev,s.cache,1,&r->g,nullptr,&replacement))==VK_SUCCESS;
        for(size_t i=0;i<originals.size();++i) r->stages[i].module=originals[i];
        r->wire();
        for(auto m:modules) vkDestroyShaderModule(s.dev,m,nullptr);
        if(replacement) pending.push_back({r.get(),replacement,std::move(updated)});
        if(!ok) break;
    }
    if(!ok || !affected) { for(auto& p:pending) vkDestroyPipeline(s.dev,p.pipeline,nullptr); why=!affected?"no_live_pipeline":"stale_ABI_or_pipeline_creation"; return false; }
    // Later pipeline variants built from the original modules pick up the newest code too (LatestStages).
    for(auto& p:pending) for(auto& shader:p.shaders) if(const Shader* u=updateFor(shader.path)) {
        s.overrides[shader.path]=Shader{shader.path,u->code,u->hash}; breadcrumb("shader",shader.path,u->hash);
    }
    // All stages of every affected pipeline succeeded. Publish together at the render-thread frame boundary.
    for(auto& p:pending) {
        const VkPipeline old=p.recipe->original;
        const uint64_t token=pipelineTokens().at(old); pipelineTokens().erase(old); pipelineTokens()[p.pipeline]=token;
        getOrCreateEngineVulkanContext().retire(RetiredPipeline(s.dev,old));
        if (p.recipe->line) getOrCreateEngineVulkanContext().retire(RetiredPipeline(s.dev,p.recipe->line));
        p.recipe->line=VK_NULL_HANDLE; p.recipe->wireFailed=false;
        p.recipe->original=p.pipeline; p.recipe->shaders=std::move(p.shaders); p.recipe->hash=0;
        for(auto& shader:p.recipe->shaders) p.recipe->hash^=shader.hash;
        breadcrumb("pipeline","reloaded",p.recipe->hash);
    }
    s.dirty=true; swapped=pending.size();
    return true;
}
void reload() {
    static auto lastPoll = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - lastPoll < std::chrono::seconds(1)) return;
    lastPoll = now;
    ZoneScopedN("VKInfra.Reload.Poll");
    std::ifstream request("shader_reload.request"); if(!request) return;
    std::string action,path,candidate,oldHash,newHash; std::getline(request,action); std::getline(request,path); std::getline(request,candidate); std::getline(request,oldHash); std::getline(request,newHash); request.close();
    std::error_code fileError; std::filesystem::remove("shader_reload.request",fileError);
    auto fail=[&](std::string_view reason) { std::fprintf(stderr,"[VK_SHADER_RELOAD v1] failure_keeps_old reason=%.*s shader=%s\n",static_cast<int>(reason.size()),reason.data(),path.c_str()); std::fflush(stderr); };
    if(action!="validated-v1") { fail(candidate.empty()?path.c_str():candidate.c_str()); return; }
    const auto shaderDir = std::filesystem::weakly_canonical("shaders", fileError);
    if(fileError) { fail("shader_directory"); return; }
    const auto originalPath = std::filesystem::weakly_canonical(path, fileError);
    if(fileError) { fail("invalid_original_path"); return; }
    // validated-v1 carries only one module. These variants share coverage/discard
    // code, so neither may reload until the protocol can publish both atomically.
    const auto moduleName = originalPath.filename();
    if(moduleName == "vfx_vegetation.frag.spv" || moduleName == "vfx_vegetation_shade.frag.spv") {
        fail("vegetation_fragment_requires_atomic_pair"); return;
    }
    if(moduleName == "water_geom.frag.spv" || moduleName == "water_geom_early.frag.spv") {
        fail("water_fragment_requires_define_preserving_atomic_pair"); return;
    }
    for(const auto& name : {path, candidate}) {
        const auto resolved = std::filesystem::weakly_canonical(name, fileError);
        const auto relative = resolved.lexically_relative(shaderDir);
        if(fileError || relative.empty() || *relative.begin() == ".." || resolved.extension() != ".spv" ||
           (name == candidate && resolved == originalPath)) {
            fail("path_outside_shaders"); return;
        }
    }
    // The compile/reflection command supplies a content-bound request. Reject a stale request, even if the file name matches.
    uint64_t expectedOld=0,expectedNew=0;
    try { expectedOld=std::stoull(oldHash,nullptr,16); expectedNew=std::stoull(newHash,nullptr,16); } catch(...) { fail("malformed_request"); return; }
    std::ifstream original(path,std::ios::binary|std::ios::ate);
    if(!original || original.tellg()<20 || original.tellg()>16*MiB) { fail("invalid_original"); return; }
    std::vector<char> originalCode(static_cast<size_t>(original.tellg())); original.seekg(0);
    original.read(originalCode.data(),originalCode.size());
    if(!original || hashBytes(originalCode.data(),originalCode.size())!=expectedOld) { fail("stale_original"); return; }
    std::ifstream in(candidate,std::ios::binary|std::ios::ate); if(!in || in.tellg()<20 || in.tellg()>16*MiB || in.tellg()%4!=0) { fail("invalid_candidate"); return; }
    std::vector<uint32_t> code(static_cast<size_t>(in.tellg())/4); in.seekg(0); in.read(reinterpret_cast<char*>(code.data()),code.size()*4);
    if(!in || code[0]!=0x07230203 || hashBytes(code.data(),code.size()*4)!=expectedNew) { fail("candidate_hash"); return; }
    in.close(); // Windows CRT file handles must close before candidate cleanup.
    auto& s=state(); std::lock_guard lock(s.mutex);
    std::string why; size_t swapped=0;
    if(!swapModules({Shader{path,code,expectedNew}},why,swapped)) { fail(why); return; }
    // Publish in memory; the deployed SPIR-V and its manifest stay reproducible.
    std::filesystem::remove(candidate,fileError);
    mc2::fmt::print_err("[VK_SHADER_RELOAD v1] success pipelines={:d} shader={} old={:016x} new={:016x} retirement=graphics_timeline\n",mc2::fmt::as_size(swapped),path.c_str(),mc2::fmt::as_u64(expectedOld),mc2::fmt::as_u64(expectedNew)); std::fflush(stderr);
}
// In-game tune mode request: compiled SPIR-V per module, applied at the next frame() under the same all-or-nothing swap.
struct ModuleRequest { std::mutex mutex; std::vector<Shader> modules; bool pending=false; std::string status="idle"; };
ModuleRequest& moduleRequest() { static auto* r=std::make_unique<ModuleRequest>().release(); return *r; }
void applyModuleRequest() {
    auto& q=moduleRequest(); std::vector<Shader> modules;
    { std::lock_guard l(q.mutex); if(!q.pending) return; q.pending=false; modules.swap(q.modules); }
    for(auto& m:modules) m.hash=hashBytes(m.code.data(),m.code.size()*4);
    auto& s=state(); std::string why; size_t swapped=0; bool ok;
    { std::lock_guard lock(s.mutex); ok=swapModules(modules,why,swapped); }
    std::string status=ok?"reloaded "+std::to_string(swapped)+" pipelines from "+std::to_string(modules.size())+" modules":"failure_keeps_old "+why;
    mc2::fmt::print_err("[VK_SHADER_RELOAD v1] tune modules={:d} {}\n",mc2::fmt::as_size(modules.size()),status); std::fflush(stderr);
    std::lock_guard l(q.mutex); q.status=std::move(status);
}
// Some owners keep their original shader modules for later pipeline variants. Those variants must use the latest reload too.
struct LatestStages {
    std::vector<VkShaderModule> temporary;
    VkResult update(VkPipelineShaderStageCreateInfo& stage) {
        auto& s=state(); const auto found=s.shaders.find(stage.module);
        if(found==s.shaders.end()) return VK_SUCCESS;
        const auto& [originalModule,original]=*found;
        const auto latest=s.overrides.find(original.path);
        if(latest==s.overrides.end()) return VK_SUCCESS;
        const auto& [path,updated]=*latest;
        if(updated.hash==original.hash) return VK_SUCCESS;
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize=updated.code.size()*4; ci.pCode=updated.code.data();
        VkShaderModule module=VK_NULL_HANDLE; const auto result=vkCreateShaderModule(s.dev,&ci,nullptr,&module);
        if(result!=VK_SUCCESS) return result;
        temporary.push_back(module); s.shaders[module]=updated; stage.module=module; return VK_SUCCESS;
    }
    ~LatestStages() { auto& s=state(); for(auto module:temporary) { s.shaders.erase(module); vkDestroyShaderModule(s.dev,module,nullptr); } }
};
}
void shader(VkShaderModule module,std::string_view path,std::span<const uint32_t> code) {
    auto& s=state(); std::lock_guard lock(s.mutex); Shader sh{std::string(path),std::vector<uint32_t>(code.begin(),code.end()),hashBytes(code.data(),code.size_bytes())};
    breadcrumb("shader",path,sh.hash); s.shaders[module]=std::move(sh);
}
void forgetShader(VkShaderModule module) {
    auto& s=state(); std::lock_guard lock(s.mutex); s.shaders.erase(module);
}
void requestModuleReload(std::vector<std::pair<std::string,std::vector<uint32_t>>> modules) {
    auto& q=moduleRequest(); std::lock_guard l(q.mutex);
    q.modules.clear();
    for(auto& [name,code]:modules) q.modules.push_back(Shader{std::move(name),std::move(code),0});
    q.pending=true; q.status="pending";
}
std::string moduleReloadStatus() { auto& q=moduleRequest(); std::lock_guard l(q.mutex); return q.status; }
// VK_EXT_pipeline_creation_feedback (core in 1.3), only under MC2_DIAG_VERBOSE: the driver's own compile time per pipeline and per stage,
// and whether the pipeline cache answered. WHAT: one [VK_PIPE_FB v1] row per pipeline named by its shader paths, tagged with the load phase
// (or main-loop phase outside loading). WHY: first-load and first-frame stalls are pipeline compiles on a cold cache; the rows say which, how long, and whether warm runs hit.
struct CreationFeedback {
    std::vector<VkPipelineCreationFeedback> pipeline; std::vector<std::vector<VkPipelineCreationFeedback>> stages;
    std::vector<VkPipelineCreationFeedbackCreateInfo> chain; std::vector<std::string> names;
    explicit CreationFeedback(uint32_t n) : pipeline(n), stages(n), chain(n), names(n) {}
    // pNext of the create info is chained to the feedback struct; the caller's copy of the create info array carries it.
    template<class CI> void add(uint32_t i, CI& ci, std::span<const VkPipelineShaderStageCreateInfo> st) {
        const auto count = static_cast<uint32_t>(st.size());
        auto& s=state(); stages[i].assign(count,VkPipelineCreationFeedback{});
        for(uint32_t k=0;k<count;++k) { const auto f=s.shaders.find(st[k].module); if(k) names[i]+="+"; names[i]+=f!=s.shaders.end()?f->second.path:"?"; }
        chain[i]={VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO,ci.pNext,&pipeline[i],count,stages[i].data()};
        ci.pNext=&chain[i];
    }
    void report(std::string_view kind,uint32_t n,uint64_t frame,uint64_t baseToken,bool adopted) const {
        const std::string loading(::graphics::loading_phase());
        const char* phase=loading.empty()?::graphics::current_main_phase():loading.c_str();
        for(uint32_t i=0;i<n;++i) {
            const bool valid=(pipeline[i].flags&VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT)!=0, hit=(pipeline[i].flags&VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT)!=0;
            std::string perStage; for(const auto& f:stages[i]) { char t[24]; std::snprintf(t,sizeof t,"%s%.2f",perStage.empty()?"":",",f.duration/1e6); perStage+=t; }
            // CreationFeedback is only constructed by the MC2_DIAG_VERBOSE paths below.
            std::fprintf(stderr,"[VK_PIPE_FB v1] seq=%llu kind=%.*s name=%s ms=%.3f hit=%d valid=%d stages_ms=%s phase=%s frame=%llu adopted=%d\n",static_cast<unsigned long long>(baseToken+1+i),static_cast<int>(kind.size()),kind.data(),names[i].c_str(),pipeline[i].duration/1e6,hit?1:0,valid?1:0,
                perStage.c_str(),phase,static_cast<unsigned long long>(frame),adopted?1:0);
        }
    }
};
// Shader lookup for the warm-up manifest; the caller holds state().mutex (the registry is guarded by it).
static const mc2vk::warm::ShaderFn& warmShaderLookup() {
    static const mc2vk::warm::ShaderFn fn=[](VkShaderModule m,uint64_t& hash,const uint32_t*& code,size_t& words) {
        auto& s=state(); const auto it=s.shaders.find(m); if(it==s.shaders.end()) return false;
        hash=it->second.hash; code=it->second.code.data(); words=it->second.code.size(); return true; };
    return fn;
}
// The "N / total" the loading screen shows while shaders compile: the total is the recipe manifest (what earlier runs built), unknown (0) on a first-ever run.
static uint32_t shaderTotal(uint32_t done) { const uint32_t m=mc2vk::warm::stats().manifest; return m ? (std::max)(m,done) : 0; }
// The "N" of that line: pipelines the workers finished plus the ones the main thread took itself, so the count moves while the main thread waits.
static uint32_t shaderDone(uint32_t created) { const auto w=mc2vk::warm::stats(); return (std::max)(created,w.compiled+w.failed+w.claimedByMain); }
// Keep the normal recipe, owner token and reload path even on a worker hit.
// Driver batches can refer to prior elements by index and must stay intact.
static bool takeWarm(VkDevice dev, const std::vector<mc2vk::warm::EntryPtr>& entries,
                     const VkAllocationCallbacks* allocator, VkPipeline* out) {
    for (auto& w : entries) if (w) {
        if (auto h = mc2vk::warm::claim(dev, *w, !allocator && entries.size() == 1)) {
            *out = h;
            return true;
        }
    }
    return false;
}
static VkResult graphicsImpl(VkDevice dev,uint32_t n,const VkGraphicsPipelineCreateInfo* info,const VkAllocationCallbacks* allocator,VkPipeline* out,uint64_t frame,bool optional) {
    if (frame == UINT64_MAX) frame = getOrCreateEngineVulkanContext().tracker().frameNo();
    auto& s=state(); std::unique_lock lock(s.mutex); const auto begin=std::chrono::steady_clock::now();
    const VkGraphicsPipelineCreateInfo* const caller=info; std::vector<VkGraphicsPipelineCreateInfo> updated(info,info+n);
    std::vector<std::vector<VkPipelineShaderStageCreateInfo>> stages(n); LatestStages latest;
    for(uint32_t i=0;i<n;++i) {
        stages[i].assign(info[i].pStages,info[i].pStages+info[i].stageCount);
        for(auto& stage:stages[i]) if(const auto result=latest.update(stage); result!=VK_SUCCESS) { std::fill(out,out+n,VK_NULL_HANDLE); return result; }
        updated[i].pStages=stages[i].data();
    }
    // Describe each pipeline for the background warm-up before the feedback chain is attached; the main thread then waits only on a worker already compiling that same pipeline.
    std::vector<mc2vk::warm::EntryPtr> warmEntries(n);
    for(uint32_t i=0;i<n;++i) warmEntries[i]=mc2vk::warm::captureGraphics(updated[i],warmShaderLookup());
    if(optional) {
        *out=VK_NULL_HANDLE;
        if(!warmEntries[0]) return VK_INCOMPLETE;
        const auto result=mc2vk::warm::request(dev,*warmEntries[0],out);
        if(result!=VK_SUCCESS) return result;
        optional=*out!=VK_NULL_HANDLE;   // nothing handed over: create it below from the filled cache
    }
    std::optional<CreationFeedback> feedback; std::vector<const void*> callerNext(n);
    if(s.creationFeedback && mc2::gate::get<"MC2_DIAG_VERBOSE">()) {
        feedback.emplace(n);
        for(uint32_t i=0;i<n;++i) { callerNext[i]=updated[i].pNext; feedback->add(i,updated[i],stages[i]); }
    }
    info=updated.data();
    // The driver compile (the slow part) runs outside the infra mutex so binds and lookups on other threads never wait behind it; the pipeline cache is internally synchronized.
    VkResult result=VK_SUCCESS;
    bool adopted=optional;
    if(!optional) {
        const VkPipelineCache cache=s.cache; ++s.compiling;
        const uint32_t shadersDone=static_cast<uint32_t>(s.creations+n);
        lock.unlock();
        const ::graphics::HangLoadScope buildLoad;   // the wait on a warm-up compile is as long as the compile itself
        const uint32_t shown=shaderDone(shadersDone);
        mc2::load::StatusScope shaderStatus(mc2::load::Step::Shaders,shown,shaderTotal(shown));
        adopted=takeWarm(dev,warmEntries,allocator,out);
        if(!adopted)
            ::graphics::loading_work([&] { result=vkCreateGraphicsPipelines(dev,cache,n,info,allocator,out); });
        lock.lock(); if(--s.compiling==0) s.compileIdle.notify_all();
    }
    if(feedback) { feedback->report("graphics",n,frame,nextPipelineToken,adopted); for(uint32_t i=0;i<n;++i) updated[i].pNext=callerNext[i]; }   // the recipe below captures the caller's chain, not the feedback struct
    if(result!=VK_SUCCESS) { for(uint32_t i=0;i<n;++i) if(out[i]) { vkDestroyPipeline(dev,out[i],allocator); out[i]=VK_NULL_HANDLE; } }
    const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count(); s.creationMs+=ms; s.creations+=n; s.dirty=true; mc2_hitch2::stats().pipelineCreates.fetch_add(n,std::memory_order_relaxed);
    for(uint32_t i=0;i<n;++i) if(out[i]) { auto r=std::make_unique<Recipe>(); r->original=out[i]; if(feedback) r->diagName=feedback->names[i]; r->capture(info[i]); r->keepCallerModules({caller[i].pStages,caller[i].stageCount});
        if(warmEntries[i]) { r->warmKey=mc2vk::warm::keyOf(*warmEntries[i]); mc2vk::warm::created(std::move(warmEntries[i])); } breadcrumb("pipeline","graphics",r->hash,VK_NULL_HANDLE,frame); const uint64_t token=++nextPipelineToken; pipelineTokens()[out[i]]=token; recipes()[token]=std::move(r); }
    if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[VK_PIPELINE_CREATE v1] kind=graphics count={:d} ms={:.3f} frame={:d}\n",mc2::fmt::as_u32(n),ms,mc2::fmt::as_u64(frame));
    return result;
}
VkResult graphics(VkDevice dev,VkPipelineCache,uint32_t n,const VkGraphicsPipelineCreateInfo* info,const VkAllocationCallbacks* allocator,VkPipeline* out,uint64_t frame) {
    return graphicsImpl(dev,n,info,allocator,out,frame,false);
}
VkResult requestGraphics(VkDevice dev,const VkGraphicsPipelineCreateInfo& info,VkPipeline* out,uint64_t frame) {
    return graphicsImpl(dev,1,&info,nullptr,out,frame,true);
}
VkResult compute(VkDevice dev,VkPipelineCache,uint32_t n,const VkComputePipelineCreateInfo* info,const VkAllocationCallbacks* allocator,VkPipeline* out,uint64_t frame) {
    if (frame == UINT64_MAX) frame = getOrCreateEngineVulkanContext().tracker().frameNo();
    auto& s=state(); std::unique_lock lock(s.mutex); const auto begin=std::chrono::steady_clock::now();
    const VkComputePipelineCreateInfo* const caller=info; std::vector<VkComputePipelineCreateInfo> updated(info,info+n); LatestStages latest;
    for(auto& item:updated) if(const auto result=latest.update(item.stage); result!=VK_SUCCESS) { std::fill(out,out+n,VK_NULL_HANDLE); return result; }
    std::vector<mc2vk::warm::EntryPtr> warmEntries(n);
    for(uint32_t i=0;i<n;++i) warmEntries[i]=mc2vk::warm::captureCompute(updated[i],warmShaderLookup());
    std::optional<CreationFeedback> feedback; std::vector<const void*> callerNext(n);
    if(s.creationFeedback && mc2::gate::get<"MC2_DIAG_VERBOSE">()) {
        feedback.emplace(n);
        for(uint32_t i=0;i<n;++i) { callerNext[i]=updated[i].pNext; feedback->add(i,updated[i],{&updated[i].stage, 1}); }
    }
    info=updated.data();
    const VkPipelineCache cache=s.cache; ++s.compiling;
    const uint32_t shadersDone=static_cast<uint32_t>(s.creations+n);
    lock.unlock();   // compile outside the infra mutex, as in graphics()
    const ::graphics::HangLoadScope buildLoad;
    const uint32_t shown=shaderDone(shadersDone);
    mc2::load::StatusScope shaderStatus(mc2::load::Step::Shaders,shown,shaderTotal(shown));
    VkResult result=VK_SUCCESS;
    const bool adopted=takeWarm(dev,warmEntries,allocator,out);
    if(!adopted)
        ::graphics::loading_work([&] { result=vkCreateComputePipelines(dev,cache,n,info,allocator,out); });
    lock.lock(); if(--s.compiling==0) s.compileIdle.notify_all();
    if(feedback) { feedback->report("compute",n,frame,nextPipelineToken,adopted); for(uint32_t i=0;i<n;++i) updated[i].pNext=callerNext[i]; }
    if(result!=VK_SUCCESS) { for(uint32_t i=0;i<n;++i) if(out[i]) { vkDestroyPipeline(dev,out[i],allocator); out[i]=VK_NULL_HANDLE; } }
    const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count(); s.creationMs+=ms; s.creations+=n; s.dirty=true; mc2_hitch2::stats().pipelineCreates.fetch_add(n,std::memory_order_relaxed);
    for(uint32_t i=0;i<n;++i) if(out[i]) { auto r=std::make_unique<Recipe>(); r->original=out[i]; if(feedback) r->diagName=feedback->names[i]; r->isCompute=true; r->c=info[i]; r->stage(info[i].stage); r->keepCallerModules({&caller[i].stage,1});
        if(warmEntries[i]) { r->warmKey=mc2vk::warm::keyOf(*warmEntries[i]); mc2vk::warm::created(std::move(warmEntries[i])); } if(info[i].pNext) r->reloadable=false; breadcrumb("pipeline","compute",r->hash,VK_NULL_HANDLE,frame); const uint64_t token=++nextPipelineToken; pipelineTokens()[out[i]]=token; recipes()[token]=std::move(r); }
    if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[VK_PIPELINE_CREATE v1] kind=compute count={:d} ms={:.3f} frame={:d}\n",mc2::fmt::as_u32(n),ms,mc2::fmt::as_u64(frame)); return result;
}
void setSceneViewport(VkCommandBuffer cb, uint32_t w, uint32_t h) {
    float jpx[2];
    RenderCore::temporal::sceneJitterPixels(g_mc2RenderFrame, jpx);
    const VkViewport vp{jpx[0], jpx[1], static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
    vkCmdSetViewport(cb, 0, 1, &vp);
    const VkRect2D scissor{{0, 0}, {w, h}};   // a pipeline with a dynamic scissor takes the whole scene target; a static one ignores it
    vkCmdSetScissor(cb, 0, 1, &scissor);
}
void bind(VkCommandBuffer cb,VkPipelineBindPoint point,VkPipeline pipeline) {
    // Scene debug view Wireframe: a scene pipeline binds its line-fill twin (built from the recipe on first use).
    const VkPipeline bound = point==VK_PIPELINE_BIND_POINT_GRAPHICS && RenderCore::sceneDebugView().mode==RenderCore::ViewMode::Wireframe ? wireframeTwin(pipeline) : pipeline;
    auto& s=state(); std::lock_guard lock(s.mutex); auto it=pipelineTokens().find(pipeline);
    if(it!=pipelineTokens().end()) { const auto& [handle,token]=*it; auto& rec=*recipes().at(token); breadcrumb("bind","pipeline",rec.hash); if(!rec.binds++) { rec.firstBindFrame=g_mc2RenderFrame; if(rec.warmKey) mc2vk::warm::firstBound(rec.warmKey); } }
    vkCmdBindPipeline(cb,point,bound);
}
VkPipeline wireframeTwin(VkPipeline fill) {
    auto& s=state(); if(!s.dev) return fill;
    std::lock_guard lock(s.mutex); const auto it=pipelineTokens().find(fill);
    if(it==pipelineTokens().end()) return fill;
    const auto& [handle,token]=*it;
    Recipe& r=*recipes().at(token);
    if(r.isCompute || r.retired || !r.sceneColour()) {
        // MC2_DIAG_VERBOSE: which scene pipelines stay filled (once per pipeline).
        const bool report=mc2::gate::get<"MC2_DIAG_VERBOSE">() && !r.isCompute && !r.retired && !r.wireLogged;
        if(report) { r.wireLogged=true; mc2::fmt::print_err("[WIREFRAME_TWIN] stays filled: dynamic rendering {} colour attachments {} vertex attributes {} blend attachments {}\n",
            mc2::fmt::as_u32(r.rendering.sType!=0),mc2::fmt::as_u32(r.rendering.colorAttachmentCount),mc2::fmt::as_u32(r.vi.vertexAttributeDescriptionCount),mc2::fmt::as_u32(r.attachments.size())); }
        return fill;
    }
    if(!r.line && !r.wireFailed) {
        // The capture keeps the driver compile and the recipe storage under the infra mutex: a dev view, once per pipeline bound.
        r.wire();
        VkGraphicsPipelineCreateInfo g=r.g;
        VkPipelineRasterizationStateCreateInfo rs=r.rs; rs.polygonMode=VK_POLYGON_MODE_LINE; g.pRasterizationState=&rs;
        // The recipe holds the caller's modules; a reloaded shader reaches the twin through LatestStages, as for any later variant.
        std::vector<VkPipelineShaderStageCreateInfo> stages(r.stages); LatestStages latest;
        VkResult result=VK_SUCCESS;
        for(auto& stage:stages) if(result==VK_SUCCESS) result=latest.update(stage);
        g.pStages=stages.data();
        VkPipeline twin=VK_NULL_HANDLE;
        const ::graphics::HangLoadScope twinLoad;
        if(result==VK_SUCCESS) result=vkCreateGraphicsPipelines(s.dev,s.cache,1,&g,nullptr,&twin);
        if(result==VK_SUCCESS) r.line=twin;
        else { r.wireFailed=true; if(mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[WIREFRAME_TWIN] line pipeline failed: result {}\n",mc2::fmt::as_u32(result)); }
    }
    return r.line ? r.line : fill;
}
uint64_t adoptPipeline(VkDevice,VkPipeline pipeline) {
    auto& s=state(); std::lock_guard lock(s.mutex); auto it=pipelineTokens().find(pipeline);
    if(it!=pipelineTokens().end()) { const auto& [handle,token]=*it; return token; }
    auto r=std::make_unique<Recipe>(); r->original=pipeline; r->reloadable=false;
    const uint64_t token=++nextPipelineToken; pipelineTokens()[pipeline]=token; recipes()[token]=std::move(r); return token;
}
VkPipeline currentPipeline(uint64_t token) {
    auto& s=state(); std::lock_guard lock(s.mutex); auto it=recipes().find(token);
    if(it==recipes().end()) return VK_NULL_HANDLE;
    const auto& [key,recipe]=*it; return recipe->original;
}
// MC2_DIAG_VERBOSE: one [VK_PIPE_BINDS v1] row per pipeline at destruction/shutdown (seq joins the [VK_PIPE_FB v1] creation row).
static void dumpBindRow(uint64_t seq,const Recipe& r) {
    if(!mc2::gate::get<"MC2_DIAG_VERBOSE">()) return;
    std::fprintf(stderr,"[VK_PIPE_BINDS v1] seq=%llu name=%s binds=%llu first_frame=%llu\n",static_cast<unsigned long long>(seq),r.diagName.empty()?"?":r.diagName.c_str(),static_cast<unsigned long long>(r.binds),static_cast<unsigned long long>(r.firstBindFrame));
}
void dumpPipelineBinds() { std::lock_guard lock(state().mutex); for(const auto& [token,r]:recipes()) dumpBindRow(token,*r); }
void destroyOwnedPipeline(uint64_t token) {
    auto& s=state(); std::lock_guard lock(s.mutex); auto it=recipes().find(token); if(it==recipes().end()) return;
    dumpBindRow(token,*it->second);
    const auto& [key,recipe]=*it; const auto pipeline=recipe->original;
    if(recipe->line) getOrCreateEngineVulkanContext().retire(RetiredPipeline(s.dev,recipe->line));   // Wireframe twin: a frame may still bind it
    pipelineTokens().erase(pipeline); recipes().erase(it); vkDestroyPipeline(s.dev,pipeline,nullptr);
}
void deferPipeline(uint64_t token) {
    auto& s=state(); std::lock_guard lock(s.mutex); auto it=recipes().find(token);
    // Retired pipeline owners can outlive their creation layouts; they are no longer reload candidates.
    if(it!=recipes().end()) { auto& [key,recipe]=*it; recipe->retired=true; }
}
void frame() {
    auto& s=state(); if(!s.dev) return;
    static const bool hotReload=mc2::gate::get<"MC2_SHADER_HOT_RELOAD">();
    if(pollsReloadRequestFile(hotReload)) reload();
    applyModuleRequest();
    if(s.measureFrames) {
        const auto now=std::chrono::steady_clock::now();
        if(s.firstFrameStarted) s.firstFrames.push_back(std::chrono::duration<double,std::milli>(now-s.previousFrame).count());
        s.firstFrameStarted=true; s.previousFrame=now;
        if(s.firstFrames.size()==120) {
            std::sort(s.firstFrames.begin(),s.firstFrames.end());
            if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[VK_FIRST_FRAMES v1] count=120 p95_ms={:.3f} max_ms={:.3f} late_pipeline_creations={:d}\n",s.firstFrames[113],s.firstFrames.back(),mc2::fmt::as_u64(s.creations-s.prewarmCreations)); s.measureFrames=false;
        }
    }
    const uint64_t f=getOrCreateEngineVulkanContext().tracker().frameNo();
    if(f%120==0) {
        if(mc2::gate::get<"MC2_DIAG_VERBOSE">() || mc2_diag::tagRequested("VK_RESIDENCY")) {
            const auto json=ledgerJson();
            mc2::fmt::print_err("[VK_RESIDENCY v1] {}\n",json.c_str());
        } else {
            std::lock_guard lock(s.mutex);
            refreshLedgerLocked(s,f,getOrCreateEngineVulkanContext().deferred().size());
        }
    }
    // Persistence can retrieve driver data, hash and flush to disk. Keep it at
    // load completion and ordered shutdown, outside the gameplay frame path.
}
// The loading-screen step a resource family's prewarm stands for.
static mc2::load::Step prewarmStep(std::string_view family) {
    using mc2::load::Step;
    if(family=="shadows" || family=="shadow_bake") return Step::Shadows;
    if(family=="sky") return Step::Sky;
    if(family=="terrain" || family=="water") return Step::Terrain;
    return Step::Models;
}
void prewarm(int width,int height) {
    if(width<=0 || height<=0 || !getOrCreateEngineVulkanContext().valid()) return;
    auto& s=state(); const auto begin=std::chrono::steady_clock::now(); const uint64_t before=s.creations;
    const double pipelineMsBefore=s.creationMs;
    std::uint32_t familiesDone=0;   // the bar counts finished families: the warm calls and finishLoading
    const auto warm =[&](std::string_view family, int (*prepare)(int,int)) {
        ZoneScopedN("Mission::prewarmResource");
        ZoneName(family.data(), family.size());
        ::graphics::pump_loading_events();
        const auto started=std::chrono::steady_clock::now();
        mc2::load::Scope loadScope(mc2::load::entry(family));   // family names are literals
        mc2::load::StatusScope status(prewarmStep(family));
        const int ready=prepare(width,height);
        mc2::load::g_bar.family(++familiesDone);
        if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) std::fprintf(stderr,"[VK_LOAD_RESOURCE v1] family=%.*s ready=%d ms=%.3f\n",static_cast<int>(family.size()),family.data(),ready,
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count());
        return ready;
    };
    int ready=0;
    ready+=warm("terrain",mc2_vk_terrain_island_prewarm);
    ready+=warm("props",mc2_vk_color_prop_island_prewarm);
    ready+=warm("mechs",mc2_vk_mech_island_prewarm);
    ready+=warm("legacy",mc2_vk_legacy_shape_island_prewarm);
    ready+=warm("sky",mc2_vk_sky_island_prewarm);
    ready+=warm("water",mc2_vk_water_island_prewarm);
    ready+=warm("vegetation",mc2_vk_vfx_island_prewarm);
    ready+=warm("shadows",mc2_vk_shadow_island_prewarm);
    mc2_vk_overlay_prewarm(width,height);
    ready+=mc2_vk_impact_decals_prewarm(width,height);
    ready+=warm("imgui",mc2_vk_imgui_prewarm);
    if(auto* post=getGosPostProcess()) { post->prewarmVkFog(); post->prewarmVkScreenFx(); post->prewarmVkHzb(); }
    {
        auto& present=getOrCreateEnginePresentVk();
        const bool presentReady=present.prewarmPipelines();
        ready+=presentReady ? 1 : 0;
        // Fail at load, naming the cause (a missing shader file reads "stale or incomplete install"), not at the first present.
        if(!presentReady && present.valid())
            mc2::fatalBackendFailure(("mission load: the present pipelines could not be prepared: "+present.health().fallback_reason).c_str());
    }
    { MC2_LOAD_SCOPE("finishLoading"); mc2::load::StatusScope status(mc2::load::Step::Textures); getOrCreateEngineVulkanContext().textures().finishLoading(); }
    mc2::load::g_bar.family(++familiesDone);
    warm("shadow_bake",mc2_vk_shadow_island_load_bake);   // F1: after every family, so the bake inputs (prop geometry, alpha array) are resident
    saveCache();
    reportPipereg("mission_prewarm_end");
    (void)ledgerJson();  // Fresh driver counters for crashes before the first periodic snapshot.
    if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) mc2::fmt::print_err("[VK_LOAD_RESOURCE v1] pipeline_creation_ms={:.3f}\n",s.creationMs-pipelineMsBefore);
    s.prewarmCreations=s.creations; s.firstFrames.clear(); s.measureFrames=true; s.firstFrameStarted=false;
    if (mc2::gate::get<"MC2_DIAG_VERBOSE">()) std::fprintf(stderr,"[VK_PIPELINE_PREWARM v1] ready=%d families=9 pipelines=%llu ms=%.3f size=%dx%d\n",ready,s.creations-before,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count(),width,height);
}
VkResult checkDeviceResult(VkResult result, const char* operation) {
    static_assert(DeviceLoss::lost == VK_ERROR_DEVICE_LOST);
    if (result == VK_ERROR_DEVICE_LOST && state().loss.observe(result, operation, mc2::overlap::isOwner(mc2::overlap::Owner::Render)))
        deviceLost();
    return result;
}

// Only the render owner may read the context here. A WSI failure reaches it through the latch.
static void takeDeviceFault() {
    auto& s=state();
    const VulkanContext& ctx=getOrCreateEngineVulkanContext();
    if(!ctx.deviceFaultEnabled()) return;
    size_t used=0;
    auto put=[&](auto fmt, auto... args) {
        if(used+1>=sizeof(s.deviceFault)) return;
        const int n=std::snprintf(s.deviceFault+used,sizeof(s.deviceFault)-used,fmt,args...);
        if(n>0) used+=std::min<size_t>(static_cast<size_t>(n),sizeof(s.deviceFault)-used-1);
    };
    {
        VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
        const VkResult first=vkGetDeviceFaultInfoEXT(ctx.device(),&counts,nullptr);
        if(first<0) { put("device_fault: no report (vkGetDeviceFaultInfoEXT=%d)\n",static_cast<int>(first)); return; }
        std::vector<VkDeviceFaultAddressInfoEXT> infos(counts.addressInfoCount);
        std::vector<VkDeviceFaultVendorInfoEXT> vendors(counts.vendorInfoCount);
        VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
        info.pAddressInfos=infos.empty()?nullptr:infos.data();
        info.pVendorInfos=vendors.empty()?nullptr:vendors.data();
        counts.vendorBinarySize=0;  // The crash bundle collects textual diagnostics only.
        const VkResult r=vkGetDeviceFaultInfoEXT(ctx.device(),&counts,&info);
        if(r<0) { put("device_fault: read failed (vkGetDeviceFaultInfoEXT=%d)\n",static_cast<int>(r)); return; }
        info.description[sizeof(info.description)-1]=0;
        put("device_fault: result=%d description=%s\n",static_cast<int>(r),info.description);
        for(const VkDeviceFaultAddressInfoEXT& a:infos)
            put("device_fault reported_address=0x%016llx type=0x%x address_precision=0x%llx\n",static_cast<unsigned long long>(a.reportedAddress),
                static_cast<unsigned>(a.addressType),static_cast<unsigned long long>(a.addressPrecision));
        for(VkDeviceFaultVendorInfoEXT& v:vendors) {
            v.description[sizeof(v.description)-1]=0;
            put("device_fault vendor_info: description=%s code=0x%016llx data=0x%016llx\n",v.description,
                static_cast<unsigned long long>(v.vendorFaultCode),static_cast<unsigned long long>(v.vendorFaultData));
        }
    }
}
void deviceLost() {
    auto& s=state();
    const char* operation = s.loss.first();
    if (!operation) operation = "graphics queue";
    const std::string reason = std::string("Vulkan device lost at ") + operation;
    // Leave the cause in the session record even if the driver never returns the optional diagnostics.
    crashbundle_note_vk("device", std::string("VK_ERROR_DEVICE_LOST at ") + operation);
    breadcrumb("device_lost",reason);
    takeDeviceFault();
    if(s.checkpoints && vkGetQueueCheckpointDataNV) {
        std::array<VkCheckpointDataNV,64> checkpoints{};
        for(auto& checkpoint:checkpoints) checkpoint.sType=VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV;
        uint32_t count=static_cast<uint32_t>(checkpoints.size()); vkGetQueueCheckpointDataNV(getOrCreateEngineVulkanContext().graphicsQueue(),&count,checkpoints.data());
        for(uint32_t i=0;i<std::min<uint32_t>(count,static_cast<uint32_t>(checkpoints.size()));++i) {
            const auto ptr=reinterpret_cast<uintptr_t>(checkpoints[i].pCheckpointMarker);
            const auto begin=reinterpret_cast<uintptr_t>(s.gpuCrumbs.data()),end=begin+sizeof(s.gpuCrumbs);
            if(ptr>=begin && ptr<end && (ptr-begin)%sizeof(State::Crumb)==0) {
                char text[384]{}; std::memcpy(text,reinterpret_cast<State::Crumb*>(ptr)->text,sizeof(text));
                breadcrumb("gpu_checkpoint",text,static_cast<uint64_t>(checkpoints[i].stage));
            }
        }
    }
    std::error_code ec; std::filesystem::create_directories("debug_state",ec); crashSnapshot("debug_state");
    mc2::fmt::print_err("[VK_BREADCRUMBS v1] device_lost snapshot=debug_state/gpu_breadcrumbs.txt\n");
    mc2::fatalBackendFailure(reason.c_str(), crashbundle_device_lost);
}
bool deviceLostLatched() { return state().loss.first() != nullptr; }
}
void mc2PrewarmMissionPipelines() {
    if(auto* post=getGosPostProcess()) mc2vk::infra::prewarm(post->getWidth(),post->getHeight());
    extern void gosRendererPrepareHudTextures();
    gosRendererPrepareHudTextures();
}

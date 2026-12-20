// Astra HIGH 12-19: each case compiles the real source block (sliced by tests/unit/CMakeLists.txt) against a fake context.
#include "doctest.h"
#include <cstdarg>
#include <cstdint>
#include <vector>

#ifndef ZoneScopedN
#define ZoneScopedN(name)
#endif

// #51 vulkan_shadow_mech_casters.cpp stage(): a buffer replaced before the other failed to grow keeps its descriptors dirty.
namespace astra_mech_desc {
using VkBuffer = int;
using VkDeviceSize = uint64_t;
constexpr int VK_BUFFER_USAGE_STORAGE_BUFFER_BIT = 0x20;
struct Buf { VkBuffer h = 0; VkBuffer get() const { return h; } };
struct Casters {
    Buf instBuf_[2], boneBuf_[2];
    VkDeviceSize instCap_[2] = {}, boneCap_[2] = {};
    bool descDirty_[2] = {};
    bool failBone = false;
    VkBuffer nextHandle = 100;
    std::vector<std::pair<VkBuffer, VkBuffer>> written;   // (instance, bone) handles each descriptor write saw
    bool ensureBuffer(Buf& b, VkDeviceSize& cap, VkDeviceSize bytes, int, const char* name) {
        if (bytes <= cap) return true;
        if (failBone && name[11] == 'B') return false;   // "shadow.mechBone"
        b.h = nextHandle++; cap = bytes; return true;
    }
    void writeDescriptors(uint32_t parity) { written.emplace_back(instBuf_[parity].get(), boneBuf_[parity].get()); }
    void stage(uint32_t parity, VkDeviceSize instBytes, VkDeviceSize boneBytes) {
#include "astra_mech_desc.inc"
    }
};
}

TEST_CASE("astra_high_1219/mech_caster_descriptors_survive_partial_growth_failure") {
    astra_mech_desc::Casters c;
    c.instBuf_[0].h = 1; c.boneBuf_[0].h = 10; c.instCap_[0] = 16; c.boneCap_[0] = 16;
    c.failBone = true;
    c.stage(0, 32, 32);   // the instance buffer is replaced, the bone buffer fails to grow: stage() returns early
    CHECK(c.written.empty());
    c.failBone = false;
    c.stage(0, 16, 16);   // both fit now: neither handle changes, but the set still names the destroyed instance buffer
    REQUIRE(c.written.size() == 1);
    CHECK(c.written[0].first == c.instBuf_[0].get());
    c.stage(0, 16, 16);   // clean afterwards: no redundant rewrite
    CHECK(c.written.size() == 1);
}

// #57 vulkan_terrain_island_run.cpp warm_command_buffers(): a failed retire must not reset a pool that may hold a pending buffer.
namespace astra_pool_retire {
using VkDevice = int; using VkCommandPool = int; using VkCommandBuffer = int; using VkResult = int;
constexpr int VK_SUCCESS = 0, VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO = 42, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT = 1;
struct VkCommandBufferBeginInfo { int sType = 0; int flags = 0; };
int resets = 0, begins = 0, logs = 0;
bool waitOk = true;
inline void vkResetCommandPool(VkDevice, VkCommandPool, int) { ++resets; }
inline VkResult vkBeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) { ++begins; return VK_SUCCESS; }
inline VkResult vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
inline void vlog(const char*, ...) { ++logs; }
namespace mc2vk {
constexpr uint32_t kMaxFramesInFlight = 2;
struct GpuTicket { static GpuTicket both(GpuTicket, GpuTicket) { return {}; } };
struct VulkanContext { bool wait(GpuTicket, uint64_t, const char*) { return waitOk; } };
inline VulkanContext& getOrCreateEngineVulkanContext() { static VulkanContext c; return c; }
}
struct Pool { VkCommandPool p = 7; VkCommandPool get() const { return p; } explicit operator bool() const { return p != 0; } };
struct TerrainIsland {
    VkDevice device = 1;
    mc2vk::GpuTicket submitted[2], ovlSubmitted[2], clearSubmitted[2];
    VkCommandBuffer cbuf[4] = {1, 2, 3, 4};
    Pool slotPool[4];
    const void* colorRes = nullptr; const void* normalRes = nullptr; const void* depthRes = nullptr;
};
inline void warm_command_buffers(TerrainIsland* s) {
#include "astra_pool_retire.inc"
}
}

TEST_CASE("astra_high_1219/prewarm_skips_pool_reset_when_retire_fails") {
    using namespace astra_pool_retire;
    TerrainIsland s;
    resets = begins = 0; waitOk = false;
    warm_command_buffers(&s);
    CHECK(resets == 0);
    CHECK(begins == 0);
    resets = 0; waitOk = true;
    warm_command_buffers(&s);
    CHECK(resets == 4);   // retired: every slot pool warms
}

// #73 bdactor_tree.cpp selectActiveLOD(): the touch prepass runs it on workers, so an LOD switch must not touch the shared registry there.
namespace astra_tree_lod {
int registryCalls = 0;
namespace GpuStaticPropRegistry { inline void setRtTreeRecipe(int32_t, int32_t) { ++registryCalls; } }
namespace mc2::lodpop {
enum class Kind { Tree };
struct Census { void note(Kind, float) {} };
inline Census& census() { static Census c; return c; }
}
struct Tree {
    long activeLOD = 0;
    float _eyeMeters = 0.0f;
    bool needsFullBakeNextFrame = false;
    bool rtTreeRecipePending_ = false;
    int32_t getShadowCasterRecipeIndex() const { return 3; }
    int32_t getStaticRecipeIndex() const { return 4 + static_cast<int32_t>(activeLOD); }
    void switchTail(int _wantLOD) {
#include "astra_tree_lod.inc"
        }
    }
};
}

TEST_CASE("astra_high_1219/tree_lod_switch_defers_registry_write") {
    using namespace astra_tree_lod;
    Tree t;
    registryCalls = 0;
    t.switchTail(1);
    CHECK(t.activeLOD == 1);
    CHECK(registryCalls == 0);         // worker-safe: no shared registry write
    CHECK(t.rtTreeRecipePending_);     // published by commitRtTreeRecipe() on the serial side
}

#include "doctest.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <limits>
#include <memory>
#include <mutex>   // vk_frame_ring.h (included inside the anonymous namespace below) needs it already declared
#include <vector>
#include "../../GameOS/gameos/gos_terrain_lighting.h"
#include "../../GameOS/gameos/light_pool_culling.h"
#include "../../mclib/mc2fmt.h"   // the sliced stage() logs through mc2::fmt (LG12a)

namespace {
#include "../../GameOS/gameos/vk_frame_ring.h"
using VkDeviceSize = uint64_t;
constexpr int VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC = 0;
constexpr int VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC = 1;
bool failPipeline = false, failDescriptors = false;
unsigned pipelineAttempts = 0, descriptorAttempts = 0, lowerLogs = 0;
struct Pipeline {
    bool valid = false;
    explicit operator bool() const { return valid; }
    bool create(int, const char*, std::initializer_list<std::pair<int,int>>, const char*, bool logFailures) {
        ++pipelineAttempts;
        if (failPipeline && logFailures) ++lowerLogs;
        return valid = !failPipeline;
    }
};
struct Sets {
    bool valid = false;
    int count = 0;
    int set(int index) const { return valid && index >= 0 && index < count; }
    bool create(int, Pipeline&, int slots, const char*, bool logFailures) {
        ++descriptorAttempts;
        count = slots;
        if (failDescriptors && logFailures) ++lowerLogs;
        return valid = !failDescriptors;
    }
};
namespace mc2vk {
struct FrameAlloc {
    std::shared_ptr<std::vector<char>> bytes;
    void* ptr = nullptr;
    explicit operator bool() const { return bool(bytes); }
};
struct VulkanContext {
    uint64_t frame = 1;
    VkDeviceSize rejectAbove = UINT64_MAX;
    bool rejectAll = false;
    unsigned allocations = 0;
    VulkanContext& tracker() { return *this; }
    uint64_t frameNo() const { return frame; }
    int device() const { return 0; }
    FrameAlloc frameAlloc(VkDeviceSize size) {
        ++allocations;
        if (rejectAll || size > rejectAbove) return {};
        auto bytes = std::make_shared<std::vector<char>>(size);
        return {bytes, bytes->data()};
    }
};
VulkanContext ctx;
VulkanContext& getOrCreateEngineVulkanContext() { return ctx; }
struct LightLists {
    Pipeline pipeline_;
    Sets sets_;
    FrameAlloc params_;
    uint64_t frame_ = ~uint64_t(0);
    uint64_t attempted_ = ~uint64_t(0), retryAt_ = 0, failures_ = 0;
    uint32_t retryDelay_ = 1;
    const char* failure_ = nullptr;
    std::array<FrameAlloc,3> spans_{};
    static constexpr uint32_t kDim = 64;
    uint32_t poolWords_ = 0;
    float minInv[4]{};
#include "light_lists_stage.inc"
};
}
// The production gate uses a class-type string parameter.
namespace mc2::gate {
template<size_t N> struct Key { char value[N]; constexpr Key(const char (&s)[N]) { std::copy_n(s,N,value); } };
template<Key Name> bool get() { return true; }
}
struct TerrainIsland { mc2vk::LightLists lightLists; };
struct Mc2TerrainTier1Feed {
    const void* poolLights = nullptr;
    float lightPoolMoverScale = 1;
    const uint32_t* lightGridHeader = nullptr;
    const uint32_t* lightGridIndices = nullptr;
    uint32_t lightGridHeaderWords = 0, lightGridIndexWords = 0;
};
void vlog(const char*, ...) {}
#define ZoneScopedN(name)
#include "terrain_light_stage.inc"
#undef ZoneScopedN
}

TEST_CASE("LightLists/optional failures retain terrain bindings and recover next frame") {
    for (int fault = 0; fault < 5; ++fault) {
        mc2vk::ctx = {};
        failPipeline = fault == 0; failDescriptors = fault == 1;
        mc2vk::ctx.rejectAbove = fault == 2 ? 1048576 : fault == 3 ? 65536 : UINT64_MAX;
        mc2vk::ctx.rejectAll = fault == 4;
        TerrainIsland island;
        std::vector<gos_terrain_lighting::GpuTerrainLight> lights(4096);
        for (int i = 0; i < 80; ++i) { lights[i].lightType = 1; lights[i].farDistance = 10; }   // pool must exceed the 1 MiB fault threshold
        Mc2TerrainTier1Feed feed; feed.poolLights = lights.data();
        int32_t count = 4096, dim = 64;
        mc2vk::FrameAlloc spans[3];
        CHECK(stage_light_pool(&island,feed,count,dim,spans) == (fault != 4));
        CHECK(dim == 0);
        CHECK(count == (fault >= 3 ? 0 : 4096));
        CHECK(island.lightLists.frame_ != mc2vk::ctx.frame);
        if (fault != 4) for (auto& span : spans) CHECK(bool(span));
        ++mc2vk::ctx.frame;
        failPipeline = failDescriptors = false;
        mc2vk::ctx.rejectAll = false; mc2vk::ctx.rejectAbove = UINT64_MAX;
        count = 4096; dim = 64;
        CHECK(stage_light_pool(&island,feed,count,dim,spans));
        CHECK(count == 4096); CHECK(dim == 64);
        CHECK(island.lightLists.sets_.valid);
        for (uint32_t slot = 0; slot < mc2vk::kMaxFramesInFlight; ++slot)
            CHECK(island.lightLists.sets_.set(slot) != 0);
        CHECK(spans[2].bytes->size() > 4u); CHECK(spans[2].bytes->size() <= (1u + 64u*64u*4096u)*4u);
    }
}

TEST_CASE("LightLists/failures cache same-frame attempts and back off with bounded diagnostics") {
    for (int fault = 0; fault < 5; ++fault) {
        CAPTURE(fault);
        mc2vk::ctx = {};
        pipelineAttempts = descriptorAttempts = lowerLogs = 0;
        failPipeline = fault == 0; failDescriptors = fault == 1;
        mc2vk::ctx.rejectAbove = fault == 2 ? 1048576 : fault == 3 ? 65536 : UINT64_MAX;
        mc2vk::ctx.rejectAll = fault == 4;
        TerrainIsland island;
        std::vector<gos_terrain_lighting::GpuTerrainLight> lights(4096);
        for (int i = 0; i < 80; ++i) { lights[i].lightType = 1; lights[i].farDistance = 10; }   // pool must exceed the 1 MiB fault threshold
        Mc2TerrainTier1Feed feed; feed.poolLights = lights.data();
        // Terrain and overlays call the real stage wrapper repeatedly. Only
        // fallback allocations may repeat: the accelerator tries once per frame.
        for (unsigned call = 0; call < 4; ++call) {
            int32_t count = 4096, dim = 64;
            mc2vk::FrameAlloc spans[3];
            const auto allocations = mc2vk::ctx.allocations;
            CHECK(stage_light_pool(&island, feed, count, dim, spans) == (fault != 4));
            CHECK(dim == 0);
            CHECK(count == (fault >= 3 ? 0 : 4096));
            CHECK(island.lightLists.failures_ == 1);
            // A rejected index request consumes no successful accelerator span.
            if (fault == 2) CHECK(mc2vk::ctx.allocations - allocations == (call == 0 ? 4 : 3));
        }
        const char* failure = nullptr;
        mc2vk::FrameAlloc spans[3];
        for (uint64_t frame = 2; frame <= 1024; ++frame) {
            mc2vk::ctx.frame = frame;
            const auto attempts = island.lightLists.failures_;
            const bool eligible = frame >= island.lightLists.retryAt_;
            const auto allocations = mc2vk::ctx.allocations;
            CHECK_FALSE(island.lightLists.stage(mc2vk::ctx, lights.data(), 4096, 1, spans, failure));
            CHECK(island.lightLists.failures_ == attempts + unsigned(eligible));
            if (!eligible) CHECK(mc2vk::ctx.allocations == allocations);
            CHECK(island.lightLists.retryDelay_ <= 256);
            const auto after = mc2vk::ctx.allocations;
            CHECK_FALSE(island.lightLists.stage(mc2vk::ctx, lights.data(), 4096, 1, spans, failure));
            CHECK(mc2vk::ctx.allocations == after);
        }
        CHECK(island.lightLists.failures_ <= 12);
        CHECK(lowerLogs == (fault < 2 ? 1 : 0));
        CHECK(pipelineAttempts <= 12);
        CHECK(descriptorAttempts <= 12);
        // Restore resources at the next scheduled retry. Same-frame success is
        // then reused by all receivers without another allocation.
        mc2vk::ctx.frame = island.lightLists.retryAt_;
        failPipeline = failDescriptors = false;
        mc2vk::ctx.rejectAll = false; mc2vk::ctx.rejectAbove = UINT64_MAX;
        CHECK(island.lightLists.stage(mc2vk::ctx, lights.data(), 4096, 1, spans, failure));
        CHECK(island.lightLists.failures_ == 0);
        CHECK(failure == nullptr);
        const auto allocations = mc2vk::ctx.allocations;
        CHECK(island.lightLists.stage(mc2vk::ctx, lights.data(), 4096, 1, spans, failure));
        CHECK(mc2vk::ctx.allocations == allocations);
    }
}

TEST_CASE("LightLists/parked lamps do not stretch the grid or index pool") {
    mc2vk::ctx = {};
    failPipeline = failDescriptors = false;
    std::array<gos_terrain_lighting::GpuTerrainLight, 3> lights{};
    for (auto& l : lights) { l.lightType = 1; l.farDistance = 100; }
    lights[0].position[0] = 500;
    lights[1].position[0] = 99000; // A real light near the supported map edge.
    lights[1].position[1] = 1000;
    for (auto& v : lights[2].position) v = -999999;
    mc2vk::LightLists grid;
    mc2vk::FrameAlloc spans[3];
    const char* failure = nullptr;
    REQUIRE(grid.stage(mc2vk::ctx, lights.data(), 2, 1, spans, failure));
    const std::array<float, 4> baseline{grid.minInv[0], grid.minInv[1], grid.minInv[2], grid.minInv[3]};
    const auto words = grid.poolWords_;
    ++mc2vk::ctx.frame;
    REQUIRE(grid.stage(mc2vk::ctx, lights.data(), 3, 1, spans, failure));
    CHECK(1.0f / grid.minInv[2] == 1.0f / baseline[2]);
    for (unsigned a = 0; a < 4; ++a) CHECK(grid.minInv[a] == baseline[a]);
    CHECK(grid.poolWords_ == words);
    const auto staged = [&] { return static_cast<const gos_terrain_lighting::GpuTerrainLight*>(spans[0].ptr); };
    CHECK(std::memcmp(staged(), lights.data(), 2 * sizeof lights[0]) == 0);
    CHECK(staged()[2].lightType == 0);
    for (unsigned a = 0; a < 2; ++a) {
        CHECK(grid.minInv[a] <= lights[1].position[a] - lights[1].farDistance);
        CHECK(grid.minInv[a] + 64 / grid.minInv[a + 2] >= lights[1].position[a] + lights[1].farDistance);
    }
    // Mirror light_lists.comp.slang's prism test: the copied parked lamp
    // contributes no indices, so excluding it from capacity is safe.
    for (unsigned cell = 0; cell < 64 * 64; ++cell) {
        float distance2 = 0;
        for (unsigned a = 0; a < 2; ++a) {
            const float lo = grid.minInv[a] + (a ? cell / 64 : cell % 64) / grid.minInv[a + 2];
            const float hi = lo + 1 / grid.minInv[a + 2];
            const float delta = lights[2].position[a] - std::clamp(lights[2].position[a], lo, hi);
            distance2 += delta * delta;
        }
        const float r = lights[2].farDistance * 1.00001f;
        CHECK(distance2 > r * r);
    }
    for (unsigned axis = 0; axis < 3; ++axis) {
        lights[2].position[0] = lights[2].position[1] = lights[2].position[2] = 0;
        lights[2].position[axis] = std::numeric_limits<float>::quiet_NaN();
        ++mc2vk::ctx.frame;
        REQUIRE(grid.stage(mc2vk::ctx, lights.data(), 3, 1, spans, failure));
        CHECK(grid.poolWords_ == words);
        for (unsigned a = 0; a < 4; ++a) CHECK(grid.minInv[a] == baseline[a]);
        CHECK(staged()[2].lightType == 0);
    }
    // Parked by z alone (or reaching the map from far away): XY is on the map, so only a cleared type keeps the shader from binning it past the pool.
    lights[2] = lights[0];
    lights[2].position[2] = 200000;
    ++mc2vk::ctx.frame;
    REQUIRE(grid.stage(mc2vk::ctx, lights.data(), 3, 1, spans, failure));
    CHECK(grid.poolWords_ == words);
    CHECK(staged()[2].lightType == 0);
    CHECK(staged()[0].lightType == 1);
}

TEST_CASE("LightLists/empty and all parked pools retain a finite grid and cursor") {
    mc2vk::ctx = {};
    failPipeline = failDescriptors = false;
    gos_terrain_lighting::GpuTerrainLight parked{};
    parked.lightType = 1; parked.farDistance = 100;
    for (auto& v : parked.position) v = -999999;
    for (uint32_t count : {0u, 1u}) {
        mc2vk::LightLists grid;
        mc2vk::FrameAlloc spans[3];
        const char* failure = nullptr;
        REQUIRE(grid.stage(mc2vk::ctx, &parked, count, 1, spans, failure));
        for (unsigned a = 0; a < 2; ++a) {
            CHECK(grid.minInv[a] == -1.0f);
            CHECK(1.0f / grid.minInv[a + 2] == 2.0f / 64);
        }
        CHECK(grid.poolWords_ == 1);
        REQUIRE(spans[2].bytes->size() == sizeof(uint32_t));
        CHECK(*static_cast<const uint32_t*>(spans[2].ptr) == 1);
    }
}

TEST_CASE("LightLists/bench light_grid row needs a staged, finite cell width") {
    // MC2_LIGHT_GRID=0 never calls stage(): minInv[2] stays 0 and the width is inf; a NaN width is no row either.
    mc2vk::LightLists unstaged;
    const float inf = 1.0f / unstaged.minInv[2];
    for (float last : {0.0f, 240.0f}) {
        CHECK_FALSE(light_grid_row_due(inf, last));
        CHECK_FALSE(light_grid_row_due(std::numeric_limits<float>::quiet_NaN(), last));
        CHECK_FALSE(light_grid_row_due(0.0f, last));
    }
    CHECK(light_grid_row_due(240.0f, 0.0f));
    CHECK_FALSE(light_grid_row_due(350.0f, 240.0f));
    CHECK(light_grid_row_due(15000.0f, 240.0f));
    CHECK(light_grid_row_due(240.0f, 15000.0f));
}

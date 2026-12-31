#include <cstdint>
#include <string_view>
#include "doctest.h"
#include "terrain_prepass_predicate.inc"

TEST_CASE("terrain prepass visible hidden visible") {
    CHECK(terrainPrepassActive(true, false));
    CHECK_FALSE(terrainPrepassActive(true, true));
    CHECK(terrainPrepassActive(true, false));
    CHECK_FALSE(terrainPrepassActive(false, false));
    CHECK_FALSE(terrainPrepassActive(false, true));
}

TEST_CASE("terrain depth recipe overrides") {
    constexpr int VK_FALSE = 0, VK_COMPARE_OP_EQUAL = 2;
    struct Recipe { bool depthOnly, depthEqual, maskedDepth = false; };
    struct Build {
        struct Attachment { unsigned colorWriteMask = 15; } cba[2];
        int stages[2] = {1, 2};
        struct Depth { int depthWriteEnable = 1, depthCompareOp = 6; } ds;
    };
    auto fill = [](const Recipe& r) {
        Build B;
#include "terrain_depth_overrides.inc"
        return B;
    };
    auto depth = fill({true, false});
    CHECK(depth.cba[0].colorWriteMask == 0);
    CHECK(depth.cba[1].colorWriteMask == 0);
    CHECK(depth.stages[1] == 0);
    CHECK(depth.ds.depthWriteEnable == 1);
    CHECK(depth.ds.depthCompareOp == 6);
    auto masked = fill({true, false, true});
    CHECK(masked.stages[1] == 2);
    CHECK(masked.cba[0].colorWriteMask == 0);
    CHECK(masked.cba[1].colorWriteMask == 0);
    CHECK(masked.ds.depthWriteEnable == 1);
    auto equal = fill({false, true});
    CHECK(equal.ds.depthWriteEnable == 0);
    CHECK(equal.ds.depthCompareOp == VK_COMPARE_OP_EQUAL);
    CHECK(equal.cba[0].colorWriteMask == 15);
}

namespace {
using VkShaderModule = std::string_view;
namespace mc2vk {
struct OwnedShaderModule {
    VkShaderModule name;
    explicit operator bool() const { return !name.empty(); }
    VkShaderModule get() const { return name; }
};
using OwnedPipeline = bool;
}
struct TerrainPipelineRecipe {
    VkShaderModule vert, frag;
    bool planar = false, cache = false, depthEqual = false, depthOnly = false;
    bool headland = false, skirt = false, maskedDepth = false;
};
#include "cliff_recipes.inc"

TEST_CASE("terrain and registry require both sides of the cliff cut") {
    for (bool cache : {false, true}) for (bool prepass : {false, true}) {
        CliffPipelines p{};
        TerrainPipelineRecipe base{"ground", "colour"};
        base.cache = cache;
        base.depthEqual = prepass;
        cliffPipelines(p, base, "skirt", true,
            [](const char* name) { return mc2vk::OwnedShaderModule{name}; },
            [&](std::string_view, const auto& r, bool& built) {
                if (r.headland) CHECK(r.vert == "terrain_tier1_cliff_list.vert.spv");
                else {
                    CHECK(r.maskedDepth == prepass);
                    CHECK(r.depthOnly == prepass);
                    CHECK((r.vert == "skirt") == r.skirt);
                    if (!prepass) CHECK(r.frag.ends_with("_list.frag.spv"));
                }
                built = true;
            });
        CHECK(p.ready(false, prepass, false, true));
        CHECK(p.ready(true, prepass, false, true));
        p.rock[0] = false;
        CHECK_FALSE(p.ready(false, prepass, false, true));
        p.cutSkirtDepth[1] = p.skirt = false;
        CHECK_FALSE(p.ready(true, prepass, false, true));
        if (!prepass) CHECK(p.ready(true, false, true, false));
    }
}

constexpr uint32_t maxTerrainBindings = 31;
enum { VK_SHADER_STAGE_VERTEX_BIT = 1, VK_SHADER_STAGE_FRAGMENT_BIT = 2,
       VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
       VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC };
struct VkDescriptorSetLayoutBinding {
    uint32_t binding, descriptorType, descriptorCount, stageFlags;
};
#include "terrain_bindings.inc"

TEST_CASE("terrain layout fits the pool and adds scan samplers only when enabled") {
    for (bool cache : {false, true}) for (bool cliffs : {false, true}) {
        VkDescriptorSetLayoutBinding b[maxTerrainBindings]{};
        uint32_t count = 0, samplers = 0;
        terrain_set_bindings(b, cache, cliffs, count);
        REQUIRE(count == 26u + 3u * cache + 2u * cliffs);
        bool seen[33]{};
        for (unsigned i = 0; i < count; ++i) {
            const unsigned slot = b[i].binding;
            REQUIRE(slot < 33);
            CHECK_FALSE(seen[slot]);
            seen[slot] = true;
            CHECK(b[i].descriptorCount == 1);
            if (b[i].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) ++samplers;
        }
        CHECK(samplers == 17u + 2u * cache + 2u * cliffs);
        CHECK(seen[9]);
        CHECK(seen[30]);
        for (unsigned k : {27u, 28u, 29u}) CHECK(seen[k] == cache);
        for (unsigned k : {31u, 32u}) CHECK(seen[k] == cliffs);
    }
}
}

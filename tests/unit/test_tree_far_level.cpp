#include "RenderCore/PropLodState.h"
#include "doctest.h"
#include <array>
#include <memory>
#include <string>

// TreeAppearanceType::registerRenderShapes is compiled verbatim from mclib/bdactor_type.cpp (see CMakeLists); a shape is only its triangle count here.
namespace tree_far_level {
constexpr int SHAPE_NODE = 1, MAX_LODS = 3, MAX_TREE_RENDER_LODS = 5;
struct TG_TypeShape { long tris; long GetNumTypeTriangles() const { return tris; } int GetNodeType() const { return SHAPE_NODE; } };
struct TG_TypeMultiShape { TG_TypeShape leaf; long GetNumShapes() const { return 1; } TG_TypeShape* GetTypeNode(long) { return &leaf; } };
struct ModelOverrideRecord {};
std::string lodModelName(const ModelOverrideRecord*) { return {}; }
struct GpuStaticPropBatcher {
    std::vector<long> shapes, group;
    std::vector<bool> overrideTree;   // one per registerLodGroup call
    static GpuStaticPropBatcher& instance() { static GpuStaticPropBatcher b; return b; }
    void registerMultiShape(TG_TypeMultiShape* s, bool, const ModelOverrideRecord*, bool) { if (s) shapes.push_back(s->leaf.tris); }
    void registerLodGroup(std::span<TG_TypeMultiShape* const> s, std::span<const float>, bool, std::string, bool ovr = false) {
        for (auto* one : s) if (one) group.push_back(one->leaf.tris);
        overrideTree.push_back(ovr);
    }
};
struct TreeAppearanceType {
    struct Chain { std::array<std::unique_ptr<TG_TypeMultiShape>, 4> shapes; std::array<const ModelOverrideRecord*, 4> materials{}; };
    std::vector<Chain> treeMakerChains;
    std::unique_ptr<TG_TypeMultiShape> treeRenderShape[5], treeDmgShape, treeDmgRenderShape;
    float renderLodDistance[5] = {0, 400, 800, 1200, 0};
    long treeRenderShapeLodCount = 0;
    const ModelOverrideRecord* propMaterialSource = nullptr;
    const ModelOverrideRecord* lodMaterial(long) const { return nullptr; }
    TG_TypeMultiShape* getTreeRenderShape(long lod) { return treeRenderShape[lod].get(); }
    TG_TypeMultiShape* getTreeDamageRenderShape() { return nullptr; }
    void registerRenderShapes();
};
#include "tree_register_shapes.inc"
std::vector<long> drawn(std::array<long, 4> tris, bool modRecord = false) {
    TreeAppearanceType t;
    if (!modRecord) t.treeMakerChains.emplace_back();
    for (int k = 0; k < 4; ++k) (modRecord ? t.treeRenderShape[k] : t.treeMakerChains[0].shapes[k]) = std::make_unique<TG_TypeMultiShape>(TG_TypeMultiShape{{tris[k]}});
    if (modRecord) t.treeRenderShapeLodCount = 4;
    auto& b = GpuStaticPropBatcher::instance(); b = {};
    t.registerRenderShapes();
    CHECK(b.shapes == b.group);   // a level that is never drawn is not uploaded either
    // Only a mod's own chain (model override) takes the override-tree LOD floor; a tree-maker chain keeps its thresholds.
    CHECK(b.overrideTree == std::vector<bool>{modRecord});
    return b.group;
}
}
TEST_CASE("tree_far_level: a remastered tree never draws the bare X; a far level with more cards, and a mod's own chain, stay as authored") {
    using V = std::vector<long>;
    CHECK(tree_far_level::drawn({10000, 3000, 900, 4}) == V{10000, 3000, 900});
    CHECK(tree_far_level::drawn({10000, 3000, 900, 14}) == V{10000, 3000, 900, 14});
    CHECK(tree_far_level::drawn({10000, 3000, 900, 4}, true) == V{10000, 3000, 900, 4});
}

// tests/unit/test_rig_plan.cpp
// PRECOOK-03 slice 3a: RigPlan tables (mclib/rig_plan.h) equal production mc2skel::BuildPlan, field by field, for a
// synthetic aiScene run through extractRig -> writeRig -> readRig. Tables only; evaluators are slice 3b.
// The fixture is private to this file (test_skin_rig.cpp's SkinScene is private to that file too).
#include "doctest.h"
#include "mech_skel_import.h"
#include "rig_plan.h"
#include "skin_rig.h"

#include <assimp/anim.h>
#include <assimp/scene.h>

#include <cstring>

using namespace mc2::skin;

namespace {

aiNode* addNode(aiNode* parent, const char* name, const aiMatrix4x4& m) {
    auto* n = new aiNode(name);
    n->mTransformation = m;
    n->mParent = parent;
    return n;
}

void setChildren(aiNode* n, std::initializer_list<aiNode*> kids) {
    n->mNumChildren = static_cast<unsigned>(kids.size());
    n->mChildren = new aiNode*[kids.size()];
    unsigned i = 0;
    for (aiNode* k : kids) n->mChildren[i++] = k;
}

aiNodeAnim* makeChannel(const char* node, float x) {
    auto* c = new aiNodeAnim;
    c->mNodeName = node;
    c->mNumPositionKeys = 1;
    c->mPositionKeys = new aiVectorKey[1];
    c->mPositionKeys[0] = aiVectorKey(0, aiVector3D(x, 0, 0));
    return c;
}

aiAnimation* makeAnim(const char* name, std::initializer_list<aiNodeAnim*> chans) {
    auto* a = new aiAnimation;
    a->mName = name;
    a->mDuration = 10;
    a->mTicksPerSecond = 30;
    a->mNumChannels = static_cast<unsigned>(chans.size());
    a->mChannels = new aiNodeAnim*[chans.size()];
    unsigned i = 0;
    for (aiNodeAnim* c : chans) a->mChannels[i++] = c;
    return a;
}

// root(identity)
//   hips (rot+scale+offset)  -> spine#1 -> arm ;  hips -> leg
//   spine#2 (same name as spine#1, offset 0.75,0,-0.5)
// Clips: walk{hips, arm, spine, hips(dup)}, run{leg, spine, spine(dup)}, walk(dup clip name, one channel).
struct PlanScene {
    aiScene scene;
    PlanScene() {
        const aiMatrix4x4 hips = aiMatrix4x4(aiVector3D(1.0f, 2.0f, 1.0f), aiQuaternion(aiVector3D(0, 1, 0), 0.5f), aiVector3D(0.5f, 1.0f, 0.25f));
        const aiMatrix4x4 spine1 = aiMatrix4x4(aiVector3D(1, 1, 1), aiQuaternion(aiVector3D(1, 0, 0), 0.3f), aiVector3D(0, 0.5f, 0));
        const aiMatrix4x4 arm = aiMatrix4x4(aiVector3D(1, 1, 1), aiQuaternion(aiVector3D(0, 0, 1), 0.7f), aiVector3D(0.4f, 0.2f, 0.1f));
        const aiMatrix4x4 leg = aiMatrix4x4(aiVector3D(1, 1, 1), aiQuaternion(), aiVector3D(-0.2f, -0.6f, 0));
        const aiMatrix4x4 spine2 = aiMatrix4x4(aiVector3D(1, 1, 1), aiQuaternion(aiVector3D(0, 1, 0), 0.2f), aiVector3D(0.75f, 0, -0.5f));
        aiNode* root = new aiNode("root");
        aiNode* h = addNode(root, "hips", hips);
        aiNode* s1 = addNode(h, "spine", spine1);
        aiNode* a = addNode(s1, "arm", arm);
        aiNode* l = addNode(h, "leg", leg);
        aiNode* s2 = addNode(root, "spine", spine2);
        setChildren(s1, {a});
        setChildren(h, {s1, l});
        setChildren(root, {h, s2});
        scene.mRootNode = root;
        scene.mNumAnimations = 3;
        scene.mAnimations = new aiAnimation*[3];
        scene.mAnimations[0] = makeAnim("walk", {makeChannel("hips", 1), makeChannel("arm", 2), makeChannel("spine", 3), makeChannel("hips", 4)});
        scene.mAnimations[1] = makeAnim("run", {makeChannel("leg", 5), makeChannel("spine", 6), makeChannel("spine", 7)});
        scene.mAnimations[2] = makeAnim("walk", {makeChannel("leg", 8)});
    }
};

void compareToProduction(const PlanScene& fx, const std::vector<std::string>& bones) {
    // The oracle plan borrows fx.scene and fx outlives it.
    const auto prod = mc2skel::BuildPlan(&fx.scene, bones);
    const mc2skel::SkelPlanDesc want = mc2skel::DescribePlan(*prod);

    const auto blob = writeRig(extractRig(fx.scene));
    REQUIRE(blob.has_value());
    auto back = readRig(*blob);
    REQUIRE(back.has_value());
    const auto plan = BuildRigPlan(std::make_shared<const Rig>(std::move(*back)), bones);
    REQUIRE(plan);

    REQUIRE(plan->parent.size() == want.nodes.size());
    for (size_t i = 0; i < want.nodes.size(); ++i) {
        const auto& n = want.nodes[i];
        CHECK(plan->rig->nodes[i].name == n.name);
        CHECK(plan->parent[i] == n.parent);
        CHECK(plan->rest[i] == n.rest);
        const NodeDefault& d = plan->nodeDefaults[i];
        CHECK(std::memcmp(d.scl, n.scl, sizeof d.scl) == 0);
        CHECK(std::memcmp(d.rot, n.rot, sizeof d.rot) == 0);
        CHECK(std::memcmp(d.pos, n.pos, sizeof d.pos) == 0);
    }
    CHECK(plan->boneNode == want.boneNode);
    CHECK(plan->chanByNode == want.chanByNode);   // exact channel indices, [clip][node]
    for (const auto& [name, idx] : want.animByName) {
        const auto got = plan->findClip(name);
        REQUIRE(got.has_value());
        CHECK(static_cast<int>(*got) == idx);
    }
    CHECK_FALSE(plan->findClip("missing").has_value());
    CHECK(plan->anchorX == want.anchorX);
    CHECK(plan->anchorZ == want.anchorZ);
}

}  // namespace

TEST_CASE("rig plan: tables equal production BuildPlan, reordered subset with a missing bone")
{
    PlanScene fx;
    compareToProduction(fx, {"leg", "arm", "ghost", "spine", "hips"});   // ghost has no node -> -1
}

TEST_CASE("rig plan: parity with the skeleton root at a different bone")
{
    PlanScene fx;
    compareToProduction(fx, {"hips", "arm", "leg"});        // hips roots the skeleton
    compareToProduction(fx, {"arm"});                        // arm is its own root
    compareToProduction(fx, {});                             // no bones, no anchor
}

TEST_CASE("rig plan: same-name resolution picks the last node and the last channel")
{
    PlanScene fx;
    const std::vector<std::string> bones = {"spine", "hips", "ghost"};
    const auto blob = writeRig(extractRig(fx.scene));
    REQUIRE(blob.has_value());
    auto back = readRig(*blob);
    REQUIRE(back.has_value());
    const auto plan = BuildRigPlan(std::make_shared<const Rig>(std::move(*back)), bones);
    REQUIRE(plan);
    CHECK(plan->boneNode == std::vector<int>{5, 1, -1});                      // spine#2 owns the bone
    CHECK(plan->chanByNode[0] == std::vector<int>{-1, 3, 2, 1, -1, 2});       // hips ch3, spine ch2 (both spine nodes), arm ch1
    CHECK(plan->chanByNode[1] == std::vector<int>{-1, -1, 2, -1, 0, 2});      // spine second duplicate (ch2) wins
    CHECK(plan->chanByNode[2] == std::vector<int>{-1, -1, -1, -1, 0, -1});
    CHECK(plan->findClip("walk") == std::optional<size_t>(0));                 // first clip name wins
    CHECK(plan->anchorX != 0.0f);
    CHECK(plan->anchorZ != 0.0f);
}

TEST_CASE("rig plan: plan outlives the source scene and the Rig handle")
{
    std::shared_ptr<const RigPlan> plan;
    {
        PlanScene fx;
        auto rig = std::make_shared<const Rig>(extractRig(fx.scene));
        plan = BuildRigPlan(rig, {"hips"});
    }
    REQUIRE(plan);
    CHECK(plan->rig->nodes.size() == 6);
    CHECK(plan->boneNode == std::vector<int>{1});
    CHECK_FALSE(BuildRigPlan(nullptr, {}));
}

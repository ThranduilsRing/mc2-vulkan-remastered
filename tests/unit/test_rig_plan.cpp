// tests/unit/test_rig_plan.cpp
// PRECOOK-03 slice 3a: RigPlan tables (mclib/rig_plan.h) equal production mc2skel::BuildPlan, field by field, for a
// synthetic aiScene run through extractRig -> writeRig -> readRig. Tables only; evaluators are slice 3b.
// The fixture is private to this file (test_skin_rig.cpp's SkinScene is private to that file too).
#include "doctest.h"
#include "mech_skel_import.h"
#include "rig_plan.h"
#include "rig_blob_cache.h"
#include "gameos/cook_cache.h"
#include "skin_rig.h"

#include <assimp/anim.h>
#include <assimp/scene.h>

#include <chrono>
#include <cstring>
#include <random>
#include <filesystem>
#include <fstream>
#include <memory>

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

TEST_CASE("rig plan: ambiguous carrier and torso names follow the scene's ordering") {
    PlanScene fixture;
    auto* root = fixture.scene.mRootNode;
    root->mChildren[0]->mChildren[0]->mName = "j_Spine2";
    root->mChildren[1]->mName = "j_Spine2";
    const std::vector<std::string> bones{"leg", "arm", "j_Spine2", "hips"};
    const auto scene = mc2skel::BuildPlan(&fixture.scene, bones);
    const auto rig = BuildRigPlan(std::make_shared<const Rig>(extractRig(fixture.scene)), bones);
    REQUIRE(rig);
    for (const char* name : {"hips", "j_Spine2", "arm", "ghost"}) {
        CAPTURE(name);
        const auto expected = mc2skel::carryingBones(*scene, name);
        const auto actual = carryingBones(*rig, name);
        CHECK(actual.bone == expected.bone);
        CHECK(actual.below == expected.below);
    }
    CHECK(rig->boneNode[2] == 5);
    const auto torso = ResolveTorsoTwist(*rig);
    const auto expected = mc2skel::ResolveTorsoTwist(*scene);
    CHECK(torso.node == 2);
    CHECK(torso.node == expected.node);
    for (size_t i = 0; i < torso.axis.size(); ++i)
        CHECK(torso.axis[i] == doctest::Approx(expected.axis[i]).epsilon(1e-5));
}

// ---- slice 3b: REST and single-CLIP evaluators equal production on the same scene, bit for bit ----
namespace {

aiQuaternion quatAbout(float x, float y, float z, float a) { return aiQuaternion(aiVector3D(x, y, z), a); }

aiNodeAnim* chan(const char* node) {
    auto* c = new aiNodeAnim;
    c->mNodeName = node;
    return c;
}
void posKeys(aiNodeAnim* c, std::initializer_list<aiVectorKey> k) {
    c->mNumPositionKeys = static_cast<unsigned>(k.size());
    c->mPositionKeys = new aiVectorKey[k.size()];
    unsigned i = 0;
    for (const auto& v : k) c->mPositionKeys[i++] = v;
}
void rotKeys(aiNodeAnim* c, std::initializer_list<aiQuatKey> k) {
    c->mNumRotationKeys = static_cast<unsigned>(k.size());
    c->mRotationKeys = new aiQuatKey[k.size()];
    unsigned i = 0;
    for (const auto& v : k) c->mRotationKeys[i++] = v;
}
aiVectorKey vk(double t, float x, float y, float z, aiAnimInterpolation m) { aiVectorKey k(t, aiVector3D(x, y, z)); k.mInterpolation = m; return k; }
aiQuatKey qk(double t, const aiQuaternion& q, aiAnimInterpolation m) { aiQuatKey k(t, q); k.mInterpolation = m; return k; }

// PlanScene's tree with discriminating clips (every position key is nondefault so rotation-only is observable).
struct EvalScene {
    PlanScene base;
    aiScene& scene = base.scene;
    EvalScene() {
        for (unsigned i = 0; i < scene.mNumAnimations; ++i) delete scene.mAnimations[i];
        delete[] scene.mAnimations;
        scene.mNumAnimations = 5;
        scene.mAnimations = new aiAnimation*[5];
        constexpr aiAnimInterpolation L = aiAnimInterpolation_Linear, S = aiAnimInterpolation_Spherical_Linear, T = aiAnimInterpolation_Step,
                   C = aiAnimInterpolation_Cubic_Spline;
        // lin: linear/step/slerp rotation tracks, a position-only channel, a duplicate hips (LAST wins).
        auto* hipsA = chan("hips");
        rotKeys(hipsA, {qk(0, quatAbout(0, 1, 0, 0.1f), L), qk(10, quatAbout(0, 1, 0, 0.2f), L)});
        auto* hips = chan("hips");
        posKeys(hips, {vk(0, 3, 4, 5, L), vk(10, 6, 7, 8, L)});
        rotKeys(hips, {qk(0, quatAbout(0, 1, 0, 0.1f), L), qk(4, quatAbout(1, 0, 0, 0.9f), L), qk(10, quatAbout(0, 0, 1, -0.8f), L)});
        auto* arm = chan("arm");
        posKeys(arm, {vk(0, 9, 9, 9, L)});
        rotKeys(arm, {qk(0, quatAbout(0, 0, 1, 0.2f), S), qk(6, quatAbout(0, 1, 0, 1.4f), S), qk(10, quatAbout(1, 0, 0, -0.6f), S)});
        auto* spine = chan("spine");   // step: holds the earlier key until the next one starts
        rotKeys(spine, {qk(0, quatAbout(1, 0, 0, 0.1f), T), qk(5, quatAbout(1, 0, 0, 1.1f), T), qk(10, quatAbout(0, 1, 0, 0.4f), T)});
        auto* leg = chan("leg");       // position keys only: default rotation is kept
        posKeys(leg, {vk(0, -4, 1, 1, L), vk(10, 5, 5, 5, L)});
        scene.mAnimations[0] = makeAnim("lin", {hipsA, hips, arm, spine, leg});
        // cub: cubic triplets [in-tangent, value, out-tangent] with nonzero tangents, three logical keys.
        auto* hipsC = chan("hips");
        posKeys(hipsC, {vk(0, 0, 0, 0, C), vk(0, 1, 2, 3, C), vk(0, 4, 5, 6, C), vk(5, 1, 1, 1, C), vk(5, 2, 3, 4, C), vk(5, -1, 2, 1, C),
                        vk(10, 0.5f, 0.5f, 0.5f, C), vk(10, 7, 8, 9, C), vk(10, 1, 1, 1, C)});
        rotKeys(hipsC, {qk(0, aiQuaternion(0.1f, 0.2f, -0.1f, 0.3f), C), qk(0, quatAbout(0, 1, 0, 0.3f), C), qk(0, aiQuaternion(0.5f, 0.1f, 0.4f, 0.2f), C),
                        qk(6, aiQuaternion(0.2f, -0.3f, 0.1f, 0.2f), C), qk(6, quatAbout(1, 0, 0, 1.2f), C), qk(6, aiQuaternion(-0.4f, 0.3f, 0.2f, 0.6f), C),
                        qk(10, aiQuaternion(0.3f, 0.1f, 0.2f, -0.2f), C), qk(10, quatAbout(0, 0, 1, -0.7f), C), qk(10, aiQuaternion(0.1f, 0.1f, 0.1f, 0.1f), C)});
        auto* armC = chan("arm");
        rotKeys(armC, {qk(0, aiQuaternion(0.1f, 0.1f, 0.1f, 0.1f), C), qk(0, quatAbout(0, 0, 1, 0.4f), C), qk(0, aiQuaternion(0.3f, 0.2f, 0.1f, 0.5f), C),
                       qk(10, aiQuaternion(0.2f, 0.4f, -0.3f, 0.1f), C), qk(10, quatAbout(0, 1, 0, 0.9f), C), qk(10, aiQuaternion(0.1f, 0.1f, 0.1f, 0.1f), C)});
        scene.mAnimations[1] = makeAnim("cub", {hipsC, armC});
        // tps0: ticksPerSecond 0 -> 1000, duration 500 ticks.
        auto* spine0 = chan("spine");
        rotKeys(spine0, {qk(0, quatAbout(0, 0, 1, 0.1f), L), qk(250, quatAbout(0, 0, 1, 0.9f), L), qk(500, quatAbout(1, 0, 0, 0.5f), L)});
        scene.mAnimations[2] = makeAnim("tps0", {spine0});
        scene.mAnimations[2]->mTicksPerSecond = 0;
        scene.mAnimations[2]->mDuration = 500;
        // dup (same name as "lin", LATER): production picks the FIRST, and so must the rig.
        auto* hipsD = chan("hips");
        rotKeys(hipsD, {qk(0, quatAbout(1, 1, 0, 2.0f), L), qk(10, quatAbout(1, 1, 0, -2.0f), L)});
        scene.mAnimations[3] = makeAnim("lin", {hipsD});
        // slow: 60 tps, duration 60 (end frame 30).
        auto* armS = chan("arm");
        rotKeys(armS, {qk(0, quatAbout(0, 1, 0, 0.0f), S), qk(60, quatAbout(0, 1, 0, 2.5f), S)});
        scene.mAnimations[4] = makeAnim("slow", {armS});
        scene.mAnimations[4]->mTicksPerSecond = 60;
        scene.mAnimations[4]->mDuration = 60;
    }
};

std::shared_ptr<const RigPlan> planFor(const aiScene& scene, const std::vector<std::string>& bones) {
    const auto blob = writeRig(extractRig(scene));
    REQUIRE(blob.has_value());
    auto back = readRig(*blob);
    REQUIRE(back.has_value());
    return BuildRigPlan(std::make_shared<const Rig>(std::move(*back)), bones);
}

bool sameBones(const std::vector<mc2skel::GpuBone>& a, const std::vector<mc2skel::GpuBone>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(mc2skel::GpuBone)) == 0);
}

const std::vector<std::string> kBones = {"leg", "arm", "ghost", "spine", "hips"};   // ghost has no node -> identity

}  // namespace

TEST_CASE("rig eval: rest pose equals production EvaluateRestGpuBones (bit-equal)")
{
    EvalScene fx;
    for (const auto& bones : {kBones, std::vector<std::string>{"hips", "arm", "leg"}, std::vector<std::string>{"arm"}, std::vector<std::string>{}}) {
        const auto plan = planFor(fx.scene, bones);
        REQUIRE(plan);
        const auto prod = mc2skel::BuildPlan(&fx.scene, bones);
        std::vector<mc2skel::GpuBone> want, got;
        mc2skel::EvaluateRestGpuBones(*prod, want);
        EvaluateRigRestGpuBones(*plan, got);
        CHECK(want.size() == bones.size());
        CHECK(sameBones(want, got));
    }
}

TEST_CASE("rig eval: every clip x the frame grid equals production, incl. outTimeTicks/outDurTicks")
{
    EvalScene fx;
    const auto plan = planFor(fx.scene, kBones);
    REQUIRE(plan);
    const auto prod = mc2skel::BuildPlan(&fx.scene, kBones);
    std::vector<mc2skel::GpuBone> rest;
    mc2skel::EvaluateRestGpuBones(*prod, rest);
    int distinct = 0;
    for (const char* clip : {"lin", "cub", "tps0", "slow"}) {
        const auto idx = plan->findClip(clip);
        REQUIRE(idx.has_value());
        const ClipRec& c = plan->rig->clips[*idx];
        const double tps = c.ticksPerSecond != 0.0 ? c.ticksPerSecond : 1000.0;
        const float end = static_cast<float>(c.duration * 30.0 / tps);   // frame index of the clip end
        const std::vector<float> frames = {0.0f, 1.0f, 2.5f, end * 0.5f, end - 1.0f, end * 0.3f, end, end + 7.0f, end * 3.0f, -3.0f};
        for (const float f : frames) {
            INFO("clip " << clip << " frame " << f);
            std::vector<mc2skel::GpuBone> want, got;
            double wantT = -1, wantD = -1, gotT = -2, gotD = -2;
            REQUIRE(mc2skel::EvaluateClipGpuBones(*prod, clip, f, want, &wantT, &wantD));
            REQUIRE(EvaluateRigClipGpuBones(*plan, clip, f, got, &gotT, &gotD));
            CHECK(sameBones(want, got));
            CHECK(wantT == gotT);
            CHECK(wantD == gotD);
            if (!sameBones(want, rest)) ++distinct;
        }
    }
    CHECK(distinct >= 30);   // the fixture really animates (guards a vacuous all-rest pass)
}

TEST_CASE("rig eval: rotation-only keeps default translation; the first clip of a duplicate name is used")
{
    EvalScene fx;
    const auto plan = planFor(fx.scene, kBones);
    REQUIRE(plan);
    std::vector<mc2skel::GpuBone> a, b, rest;
    REQUIRE(EvaluateRigClipGpuBones(*plan, "lin", 0.0f, a));
    REQUIRE(EvaluateRigClipGpuBones(*plan, "lin", 12.0f, b));
    EvaluateRigRestGpuBones(*plan, rest);
    CHECK_FALSE(sameBones(a, b));                       // frame moves the pose
    // hips (bone 4) is the skeleton root's child chain top: its translation is the rest translation, whatever the
    // position keys (3,4,5 .. 6,7,8) say.
    CHECK(a[4].m[3] == rest[4].m[3]);
    CHECK(a[4].m[7] == rest[4].m[7]);
    CHECK(a[4].m[11] == rest[4].m[11]);
    CHECK(a[1].m[0] != rest[1].m[0]);                   // arm of the FIRST "lin" clip is animated (the dup clip has no arm channel)
}

TEST_CASE("rig eval: missing clip returns false and leaves out untouched; missing bone is identity")
{
    EvalScene fx;
    const auto plan = planFor(fx.scene, kBones);
    REQUIRE(plan);
    std::vector<mc2skel::GpuBone> out(2, mc2skel::GpuBone{});
    out[0].m[0] = 42.0f;
    double t = -5, d = -5;
    CHECK_FALSE(EvaluateRigClipGpuBones(*plan, "nope", 3.0f, out, &t, &d));
    CHECK(out.size() == 2);
    CHECK(out[0].m[0] == 42.0f);
    CHECK(t == -5);
    CHECK(d == -5);
    const auto prod = mc2skel::BuildPlan(&fx.scene, kBones);
    std::vector<mc2skel::GpuBone> want;
    CHECK_FALSE(mc2skel::EvaluateClipGpuBones(*prod, "nope", 3.0f, want));
    std::vector<mc2skel::GpuBone> got;
    REQUIRE(EvaluateRigClipGpuBones(*plan, "lin", 3.0f, got));
    REQUIRE(got.size() == kBones.size());
    for (int i = 0; i < 16; ++i) CHECK(got[2].m[i] == ((i % 5) == 0 ? 1.0f : 0.0f));   // ghost
}

TEST_CASE("rig blend: cross-fade equals production EvaluateClipBlendGpuBones (bit-equal)")
{
    EvalScene fx;
    const auto plan = planFor(fx.scene, kBones);
    REQUIRE(plan);
    const auto prod = mc2skel::BuildPlan(&fx.scene, kBones);
    const float weights[] = {0.0f, 1e-6f, 0.25f, 0.5f, 1.0f - 1e-6f, 1.0f, -0.5f, 2.0f};
    const float framesA[] = {0.0f, 1.0f, 2.5f, 4.0f, 9.0f}, framesB[] = {7.0f, 0.0f, 3.3f, 10.0f, 1.5f};
    const std::pair<const char*, const char*> pairs[] = {{"lin", "cub"}, {"cub", "tps0"}, {"slow", "lin"}, {"lin", "lin"}, {"tps0", "slow"}};
    int cases = 0, mixed = 0;
    for (const auto& [a, b] : pairs)
        for (const float w : weights)
            for (int f = 0; f < 5; ++f) {
                INFO("pair " << a << "->" << b << " w " << w << " frame " << f);
                std::vector<mc2skel::GpuBone> want, got, endA;
                REQUIRE(mc2skel::EvaluateClipBlendGpuBones(*prod, a, framesA[f], b, framesB[f], w, want));
                REQUIRE(EvaluateRigClipBlendGpuBones(*plan, a, framesA[f], b, framesB[f], w, got));
                CHECK(sameBones(want, got));
                ++cases;
                if (w > 0.0f && w < 1.0f && std::string_view(a) != b) {
                    REQUIRE(EvaluateRigClipGpuBones(*plan, a, framesA[f], endA));
                    if (!sameBones(endA, got)) ++mixed;
                }
            }
    CHECK(cases == 200);
    CHECK(mixed >= 60);   // the blend really moves between the clips (guards a vacuous endpoint-only pass)
}

TEST_CASE("rig blend: endpoints are exactly the single clip; unknown clips")
{
    EvalScene fx;
    const auto plan = planFor(fx.scene, kBones);
    REQUIRE(plan);
    const auto prod = mc2skel::BuildPlan(&fx.scene, kBones);
    std::vector<mc2skel::GpuBone> a, b, r;
    REQUIRE(EvaluateRigClipGpuBones(*plan, "lin", 3.0f, a));
    REQUIRE(EvaluateRigClipGpuBones(*plan, "cub", 4.0f, b));
    REQUIRE(EvaluateRigClipBlendGpuBones(*plan, "lin", 3.0f, "cub", 4.0f, 0.0f, r));
    CHECK(sameBones(a, r));
    REQUIRE(EvaluateRigClipBlendGpuBones(*plan, "lin", 3.0f, "cub", 4.0f, 1.0f, r));
    CHECK(sameBones(b, r));
    for (const float w : {0.0f, 0.5f, 1.0f})
        for (const auto& [ca, cb] : {std::pair<const char*, const char*>{"nope", "cub"}, {"lin", "nope"}, {"nope", "nope"}}) {
            INFO("w " << w << " " << ca << " " << cb);
            std::vector<mc2skel::GpuBone> want(2, mc2skel::GpuBone{}), got(2, mc2skel::GpuBone{});
            want[0].m[0] = got[0].m[0] = 42.0f;
            const bool pw = mc2skel::EvaluateClipBlendGpuBones(*prod, ca, 1.0f, cb, 1.0f, w, want);
            const bool pg = EvaluateRigClipBlendGpuBones(*plan, ca, 1.0f, cb, 1.0f, w, got);
            CHECK(pw == pg);
            if (!pg) { CHECK(got.size() == 2); CHECK(got[0].m[0] == 42.0f); }
        }
}

// PRECOOK-03 S5a: the cache round trip the importer runs (mc2::skin::loadRig / rigCacheKey).
namespace {
uint64_t uniqueRunId() {
    static const uint64_t id = (uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) << 16)
                               ^ uint64_t(std::random_device{}());
    return id;
}
struct CacheDir {
    std::filesystem::path path;
    explicit CacheDir(const char* tag) : path(std::filesystem::temp_directory_path() / (std::string("mc2_rigcache_") + tag + "_" + std::to_string(uniqueRunId()))) {
        std::filesystem::remove_all(path);
    }
    ~CacheDir() { std::filesystem::remove_all(path); }
    std::string dir() const { return path.string(); }
};
RigKeyInputs baseKey() {
    return {5, 4, 3, 0x1234u, {{"mech.glb", 111u}, {"mech.bin", 222u}}};
}
}  // namespace

TEST_CASE("rig cache: every key input invalidates on its own, dependency order does not") {
    const uint64_t base = rigCacheKey(baseKey());
    auto k = baseKey(); k.assimpMajor++;                    CHECK(rigCacheKey(k) != base);
    k = baseKey(); k.assimpMinor++;                         CHECK(rigCacheKey(k) != base);
    k = baseKey(); k.assimpRevision++;                      CHECK(rigCacheKey(k) != base);
    k = baseKey(); k.postProcessFlags ^= 1u;                CHECK(rigCacheKey(k) != base);
    k = baseKey(); k.dependencies[0].second++;              CHECK(rigCacheKey(k) != base);   // the GLB bytes changed
    k = baseKey(); k.dependencies[1].second++;              CHECK(rigCacheKey(k) != base);   // an external buffer changed
    k = baseKey(); k.dependencies[1].first = "other.bin";   CHECK(rigCacheKey(k) != base);
    k = baseKey(); k.dependencies.push_back({"extra.png", 1}); CHECK(rigCacheKey(k) != base);
    k = baseKey(); std::swap(k.dependencies[0], k.dependencies[1]); CHECK(rigCacheKey(k) == base);
}

TEST_CASE("rig cache: miss extracts and writes, a valid hit never extracts and supplies the decoded rig") {
    CacheDir cd("hit");
    PlanScene fx;
    int extracts = 0;
    const auto extract = [&] { ++extracts; return extractRig(fx.scene); };
    const uint64_t key = rigCacheKey(baseKey());

    auto first = loadRig(cd.dir(), key, 1, extract);
    CHECK_FALSE(first.hit);
    CHECK(first.wrote);
    CHECK_FALSE(first.fromBlob);
    CHECK(extracts == 1);

    auto second = loadRig(cd.dir(), key, 1, extract);
    CHECK(second.hit);
    CHECK(second.fromBlob);
    CHECK(extracts == 1);                                  // extraction stayed unused
    CHECK(rigEqual(second.rig, extractRig(fx.scene)));     // the decoded rig is complete (nodes, hierarchy, clips, channels)
}

TEST_CASE("rig cache: a stale key misses and extracts") {
    CacheDir cd("stale");
    PlanScene fx;
    int extracts = 0;
    const auto extract = [&] { ++extracts; return extractRig(fx.scene); };
    loadRig(cd.dir(), rigCacheKey(baseKey()), 1, extract);
    auto changed = baseKey(); changed.dependencies[0].second++;     // the GLB hash changed
    auto r = loadRig(cd.dir(), rigCacheKey(changed), 1, extract);
    CHECK_FALSE(r.hit);
    CHECK(r.wrote);
    CHECK(extracts == 2);
}

TEST_CASE("rig cache: a truncated or corrupt blob falls back to extraction and is rewritten") {
    CacheDir cd("trunc");
    PlanScene fx;
    int extracts = 0;
    const auto extract = [&] { ++extracts; return extractRig(fx.scene); };
    const uint64_t key = rigCacheKey(baseKey());
    loadRig(cd.dir(), key, 1, extract);
    REQUIRE(extracts == 1);

    // Find the entry file and cut it in half.
    std::filesystem::path entry;
    for (const auto& f : std::filesystem::directory_iterator(cd.path)) entry = f.path();
    REQUIRE_FALSE(entry.empty());
    const auto size = std::filesystem::file_size(entry);
    std::filesystem::resize_file(entry, size / 2);

    auto r = loadRig(cd.dir(), key, 1, extract);
    CHECK_FALSE(r.hit);
    CHECK_FALSE(r.fromBlob);
    CHECK(extracts == 2);
    CHECK(rigEqual(r.rig, extractRig(fx.scene)));
    CHECK(loadRig(cd.dir(), key, 1, extract).hit);          // rewritten whole
    CHECK(extracts == 2);
}

TEST_CASE("rig cache: verify mode compares the complete rig and reports a mismatch") {
    CacheDir cd("verify");
    PlanScene fx;
    const auto extract = [&] { return extractRig(fx.scene); };
    const uint64_t key = rigCacheKey(baseKey());
    CHECK_FALSE(loadRig(cd.dir(), key, 2, extract).hit);    // run 1 writes
    auto ok = loadRig(cd.dir(), key, 2, extract);           // run 2 hits and matches
    CHECK(ok.hit);
    CHECK(ok.equal);
    CHECK_FALSE(ok.fromBlob);                               // verify mode installs the extracted rig

    // A blob that differs in one node transform (a rest matrix) is a mismatch, not a silent pass.
    Rig tampered = extractRig(fx.scene);
    tampered.nodes[1].rest16[12] += 1.0f;
    CHECK_FALSE(rigEqual(tampered, extractRig(fx.scene)));
    const auto bytes = writeRig(tampered);
    REQUIRE(bytes.has_value());
    REQUIRE(mc2cache::writeEntry(cd.dir(), mc2cache::CacheKind{"rig-", ".psk", 256, 1ull << 30}, key, *bytes));
    auto bad = loadRig(cd.dir(), key, 2, extract);
    CHECK(bad.hit);
    CHECK_FALSE(bad.equal);
}

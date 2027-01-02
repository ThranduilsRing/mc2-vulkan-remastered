// tests/unit/test_mech_clip_state.cpp
//
// BT2018-FIRST-CLASS P9: the imported-mech clip state machine (mclib/mech_clip_state.h).
// Pure: gesture ids + measured speed in, clip choice out. Locks the semantics the 1C
// selector got wrong (get-up played the knockdown, hits/falls looped, limps walked, the
// whole jump was the airborne idle) and the stride-rate rule that removes foot sliding.
#include "doctest.h"
#include "mech_clip_state.h"
#include "mech_grounding.h"
#include "mech_contact_passes.h"
#include <chrono>
#include <algorithm>
#include "foot_grounding.h"
#include "mech_model_delta.h"
#include "unit_anim_state.h"
#include "mech_skel_import.h"
#include "save_archive.h"
#include <assimp/scene.h>
#include <assimp/Importer.hpp>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <filesystem>
#include <map>
#include "mc2fmt.h"
#include "mech_import_scale.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <regex>
#include <sstream>
#include <optional>
#include "mech_anim_runtime.h"
#include "mech_anim_preview.h"
#include "skin_rig.h"
#include "rig_plan.h"
#include "pose_carry.h"
#include <cstring>
#include <memory>

namespace imported_runtime_test {
// Only engine registration/presentation storage is replaced; selection, clocks,
// distance matching and skeleton evaluation below are the production source.
struct ActorAnimState : mc2::sim::ImportedAnimState {
    mc2clip::DrawClock visual;
    unsigned tick = 0, cut = 0;
    float cutAge = 0, cutFade = 0;
    struct Hold {
        std::vector<mc2skel::GpuBone> shown, from;
        std::optional<float> lift, liftFrom;
        unsigned tick = 0, cut = 0;
        float in = 1;
    } hold;
    mc2clip::DrawKey drawKey;
    std::vector<float> modelDelta;
    float gpuLift = 0.0f, turnRate = 0.0f, groundSpeed = 0.0f;
    std::array<mc2ground::FootAnchor, 2> anchors{};
    mc2ground::AnchorStep anchorStep;
    bool anchorLocked = false;
    std::array<float, 2> anchorMiss{}, anchorLift{};
    float lockWeight = 1.0f;
    float strideGain = 1.0f, previousGain = 1.0f;
    float tickEndPhase = -1.0f;
    std::vector<mc2skel::GpuBone> lastGlobals;
};
struct ImportedAnimEntry {
    std::map<std::string_view, mc2clip::Cycle> cycles;
    std::map<std::string, float> ownSpeed;
    std::map<std::string, mc2ground::PlantTrack> plants;
    mc2ground::Rig grounding;
    std::shared_ptr<const mc2::skin::Rig> rig;   // PRECOOK-03 S4c-1: the clip table is read from it when set (entryClipDurationSec)
    const aiScene* scene = nullptr;
    std::shared_ptr<const mc2skel::SkelPlan> plan;
    std::shared_ptr<const mc2::skin::RigPlan> rigPlan;
    mc2skel::LocalRotation torsoTwist;
    std::string pinnedClip, showcaseClip, sourcePath;
    std::map<std::string, float> strideSpeed;
    std::map<std::string, mc2clip::DistanceCurve> distanceCurves;
    std::map<std::string, float> clipHold;
    std::vector<aiMatrix4x4> invMWrest;
    float scale = 1;
    std::map<std::string, std::string> groundingRoles;
    std::vector<std::string> names;
    aiMatrix4x4 AS1;
};
namespace mc2_diag { bool tagRequested(const char*) { return false; } }
constexpr bool s_mechSkelTrace = false;
#define MECH_SKEL_TRACE(...) ((void)0)
#ifndef ZoneScopedN
#define ZoneScopedN(name) ((void)0)
#endif
#include "imported_sample.inc"
}

// PRECOOK-03 S4c-1: the importer's entry clip accessors (production text, imported_sample.inc) answer the same from the owned Rig as from
// the scene: same count, names in scene order, and loop lengths equal bit for bit (first same-named clip wins, 0 ticks/s = 1000).
TEST_CASE("clip state: entry clip table from the Rig equals the scene bit for bit (PRECOOK-03 S4c-1)") {
    using namespace imported_runtime_test;
    struct Spec { const char* name; double duration, tps; };
    const Spec specs[] = {{"atlas_moveCoreIdle", 40, 30}, {"zerotps", 1234.5, 0}, {"zerodur", 0, 25}, {"dup", 10, 20}, {"dup", 99, 3},
                          {"", 7, 7}, {"atlas_moveCoreWalkFwd", 1.0 / 3.0, 0.1}};
    aiScene scene;
    scene.mNumAnimations = static_cast<unsigned>(std::size(specs));
    scene.mAnimations = new aiAnimation*[std::size(specs)];
    for (size_t i = 0; i < std::size(specs); ++i) {
        auto* an = new aiAnimation;
        an->mName = specs[i].name; an->mDuration = specs[i].duration; an->mTicksPerSecond = specs[i].tps;
        scene.mAnimations[i] = an;
    }
    ImportedAnimEntry fromScene, fromRig;
    fromScene.scene = fromRig.scene = &scene;
    fromRig.rig = std::make_shared<const mc2::skin::Rig>(mc2::skin::extractRig(scene));
    REQUIRE(entryClipCount(fromRig) == entryClipCount(fromScene));
    for (unsigned i = 0; i < entryClipCount(fromScene); ++i) CHECK(entryClipName(fromRig, i) == entryClipName(fromScene, i));
    for (const char* q : {"atlas_moveCoreIdle", "zerotps", "zerodur", "dup", "", "atlas_moveCoreWalkFwd", "atlas_moveCoreWalk", "missing"}) {
        CAPTURE(q);
        const auto want = entryClipDurationSec(fromScene, q), got = entryClipDurationSec(fromRig, q);
        REQUIRE(got.has_value() == want.has_value());
        if (want) { const float a = *got, b = *want; CHECK(std::memcmp(&a, &b, sizeof a) == 0); }
    }
    CHECK(*entryClipDurationSec(fromRig, "dup") == 0.5f);   // first wins: 10 / 20

    // The Rig wins over the scene: an entry holding the Rig and a decoy scene answers from the Rig.
    aiScene decoy;
    decoy.mNumAnimations = 1;
    decoy.mAnimations = new aiAnimation*[1];
    decoy.mAnimations[0] = new aiAnimation;
    decoy.mAnimations[0]->mName = "decoy"; decoy.mAnimations[0]->mDuration = 5; decoy.mAnimations[0]->mTicksPerSecond = 1;
    ImportedAnimEntry rigOverDecoy;
    rigOverDecoy.rig = fromRig.rig;
    rigOverDecoy.scene = &decoy;
    CHECK(entryClipCount(rigOverDecoy) == entryClipCount(fromScene));
    CHECK(entryClipName(rigOverDecoy, 0) == "atlas_moveCoreIdle");
    CHECK(!entryClipDurationSec(rigOverDecoy, "decoy").has_value());
    CHECK(*entryClipDurationSec(rigOverDecoy, "dup") == 0.5f);
}

TEST_CASE("clip state: synthetic imported runtime is deterministic and clocks follow entry scale") {
    using namespace imported_runtime_test;
    aiScene scene;
    scene.mRootNode = new aiNode("synthetic_root");
    scene.mNumAnimations = 1;
    scene.mAnimations = new aiAnimation*[1]{new aiAnimation};
    auto& clip = *scene.mAnimations[0];
    clip.mName = "atlas_moveCoreWalkFwd"; clip.mDuration = 1; clip.mTicksPerSecond = 1;
    clip.mNumChannels = 1; clip.mChannels = new aiNodeAnim*[1]{new aiNodeAnim};
    auto& channel = *clip.mChannels[0]; channel.mNodeName = "synthetic_root";
    channel.mNumPositionKeys = 3;
    channel.mPositionKeys = new aiVectorKey[3]{{0, {0, 0, 0}}, {0.5, {0, 0, 1}}, {1, {0, 0, 0}}};
    ImportedAnimEntry e;
    e.scene = &scene; e.plan = mc2skel::BuildPlan(&scene, {"synthetic_root"});
    REQUIRE(e.plan != nullptr);
    e.distanceCurves[clip.mName.C_Str()] = {1, {0, 1, 2}};
    const float dt = 1.0f / 30;
    for (float scale : {0.5f, 1.0f, 2.0f}) {
        e.scale = scale;
        ActorAnimState a, b;
        a.activeClip = b.activeClip = clip.mName.C_Str();
        a.locomotion = b.locomotion = true;
        a.havePrev = b.havePrev = true;
        for (int tick = 1; tick <= 120; ++tick) {
            mc2mechanim::MechMotion motion;
            motion.gestureId = mc2clip::kGestureWalk; motion.px = tick * 0.125f;
            std::vector<mc2skel::GpuBone> first, second;
            REQUIRE(sampleActorClip(e, a, dt, motion, first, true));
            REQUIRE(sampleActorClip(e, b, dt, motion, second, true));
            mc2::save::Archive aw, bw; aw(a); bw(b);
            REQUIRE(aw.good()); REQUIRE(bw.good());
            CHECK(aw.bytes() == bw.bytes());
            CHECK(a.fadeSourceLocals == b.fadeSourceLocals);
            CHECK(a.clipTimeSec == doctest::Approx(std::fmod(tick * 0.125f / (2 * scale), 1.0f)).epsilon(0.0001));
            REQUIRE(first.size() == second.size());
            for (size_t bone = 0; bone < first.size(); ++bone)
                for (int k = 0; k < 16; ++k) CHECK(first[bone].m[k] == second[bone].m[k]);
        }
    }
}

TEST_CASE("draw clock: a fall, a death or a jump stops the loop's legs and fades with the event") {
    using namespace imported_runtime_test;
    ImportedAnimEntry e;
    ActorAnimState s;
    e.cycles["atlas_moveCoreRunFwd"] = {"atlas_moveCoreRunFwd", 1, 20};
    s.activeClip = "atlas_moveCoreRunFwd"; s.locomotion = true; s.groundSpeed = 20;
    for (int i = 0; i < 10; ++i) advanceVisual(e, s, mc2clip::kGestureRun, 1 / 30.f);
    REQUIRE(s.visual.gait.a.name == "atlas_moveCoreRunFwd");
    advanceVisual(e, s, mc2clip::kGestureRun, 1 / 30.f, "atlas_moveJumpUpStart");   // the cut wins over the gesture
    CHECK(s.visual.gait.a.name.empty());
    CHECK(s.visual.oldStep == 0);
    CHECK(s.visual.fade == mc2clip::fadeDuration("atlas_moveCoreRunFwd", "atlas_moveJumpUpStart"));
}

TEST_CASE("draw plays the pelvis as made on both plans, fore and aft minus its mean, leaving tick globals and saves alone") {
    using namespace imported_runtime_test;
    aiScene scene;
    scene.mRootNode = new aiNode("Pelvis");
    scene.mNumAnimations = 1;
    scene.mAnimations = new aiAnimation*[1]{new aiAnimation};
    auto& a = *scene.mAnimations[0];
    a.mName = "atlas_moveCoreRunFwd"; a.mDuration = a.mTicksPerSecond = 1;
    a.mNumChannels = 1; a.mChannels = new aiNodeAnim*[1]{new aiNodeAnim};
    auto& c = *a.mChannels[0]; c.mNodeName = "Pelvis";
    c.mNumPositionKeys = 3;
    c.mPositionKeys = new aiVectorKey[3]{{0, {0, 1, 2}}, {.5, {1, 3, 4}}, {1, {0, 1, 2}}};   // z mean 3 (closing key dropped)
    ImportedAnimEntry e;
    e.scene = &scene; e.plan = mc2skel::BuildPlan(&scene, {"Pelvis"});
    e.ownSpeed["atlas_moveCoreRunFwd"] = 4;
    for (bool owned : {false, true}) {
        if (owned) {
            e.rig = std::make_shared<mc2::skin::Rig>(mc2::skin::extractRig(scene));
            e.rigPlan = mc2::skin::BuildRigPlan(e.rig, {"Pelvis"});
            REQUIRE(e.rigPlan);
        }
        e.cycles.clear();
        measureCycles(e);
        REQUIRE(e.cycles.contains("atlas_moveCoreRunFwd"));
        ActorAnimState s;
        s.activeClip = a.mName.C_Str(); s.clipTimeSec = .5f;
        s.groundSpeed = 4; s.locomotion = true;
        REQUIRE(evaluateEntryActorClip(e, s, s.lastGlobals, nullptr));
        mc2::save::Archive before, after;
        before(s);
        advanceVisual(e, s, mc2clip::kGestureRun, 1);
        auto draw = s; draw.presentAlpha = 1;   // the loop took over at the sim clip's phase .5
        REQUIRE(drawCycle(e, draw, {}));
        CHECK(draw.lastGlobals[0].m[3] == doctest::Approx(1));
        CHECK(draw.lastGlobals[0].m[7] == doctest::Approx(3));
        CHECK(draw.lastGlobals[0].m[11] == doctest::Approx(1));   // z 4 minus the mean 3, plus the bind 0
        CHECK(s.lastGlobals[0].m[7] == 0);
        advanceVisual(e, s, 0, 1);      // parked: the solved path draws
        draw = s;
        CHECK_FALSE(drawCycle(e, draw, {}));
        after(s);
        REQUIRE(before.good());
        REQUIRE(after.good());
        CHECK(before.bytes() == after.bytes());
    }
}

namespace imported_target_test {
using namespace imported_runtime_test;
// A pelvis that turns about Y: the run clip one way, the walk clip the other, so a fade between them is a measurable turn.
void buildScene(aiScene& scene) {
    scene.mRootNode = new aiNode("Pelvis");
    scene.mNumAnimations = 2;
    scene.mAnimations = new aiAnimation*[2]{new aiAnimation, new aiAnimation};
    const char* names[2] = {"atlas_moveCoreRunFwd", "atlas_moveCoreWalkFwd"};
    const float turn[2] = {1.5707963f, -1.5707963f};
    for (int i = 0; i < 2; ++i) {
        auto& a = *scene.mAnimations[i];
        a.mName = names[i]; a.mDuration = a.mTicksPerSecond = 1;
        a.mNumChannels = 1; a.mChannels = new aiNodeAnim*[1]{new aiNodeAnim};
        auto& c = *a.mChannels[0]; c.mNodeName = "Pelvis";
        c.mNumPositionKeys = 3;
        c.mPositionKeys = new aiVectorKey[3]{{0, {0, 1, 2}}, {.5, {1, 3, 4}}, {1, {0, 1, 2}}};
        c.mNumRotationKeys = 2;
        c.mRotationKeys = new aiQuatKey[2]{{0, aiQuaternion()}, {1, aiQuaternion(aiVector3D(0, 1, 0), turn[i])}};
    }
}
float axisLength(const mc2skel::GpuBone& b) { return std::sqrt(b.m[0] * b.m[0] + b.m[4] * b.m[4] + b.m[8] * b.m[8]); }
}

TEST_CASE("imported target: the clean target against the faded clip, the twist once, the joint scale") {
    using namespace imported_target_test;
    aiScene scene;
    buildScene(scene);
    ImportedAnimEntry e;
    e.scene = &scene; e.plan = mc2skel::BuildPlan(&scene, {"Pelvis"});
    e.sourcePath = "target-test";
    e.ownSpeed["atlas_moveCoreRunFwd"] = 4;
    for (bool owned : {false, true}) {
        if (owned) {
            e.rig = std::make_shared<mc2::skin::Rig>(mc2::skin::extractRig(scene));
            e.rigPlan = mc2::skin::BuildRigPlan(e.rig, {"Pelvis"});
            REQUIRE(e.rigPlan);
        }
        e.cycles.clear();
        measureCycles(e);
        REQUIRE(e.cycles.contains("atlas_moveCoreRunFwd"));
        std::vector<mc2skel::GpuBone> alone, faded, composed, expected;
        mc2carry::Pose target;
        {   // 0.05 s after a cut the event clip still fades in from the clip it cut
            ActorAnimState s;
            s.activeClip = "atlas_moveCoreRunFwd"; s.clipTimeSec = .5f;
            s.previousClip = "atlas_moveCoreWalkFwd"; s.previousClipTimeSec = .5f; s.fadeTimeSec = .05f;
            REQUIRE(mc2clip::fadeDuration(s.previousClip, s.activeClip) > .05f);
            REQUIRE(evaluateEntryClip(e, s.activeClip, s.clipTimeSec * 30, alone));
            REQUIRE(evaluateEntryActorClip(e, s, faded, nullptr));
            REQUIRE(sampleTarget(e, s, target));
            REQUIRE(composePose(e, target, {}, composed));
            CHECK(boneMiss(composed[0].m, alone[0].m).degrees < 0.01);
            CHECK(boneMiss(faded[0].m, alone[0].m).degrees > 0);
        }
        ActorAnimState s;   // the loop, with the torso twist
        s.activeClip = "atlas_moveCoreRunFwd"; s.clipTimeSec = .5f;
        s.groundSpeed = 4; s.locomotion = true;
        advanceVisual(e, s, mc2clip::kGestureRun, 1);
        s.presentAlpha = 1;
        REQUIRE_FALSE(s.visual.gait.a.name.empty());
        mc2skel::LocalRotation twist;
        twist.node = 0; twist.degrees = 30;
        auto now = s.visual.gait;
        now.weight = std::lerp(s.visual.lastWeight, now.weight, s.presentAlpha);
        REQUIRE(sampleCycle(e, now, s.visual.phase(s.presentAlpha), twist, expected));
        REQUIRE(sampleTarget(e, s, target));
        REQUIRE(composePose(e, target, twist, composed));
        CHECK(boneMiss(composed[0].m, expected[0].m).degrees < 0.01);
        CHECK(boneMiss(composed[0].m, expected[0].m).units < 0.01);
        std::vector<mc2skel::GpuBone> straight;
        REQUIRE(composePose(e, target, {}, straight));
        CHECK(boneMiss(composed[0].m, straight[0].m).degrees == doctest::Approx(30).epsilon(0.001));
        target.joints[0].s *= 1.2f;
        REQUIRE(composePose(e, target, {}, composed));
        CHECK(axisLength(composed[0]) == doctest::Approx(1.2f));
    }
}

TEST_CASE("imported target: the draw key of two accepted hits differs each time and survives the copy") {
    using namespace imported_target_test;
    ImportedAnimEntry e;
    ActorAnimState sim, draw;
    sim.activeClip = "atlas_hitReactFront";
    sim.cut = 1;
    takeSimState(draw, sim);
    draw.drawKey = drawKeyOf(e, draw);
    const auto first = draw.drawKey;
    sim.cut = 2;
    takeSimState(draw, sim);
    CHECK(draw.drawKey == first);
    draw.drawKey = drawKeyOf(e, draw);
    CHECK(draw.drawKey != first);
    const auto second = draw.drawKey;
    sim.cut = 3;
    takeSimState(draw, sim);
    CHECK(draw.drawKey == second);
    draw.drawKey = drawKeyOf(e, draw);
    CHECK(draw.drawKey != second);
}

namespace imported_scale_test {
struct ActorAnimState {
    std::vector<mc2skel::GpuBone> lastGlobals;
    float gpuLift = 0;
};
struct ImportedAnimEntry {
    const void* multi = nullptr;
    std::map<std::string, std::string> nodeManifest;
    std::map<std::string, aiVector3D> socketOffsets;
    std::vector<std::string> names;
    std::map<const void*, ActorAnimState> actors;
    ActorAnimState cpuState;
    aiMatrix4x4 AS1, simAS1;
    float restLift = 0, simRestLift = 0;
};
static std::vector<ImportedAnimEntry> g_importedAnims;
namespace mc2mechanim {
bool GetImportedNodeWorld(const void*, const void*, const char*, const float*, float*, bool = false);
}
#include "imported_node.inc"

struct Appearance {
    struct { bool ready = true; } pose;
    decltype(pose)* simPose = &pose;
    mc2::sim::UnitAnimState anim;
    glm::vec3 socket{};
    void settleSimPose() {}
    long getLowestWeaponNode() { return 0; }
    glm::vec3 getWeaponNodePosition(long) { return socket; }
    auto simulationAnimation() { return &anim; }
};
struct Terrain { float getTerrainElevation(glm::vec3) { return 7; } };
struct Mover {
    Appearance* appearance;
    Terrain* land;
    glm::vec3 position{12, 23, 7};
    bool isMech() { return true; }
    glm::vec3 getLOSPosition();
};
#include "imported_los.inc"
}

TEST_CASE("clip state: imported calibration preserves simulation sockets and LOS") {
    using namespace imported_scale_test;
    const char* path = std::getenv("BT2018_TEST_CHASSIS");
    if (!path) { WARN("set BT2018_TEST_CHASSIS for the imported chassis oracle"); return; }
    Assimp::Importer importer;
    const auto* scene = importer.ReadFile(path, 0);
    REQUIRE(scene != nullptr);
    const auto plan = mc2skel::BuildPlan(scene, {"j_RHand"});
    REQUIRE(plan != nullptr);
    g_importedAnims.assign(1, {});
    auto& e = g_importedAnims.front();
    e.multi = &e;
    e.names = {"j_RHand"};
    e.nodeManifest["weapon_rightarm"] = "j_RHand";
    e.socketOffsets["weapon_rightarm"] = {0.2f, 0.3f, 0.4f};
    e.simAS1.a1 = e.simAS1.b2 = e.simAS1.c3 = 10;
    e.simAS1.b4 = 2;
    e.simRestLift = 3;
    const float root[12] = {0, 0, 1, -12, 0, 1, 0, 7, -1, 0, 0, 23};
    Appearance appearance;
    Terrain terrain;
    Mover mover{&appearance, &terrain};
    for (float frame : {0.0f, 7.0f, 19.0f}) {
        REQUIRE(mc2skel::EvaluateClipGpuBones(*plan, "atlas_moveCoreWalkFwd", frame, e.cpuState.lastGlobals));
        float baseline[3], scaled[3], rendered[3];
        e.AS1 = e.simAS1;
        e.restLift = e.simRestLift;
        REQUIRE(imported_scale_test::mc2mechanim::GetImportedNodeWorld(nullptr, &e, "weapon_rightarm", root, baseline));
        appearance.socket = {baseline[0], baseline[1], baseline[2]};
        const auto los = mover.getLOSPosition();
        for (float scale : {0.6f, 1.8f}) {
            e.AS1 = e.simAS1;
            e.AS1.a1 *= scale; e.AS1.b2 *= scale; e.AS1.c3 *= scale; e.AS1.b4 *= scale;
            e.restLift = e.simRestLift * scale;
            REQUIRE(imported_scale_test::mc2mechanim::GetImportedNodeWorld(nullptr, &e, "weapon_rightarm", root, scaled));
            REQUIRE(imported_scale_test::mc2mechanim::GetImportedNodeWorld(nullptr, &e, "weapon_rightarm", root, rendered, true));
            for (int k = 0; k < 3; ++k) CHECK(scaled[k] == baseline[k]);
            CHECK(rendered[2] != baseline[2]);
            appearance.socket = {scaled[0], scaled[1], scaled[2]};
            CHECK(mover.getLOSPosition() == los);
        }
    }
    g_importedAnims.clear();
}

using namespace mc2clip;

TEST_CASE("clip state: repair bay stock gesture sequence powers down imported chassis") {
    // mstates.h Walk -> Park is 2, 5, 0; Park -> Stand is 1, 2.
    for (bool authoredShutdown : {false, true}) {
        Phase ph;
        const auto has = [=](std::string_view name) {
            return name == "atlas_moveCoreIdle" || (authoredShutdown &&
                (name == "atlas_shutdownPwroff" || name == "atlas_shutdownIdle" ||
                 name == "atlas_shutdownPwron"));
        };
        for (int gesture : {2, 5, 0, 1, 2, 13}) {
            const auto choice = select(gesture, 0, 0, 0, false, false, "atlas_moveCoreWalkFwd", ph);
            const auto clip = resolveClip(choice.clip, "atlas_moveCoreWalkFwd", has);
            CHECK_FALSE(choice.locomotion);
            CHECK(choice.immediate);
            CHECK(clip == (authoredShutdown && gesture == 5 ? "atlas_shutdownPwroff" :
                           authoredShutdown && gesture == 0 ? "atlas_shutdownIdle" :
                           authoredShutdown && gesture == 1 ? "atlas_shutdownPwron" : "atlas_moveCoreIdle"));
        }
    }
}

TEST_CASE("clip state: distance matching inverts nonlinear travel and wraps cycles") {
    const DistanceCurve c{2, {0, 1, 4}};
    REQUIRE(c.valid());
    CHECK(c.advance(0, .5f) == doctest::Approx(.5f));
    CHECK(c.advance(.5f, 2) == doctest::Approx(1.5f));
    CHECK(c.advance(1.5f, 10) == doctest::Approx(.5f));
    CHECK(c.advance(.75f, 0) == .75f);
    CHECK_FALSE(DistanceCurve{2, {0, 1, 1}}.valid());
    CHECK_FALSE(DistanceCurve{0, {0, 1}}.valid());
}

TEST_CASE("clip state: stopped locomotion gestures choose idle immediately") {
    for (int gesture : {4, 7, 9, 11, 12}) {
        Phase ph;
        const auto c = select(gesture, 0, 0, 0, false, false, "atlas_moveCoreWalkFwd", ph);
        CHECK(std::string(c.clip) == "atlas_moveCoreIdle");
        CHECK_FALSE(c.locomotion);
        CHECK(c.immediate);
    }
    CHECK(resolveClip("atlas_shutdownPwroff", "atlas_moveCoreWalkFwd",
        [](std::string_view c) { return c == "atlas_moveCoreIdle"; }) == "atlas_moveCoreIdle");
}

TEST_CASE("clip grounding: package roles override naming and preserve legacy packs") {
    const std::map<std::string, std::string> roles{{"mw5_idle", "feet"}, {"mw5_walk", "feet"},
        {"mw5_death", "body"}, {"atlas_moveCoreIdle", "none"}};
    CHECK(groundingRole(roles, "mw5_idle") == "feet");
    CHECK(groundingRole(roles, "mw5_walk") == "feet");
    CHECK(groundingRole(roles, "mw5_death") == "body");
    CHECK(groundingRole(roles, "atlas_moveCoreIdle") == "none");
    CHECK(groundingRole(roles, "atlas_moveCoreWalkFwd") == "none");
    CHECK(groundingRole({}, "atlas_moveCoreWalkFwd") == "feet");
    CHECK(groundingRole({}, "atlas_deathIdle") == "body");
    CHECK(groundingRole({}, "atlas_moveJumpUpIdle") == "none");
}

TEST_CASE("clip grounding: a walk on a rig the leg solver cannot resolve follows the pose (MW5 in-game float)") {
    CHECK(liftFollowsPose("feet", false));    // MW5 Mad Cat: no j_L/R Thigh-Calf-Foot bones, solver is a no-op
    CHECK_FALSE(liftFollowsPose("feet", true));   // BT rig: the solver grounds each foot, rest lift stays
    CHECK(liftFollowsPose("body", true));
    CHECK_FALSE(liftFollowsPose("none", false));
}

// Trigger: interrupted/restored fades in assimp_importer.cpp and mech_skel_import.cpp.
TEST_CASE("clip state: interrupted local fade and missing outgoing restore publish immediately") {
    aiScene scene;
    scene.mRootNode = new aiNode("root");
    scene.mRootNode->mNumChildren = 1;
    scene.mRootNode->mChildren = new aiNode*[1]{new aiNode("tip")};
    auto* tip = scene.mRootNode->mChildren[0];
    tip->mParent = scene.mRootNode; tip->mTransformation.a4 = 2;
    scene.mNumAnimations = 3;
    scene.mAnimations = new aiAnimation*[3];
    for (unsigned i = 0; i < 3; ++i) {
        auto* clip = scene.mAnimations[i] = new aiAnimation;
        clip->mName = i == 0 ? "A" : i == 1 ? "B" : "C";
        clip->mDuration = 1; clip->mTicksPerSecond = 1;
        clip->mNumChannels = 1; clip->mChannels = new aiNodeAnim*[1]{new aiNodeAnim};
        auto* ch = clip->mChannels[0]; ch->mNodeName = "root";
        ch->mNumRotationKeys = 1;
        ch->mRotationKeys = new aiQuatKey[1]{{0, aiQuaternion(aiVector3D(0, 1, 0), i * 0.8f)}};
    }
    const auto plan = mc2skel::BuildPlan(&scene, {"root", "tip"});
    mc2::sim::ImportedAnimState state;
    state.activeClip = "B"; state.previousClip = "A"; state.fadeTimeSec = 0.075f;
    const mc2skel::LocalRotation twist{0, {0, 1, 0}, 20};
    std::vector<mc2skel::GpuBone> displayed, pose;
    REQUIRE(mc2skel::EvaluateActorClipGpuBones(*plan, state, displayed, &twist));
    SUBCASE("owned rig captures the interrupted pose and invalid rig uses the scene") {
        using namespace imported_runtime_test;
        auto rig = std::make_shared<const mc2::skin::Rig>(mc2::skin::extractRig(scene));
        ImportedAnimEntry entry, fallback;
        entry.rigPlan = mc2::skin::BuildRigPlan(rig, {"root", "tip"});
        REQUIRE(entry.rigPlan);
        auto invalid = std::make_shared<mc2::skin::Rig>(*rig);
        invalid->nodes[1].parent = 1;
        fallback.rigPlan = mc2::skin::BuildRigPlan(invalid, {"root", "tip"});
        CHECK_FALSE(fallback.rigPlan);
        fallback.plan = plan;
        auto ownedState = state;
        beginEntryFade(entry, ownedState);
        beginEntryFade(fallback, state);
        CHECK(ownedState.fadeSourceLocals == state.fadeSourceLocals);
        REQUIRE_FALSE(ownedState.fadeSourceLocals.empty());
        ownedState.activeClip = state.activeClip = "C";
        for (float fadeTime : {0.0f, 0.0375f, 0.075f, 0.15f}) {
            ownedState.fadeTimeSec = state.fadeTimeSec = fadeTime;
            REQUIRE(evaluateEntryActorClip(fallback, state, displayed, &twist));
            REQUIRE(evaluateEntryActorClip(entry, ownedState, pose, &twist));
            REQUIRE(pose.size() == displayed.size());
            for (size_t b = 0; b < pose.size(); ++b)
                for (int k = 0; k < 16; ++k)
                    CHECK(pose[b].m[k] == doctest::Approx(displayed[b].m[k]).epsilon(1e-5));
        }
    }
    SUBCASE("interrupt at 50 percent, save/load, then interrupt again") {
        mc2skel::BeginActorClipFade(*plan, state); state.activeClip = "C";
        REQUIRE_FALSE(state.fadeSourceLocals.empty());
        for (unsigned version : {2u, 3u, 4u}) {
            mc2::save::Archive legacyWrite; legacyWrite.sectionVersion = version; legacyWrite(state);
            auto legacy = state;
            mc2::save::Archive legacyRead(legacyWrite.bytes()); legacyRead.sectionVersion = version;
            legacyRead(legacy); REQUIRE(legacyRead.finish()); CHECK(legacy.fadeSourceLocals.empty());
        }
        for (int interruption = 0; interruption < 2; ++interruption) {
            mc2::save::Archive write; write(state); REQUIRE(write.good());
            mc2::sim::ImportedAnimState restored;
            mc2::save::Archive read(write.bytes()); read(restored); REQUIRE(read.finish());
            CHECK(restored.fadeSourceLocals == state.fadeSourceLocals);
            REQUIRE(mc2skel::EvaluateActorClipGpuBones(*plan, restored, pose, &twist));
            for (size_t b = 0; b < pose.size(); ++b)
                for (int k = 0; k < 16; ++k)
                    CHECK(pose[b].m[k] == doctest::Approx(displayed[b].m[k]).epsilon(1e-5));
            state = restored; state.fadeTimeSec = 0.075f;
            REQUIRE(mc2skel::EvaluateActorClipGpuBones(*plan, state, displayed, &twist));
            mc2skel::BeginActorClipFade(*plan, state); state.activeClip = "A";
        }
    }
    SUBCASE("missing outgoing clip on first paused evaluation") {
        state.previousClip = "missing";
        mc2::save::Archive write; write(state);
        mc2::save::Archive read(write.bytes()); read(state); REQUIRE(read.finish());
        REQUIRE(mc2skel::EvaluateActorClipGpuBones(*plan, state, pose, &twist));
        CHECK(state.previousClip.empty()); CHECK(state.fadeSourceLocals.empty());
        REQUIRE(mc2skel::EvaluateClipGpuBones(*plan, "B", 0, displayed, nullptr, nullptr, &twist));
        for (size_t b = 0; b < pose.size(); ++b)
            for (int k = 0; k < 16; ++k) CHECK(pose[b].m[k] == displayed[b].m[k]);
    }
}

// Trigger: imported preview pose publication in mclib/assimp_importer.cpp.
TEST_CASE("preview publication: CPU geometry changes across ticks; GPU stays on palette path") {
    glm::vec4 published(0), vertex(1, 2, 3, 1);
    glm::mat4 sampled(1);
    int cpu = 0, gpu = 0;
    const auto tick = [&](bool preview, bool gpuMode, float x) {
        sampled[3].x = x;
        publishPreviewPose(preview, gpuMode, [&] { ++gpu; }, [&] { published = sampled * vertex; ++cpu; });
    };
    tick(true, false, 1); const auto first = published;
    tick(true, false, 2); CHECK(published.x == first.x + 1); CHECK(cpu == 2); CHECK(gpu == 0);
    tick(true, true, 3); tick(false, false, 4);
    CHECK(published.x == first.x + 1); CHECK(cpu == 2); CHECK(gpu == 1);
}

TEST_CASE("preview resolver: missing binding retains the mission active clip") {
    const auto has = [](std::string_view clip) { return clip == "atlas_moveCoreIdle" || clip == "atlas_moveCoreWalkFwd"; };
    Phase phase;
    const auto walk = select(kGestureWalk, 10, 0, 0, false, false, "atlas_moveCoreIdle", phase);
    CHECK(resolveClip(walk.clip, "atlas_moveCoreIdle", has) == "atlas_moveCoreWalkFwd");
    const auto death = select(kGestureFallForward, 0, 0, 0, true, false, "atlas_moveCoreIdle", phase);
    CHECK(resolveClip(death.clip, "atlas_moveCoreIdle", has) == "atlas_moveCoreIdle");
    CHECK(resolveClip("", "atlas_moveCoreIdle", has) == "atlas_moveCoreIdle");
}

TEST_CASE("BT2018 standing: authored moving idle binds in mission and preview; MW5 keeps Stand") {
    const auto bt = [](std::string_view s) {
        return s == "atlas_moveCoreIdle" || s == "atlas_moveCoreIdleFlavor1";
    };
    Phase ph;
    for (int gesture : {2, 13}) { // stand and idle
        const auto choice = select(gesture, 0, 0, 0, false, false, "atlas_moveCoreIdle", ph);
        CHECK(standingClip(choice.clip, bt) == std::string_view("atlas_moveCoreIdleFlavor1"));
        CHECK(choice.mode == Mode::Loop);
        CHECK_FALSE(choice.locomotion);
    }
    CHECK(previewClip("atlas_moveCoreIdle", "", bt) == "atlas_moveCoreIdleFlavor1");
    CHECK(previewClip("", "", bt) == "atlas_moveCoreIdleFlavor1");
    CHECK(standingClip("atlas_shutdownIdle", bt) == std::string_view("atlas_shutdownIdle"));
    CHECK(standingClip("atlas_moveCoreWalkFwd", bt) == std::string_view("atlas_moveCoreWalkFwd"));
    const auto mw5 = [](std::string_view s) { return s == "atlas_moveCoreIdle"; };
    CHECK(standingClip("atlas_moveCoreIdle", mw5) == std::string_view("atlas_moveCoreIdle"));
    CHECK(previewClip("atlas_moveCoreIdle", "", mw5) == "atlas_moveCoreIdle");
}

TEST_CASE("preview showcase: manifest, default walk, idle, first clip fallback (never the park gesture's shutdown pose)") {
    const auto has = [](std::string_view s) { return s == "show" || s == "atlas_shutdownIdle" || s == "atlas_moveCoreWalkFwd" || s == "atlas_moveCoreIdle" || s == "first"; };
    CHECK(previewClip("show", "first", has) == "show");
    CHECK(previewClip("", "first", has) == "atlas_moveCoreIdle");   // pack without clips.showcase: upright idle, not the forward-pitched walk
    CHECK(previewClip("unknown", "first", has) == "atlas_moveCoreIdle");
    CHECK(previewClip("", "first", [](auto s) { return s == "atlas_moveCoreWalkFwd" || s == "atlas_shutdownIdle"; }) == "atlas_moveCoreWalkFwd");
    CHECK(previewClip("", "first", [](auto s) { return s == "first"; }) == "first");
}

TEST_CASE("imported palette: restored clip with no presentation storage") {
    struct Entry : mc2::sim::ImportedAnimState { std::vector<float> modelDelta; };
    mc2::sim::ImportedAnimState saved;
    saved.activeClip = "atlas_moveCoreWalkFwd";
    saved.clipTimeSec = 0.5f;
    Entry actor;
    static_cast<mc2::sim::ImportedAnimState&>(actor) = saved;
    REQUIRE(actor.modelDelta.empty());
    Entry draw = actor; // CopyImportedActorPose rebuilds the draw palette.
    mc2mechanim::sizeModelDelta(draw.modelDelta, 3);
    REQUIRE(draw.modelDelta.size() == 48);
    draw.modelDelta.at(47) = 7.0f; // last matrix is writable after restore
    mc2mechanim::sizeModelDelta(draw.modelDelta, 3);
    CHECK(draw.modelDelta.at(47) == 7.0f);
    CHECK(draw.activeClip == saved.activeClip);
    CHECK(draw.clipTimeSec == saved.clipTimeSec);
    mc2mechanim::sizeModelDelta(draw.modelDelta, 4);
    CHECK(draw.modelDelta.at(63) == 0.0f);
    mc2mechanim::sizeModelDelta(draw.modelDelta, 1);
    CHECK(draw.modelDelta.size() == 16);
    mc2mechanim::sizeModelDelta(draw.modelDelta, 0);
    CHECK(draw.modelDelta.empty());
}

TEST_CASE("imported grounding: soles contact, reverse knees and torso motion survive") {
    mc2ground::Rig rig;
    std::vector<glm::mat4> pose(7, glm::mat4(1));
    for (int side = 0; side < 2; ++side) {
        auto& leg = rig.legs[side];
        leg.thigh = side * 3; leg.calf = side * 3 + 1; leg.foot = side * 3 + 2;
        const float x = side ? 0.3f : -0.3f;
        pose[leg.thigh][3] = glm::vec4(x, 2, 0, 1);
        pose[leg.calf][3] = glm::vec4(x, 1, -0.6f, 1);
        pose[leg.foot] = mc2ground::columnRotation(glm::angleAxis(0.3f, glm::vec3(1, 0, 0)));
        pose[leg.foot][3] = glm::vec4(x, side ? 0.4f : -0.2f, 0, 1);
        for (float px : {-0.15f, 0.15f})
            for (float pz : {-0.3f, 0.3f}) leg.sole.push_back({leg.foot, {px, -0.1f, pz}});
    }
    pose[6] = mc2ground::columnRotation(glm::angleAxis(0.14f, glm::vec3(1, 0, 0)));
    const auto original = pose;
    mc2ground::solve(rig, pose);
    CHECK(pose[6] == original[6]); // authored torso lean, no whole-mech lift or pitch
    for (const auto& leg : rig.legs) {
        float minY = 100;
        for (const auto& p : leg.sole)
            minY = std::min(minY, (pose[p.bone] * glm::vec4(p.local, 1)).y);
        CHECK(minY >= -1e-5f);
        if (leg.foot == 2) CHECK(minY == doctest::Approx(0).epsilon(1e-5));
        for (auto pair : {std::pair{leg.thigh, leg.calf}, std::pair{leg.calf, leg.foot}}) {
            const float before = glm::length(glm::vec3(original[pair.first][3] - original[pair.second][3]));
            const float after = glm::length(glm::vec3(pose[pair.first][3] - pose[pair.second][3]));
            CHECK(after == doctest::Approx(before).epsilon(1e-5));
            const auto localEnd = glm::inverse(original[pair.first]) * original[pair.second][3];
            CHECK(glm::length(pose[pair.first] * localEnd - pose[pair.second][3]) < 1e-5f);
        }
        CHECK(pose[leg.calf][3].z < 0); // retain the source bend plane
    }
    std::array<glm::vec3, 2> targets{glm::vec3(pose[2][3]), glm::vec3(pose[5][3])};
    targets[0] += glm::vec3(.05f, .15f, .05f);
    auto locked = original;
    mc2ground::solve(rig, locked, nullptr, &targets);
    CHECK(glm::length(glm::vec3(locked[2][3]) - targets[0]) < 1e-5f);
    auto repeated = original;
    mc2ground::solve(rig, repeated, nullptr, &targets);
    CHECK(repeated == locked); // no dependency on an earlier frame's solve
    const std::array<glm::quat, 2> rotations{mc2ground::columnQuaternion(locked[2]),
                                           mc2ground::columnQuaternion(locked[5])};
    const float lift[2] = {.1f, 0};
    repeated = original;
    mc2ground::solve(rig, repeated, lift, &targets, &rotations);
    CHECK(glm::length(glm::vec3(repeated[2][3]) - targets[0] - glm::vec3(0, .1f, 0)) < 1e-5f);
    targets[0].x += 100;
    mc2ground::solve(rig, repeated, nullptr, &targets);
    const float reach = glm::length(glm::vec3(original[1][3] - original[0][3])) +
                        glm::length(glm::vec3(original[2][3] - original[1][3]));
    CHECK(glm::length(glm::vec3(repeated[2][3] - repeated[0][3])) <= reach);
}

TEST_CASE("imported grounding: a locked foot out of reach over a dip hands over to the authored ankle, not a drag") {
    mc2ground::Rig rig;
    std::vector<glm::mat4> pose(6, glm::mat4(1));
    for (int side = 0; side < 2; ++side) {
        auto& leg = rig.legs[side];
        leg.thigh = side * 3; leg.calf = side * 3 + 1; leg.foot = side * 3 + 2;
        pose[leg.thigh][3] = glm::vec4(side ? .3f : -.3f, 2, 0, 1);
        pose[leg.calf][3] = glm::vec4(side ? .3f : -.3f, 1, -.5f, 1);
        pose[leg.foot][3] = glm::vec4(side ? .3f : -.3f, .1f, 0, 1);
        leg.sole.push_back({leg.foot, {0, -.1f, 0}});
    }
    const float lift[2] = {-.9f, 0};   // the left foot's ground is a dip below the root's
    glm::vec3 last(0);
    // The locked target slides back behind the hip (leg reach ~2.1): the foot keeps its place while the leg can reach it
    // (riding higher out of the dip when it must), then hands over to the authored ankle; it never jumps between samples
    for (float back = 0.0f; back <= 3.0f; back += .02f) {
        std::array<glm::vec3, 2> targets{glm::vec3(-.3f, .1f, -back), glm::vec3(.3f, .1f, 0)};
        auto locked = pose;
        mc2ground::solve(rig, locked, lift, &targets);
        const glm::vec3 foot(locked[2][3]);
        if (back > 0) CHECK(glm::length(foot - last) < .08f);
        if (back > .5f && back < .9f) CHECK(foot.z == doctest::Approx(-back).epsilon(1e-3));   // planted, not dragged
        if (back > 2.8f) CHECK(foot.z > -2.15f);   // out of reach: the foot follows the authored ankle's side of the clamp
        last = foot;
    }
}

TEST_CASE("imported grounding: a toe-down swing foot keeps its sole height and knee side") {
    mc2ground::Rig rig;
    std::vector<glm::mat4> pose(6, glm::mat4(1));
    const glm::vec3 knees[2] = {{-0.3f, 1, -0.6f}, {0.3f, 1.2f, -0.7f}};
    const glm::vec3 ankles[2] = {{-0.3f, 0.2f, 0}, {0.3f, 0.9f, 0.3f}};
    for (int side = 0; side < 2; ++side) {
        auto& leg = rig.legs[side];
        leg.thigh = side * 3; leg.calf = side * 3 + 1; leg.foot = side * 3 + 2;
        pose[leg.thigh][3] = glm::vec4(side ? 0.3f : -0.3f, 2, 0, 1);
        pose[leg.calf][3] = glm::vec4(knees[side], 1);
        if (side) pose[leg.foot] = mc2ground::columnRotation(glm::angleAxis(1.2f, glm::vec3(1, 0, 0)));
        pose[leg.foot][3] = glm::vec4(ankles[side], 1);
        for (float px : {-0.15f, 0.15f})
            for (float pz : {-0.3f, 0.3f}) leg.sole.push_back({leg.foot, {px, -0.1f, pz}});
    }
    auto sole = [&](const auto& leg, const std::vector<glm::mat4>& p) {
        float y = 100;
        for (const auto& s : leg.sole) y = std::min(y, (p[s.bone] * glm::vec4(s.local, 1)).y);
        return y;
    };
    auto plane = [](const std::vector<glm::mat4>& p, const mc2ground::Leg& leg) {
        const glm::vec3 h(p[leg.thigh][3]), k(p[leg.calf][3]), a(p[leg.foot][3]);
        return glm::cross(k - h, a - k);
    };
    const auto original = pose;
    const float authoredSwing = sole(rig.legs[1], original) - sole(rig.legs[0], original);
    mc2ground::solve(rig, pose);
    CHECK(sole(rig.legs[0], pose) == doctest::Approx(0).epsilon(1e-4));
    CHECK(sole(rig.legs[1], pose) == doctest::Approx(authoredSwing).epsilon(1e-4));
    for (const auto& leg : rig.legs) CHECK(glm::dot(plane(original, leg), plane(pose, leg)) > 0);
}

TEST_CASE("imported grounding: each leg rides above the shared floor as far as its foot's surface and reach allow") {
    mc2ground::Rig rig;
    std::vector<glm::mat4> pose(7, glm::mat4(1));
    for (int side = 0; side < 2; ++side) {
        auto& leg = rig.legs[side];
        leg.thigh = side * 3; leg.calf = side * 3 + 1; leg.foot = side * 3 + 2;
        const float x = side ? 0.3f : -0.3f;
        pose[leg.thigh][3] = glm::vec4(x, 2, 0, 1);
        pose[leg.calf][3] = glm::vec4(x, 1, -0.6f, 1);
        pose[leg.foot] = mc2ground::columnRotation(glm::angleAxis(0.3f, glm::vec3(1, 0, 0)));
        pose[leg.foot][3] = glm::vec4(x, 0.2f, 0, 1);
        for (float px : {-0.15f, 0.15f})
            for (float pz : {-0.3f, 0.3f}) leg.sole.push_back({leg.foot, {px, -0.1f, pz}});
    }
    const auto original = pose;
    auto sole = [&](int side, const std::vector<glm::mat4>& p) {
        float y = 100;
        for (const auto& s : rig.legs[side].sole) y = std::min(y, (p[s.bone] * glm::vec4(s.local, 1)).y);
        return y;
    };
    const float reach = (glm::length(glm::vec3(original[1][3] - original[0][3])) + glm::length(glm::vec3(original[2][3] - original[1][3]))) * 0.99999f;
    mc2ground::solve(rig, pose, nullptr);
    const auto shared = sole(1, pose);
    const auto kneeSide = [](glm::vec3 hip, glm::vec3 knee, glm::vec3 ankle) {
        return glm::dot(knee - hip, glm::cross(glm::normalize(ankle - hip), glm::vec3(1, 0, 0)));
    };
    SUBCASE("a leg lifts by its own amount; the other stays on the shared floor") {
        const float legLift[2] = {-0.2f, 0.5f};
        mc2ground::solve(rig, pose, legLift);
        CHECK(sole(0, pose) == doctest::Approx(shared - 0.2f).epsilon(1e-4));
        CHECK(sole(1, pose) == doctest::Approx(shared + 0.5f).epsilon(1e-4));
        CHECK(glm::length(glm::vec3(pose[3][3] - pose[4][3])) == doctest::Approx(glm::length(glm::vec3(original[3][3] - original[4][3]))).epsilon(1e-5));
        CHECK(kneeSide(original[3][3], original[4][3], original[5][3]) * kneeSide(pose[3][3], pose[4][3], pose[5][3]) > 0); // authored knee side
    }
    SUBCASE("an unreachable lift stops at full extension instead of dropping the authored pose") {
        const float legLift[2] = {0.0f, 50.0f};
        mc2ground::solve(rig, pose, legLift);
        CHECK(sole(0, pose) == doctest::Approx(shared).epsilon(1e-4));
        CHECK(sole(1, pose) > shared + 0.5f);
        CHECK(glm::length(glm::vec3(pose[5][3] - pose[3][3])) == doctest::Approx(reach).epsilon(1e-4));
    }
}

TEST_CASE("foot grounding: contacts follow the surface within reach; a resting body moves only for its most demanding contact") {
    using namespace mc2foot;
    CHECK(follow(3.0f, 2.0f) == 2.0f);
    CHECK(follow(-3.0f, 2.0f) == -2.0f);
    CHECK(follow(1.0f, 2.0f) == 1.0f);
    CHECK(reach(0.0f) == kMinReach);
    CHECK(reach(7.0f) == 7.0f);
    const float zero[3] = {};
    CHECK(restLift(zero, zero) == 0.0f);            // surfaces agree: byte-identical lift
    const float under[1] = {-4.0f}, resting[1] = {0.0f};
    CHECK(restLift(under, resting) == -4.0f);       // root over a bump: the body lowers onto the ground under its low point
    const float offset[3] = {-4.0f, 3.0f, 0.5f}, height[3] = {0.0f, 1.0f, 2.5f};
    CHECK(restLift(offset, height) == 2.0f);        // only the bump under the point 1 above the resting one penetrates (3 - 1)
    const float high[2] = {0.0f, 3.0f}, higher[2] = {0.0f, 9.0f};
    CHECK(restLift(high, higher) == 0.0f);          // a high contact over a bump stays clear: no lift
    CHECK(restLift({}, {}) == 0.0f);
}

TEST_CASE("imported grounding: a stock rig without imported soles stays byte-identical") {
    std::vector<glm::mat4> pose{glm::mat4(2)};
    const auto original = pose;
    mc2ground::solve({}, pose);
    CHECK(pose == original);
}

namespace {
Choice pick(int gesture, Phase& ph, float speed = 0.0f, bool destroyed = false, bool finished = false,
            const char* active = "atlas_moveCoreIdle") {
    return select(gesture, speed, 0.0f, 0, destroyed, finished, active, ph);
}
}

TEST_CASE("clip state: get-up plays the get-up clip once, not the knockdown") {
    Phase ph;
    const Choice c = pick(kGestureGetUp, ph);
    CHECK(std::string(c.clip) == "atlas_downedGetup");
    CHECK(c.mode == Mode::Once);
    CHECK(c.immediate);
    CHECK(std::string(pick(kGestureRollover, ph).clip) == "atlas_downedGetup");
}

TEST_CASE("clip state: falls, hits and deaths are one-shot; prone holds the downed or death idle") {
    Phase ph;
    CHECK(pick(kGestureFallForward, ph).mode == Mode::Once);
    CHECK(std::string(pick(kGestureFallForward, ph).clip) == "atlas_hitReactKnockdownInpl");
    CHECK(std::string(pick(kGestureFallBackward, ph, 0, true).clip) == "atlas_deathKnockdown");
    CHECK(pick(kGestureHitLeft, ph).mode == Mode::Once);
    CHECK(std::string(pick(kGestureHitLeft, ph).clip) == "atlas_hitReactLgtLeft");
    CHECK(std::string(pick(kGestureFallenForward, ph).clip) == "atlas_downedIdle");
    CHECK(std::string(pick(kGestureFallenBackward, ph, 0, true).clip) == "atlas_deathIdle");
}

TEST_CASE("clip state: limps use the directional limp clips with stride matching") {
    Phase ph;
    Choice l = pick(kGestureLimpLeft, ph, 6.0f);
    CHECK(std::string(l.clip) == "atlas_moveCoreWalkLimpFwdLeft");
    CHECK(l.locomotion);
    CHECK(std::string(pick(kGestureLimpRight, ph, 6.0f).clip) == "atlas_moveCoreWalkLimpFwdRight");
}

TEST_CASE("clip state: a jump is start -> airborne idle -> land") {
    Phase ph;
    pick(kGestureWalk, ph, 10.0f);
    Choice c = pick(kGestureJump, ph);
    CHECK(std::string(c.clip) == "atlas_moveJumpUpStart");
    CHECK(c.mode == Mode::Once);
    c = pick(kGestureJump, ph, 0, false, false, "atlas_moveJumpUpStart");     // start still playing
    CHECK(std::string(c.clip) == "atlas_moveJumpUpStart");
    c = pick(kGestureJump, ph, 0, false, true, "atlas_moveJumpUpStart");      // start finished
    CHECK(std::string(c.clip) == "atlas_moveJumpUpIdle");
    CHECK(c.mode == Mode::Loop);
    c = pick(2 /*Stand*/, ph, 0, false, false, "atlas_moveJumpUpIdle");        // touched down
    CHECK(std::string(c.clip) == "atlas_moveJumpDownLand");
    CHECK(c.mode == Mode::Once);
    c = pick(2, ph, 0, false, false, "atlas_moveJumpDownLand");                // landing plays out
    CHECK(std::string(c.clip) == "atlas_moveJumpDownLand");
    c = pick(2, ph, 0, false, true, "atlas_moveJumpDownLand");                 // then locomotion
    CHECK(std::string(c.clip) == "atlas_moveCoreIdle");
}

TEST_CASE("clip state: locomotion picks walk/run/reverse and turn-in-place") {
    Phase ph;
    CHECK(std::string(pick(kGestureWalk, ph, 10.0f).clip) == "atlas_moveCoreWalkFwd");
    CHECK(std::string(pick(kGestureRun, ph, 20.0f).clip) == "atlas_moveCoreRunFwd");
    CHECK(std::string(pick(kGestureReverse, ph, 8.0f).clip) == "atlas_moveCoreWalkBwd");
    CHECK_FALSE(pick(kGestureWalk, ph, 10.0f).immediate);
    CHECK(std::string(select(2, 0.0f, 30.0f, 3, false, false, "atlas_moveCoreIdle", ph).clip) == "atlas_moveCoreTurnLeftIdle");
}

TEST_CASE("clip state: stride matching removes planted-foot drift across speeds") {
    const float clipStride = 9.5f;   // planted-foot speed of the walk clip at rate 1
    for (float speed : {4.0f, 8.0f, 9.5f, 12.0f, 16.0f}) {
        CHECK(footDrift(speed, clipStride) == doctest::Approx(0.0f).epsilon(1e-4));
        CHECK(strideRate(speed, clipStride) == doctest::Approx(speed / clipStride));
    }
    // Unmatched playback (rate 1) would slide by |speed - stride|; the clamp bounds extremes.
    CHECK(strideRate(0.0f, clipStride) == doctest::Approx(kStrideRateMin));
    CHECK(strideRate(1000.0f, clipStride) == doctest::Approx(kStrideRateMax));
    // Light-chassis run: 155 u/s ground speed on a 60 u/s clip is 2.6x and must stay planted (was clamped at 2x).
    CHECK(footDrift(155.0f, 60.0f) == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(strideRate(5.0f, 0.0f) == doctest::Approx(1.0f));
}

TEST_CASE("clip state: park and power transitions have their own clips") {
    Phase ph;
    CHECK(std::string(pick(kGesturePark, ph).clip) == "atlas_shutdownIdle");
    CHECK(pick(kGesturePark, ph).mode == Mode::Loop);
    CHECK(std::string(pick(kGestureStandToPark, ph).clip) == "atlas_shutdownPwroff");
    CHECK(std::string(pick(kGestureParkToStand, ph).clip) == "atlas_shutdownPwron");
    CHECK(pick(kGestureStandToPark, ph).mode == Mode::Once);
    CHECK(pick(kGestureParkToStand, ph).mode == Mode::Once);
}

TEST_CASE("clip state: destroyed non-fall gestures hold death idle") {
    for (int gesture = 0; gesture <= 24; ++gesture) {
        if (gesture == kGestureFallForward || gesture == kGestureFallBackward) continue;
        Phase ph;
        const auto c = pick(gesture, ph, 20, true);
        CHECK(std::string(c.clip) == "atlas_deathIdle");
        CHECK(c.mode == Mode::Loop);
        CHECK(c.immediate);
    }
}

TEST_CASE("clip state: landing yields immediately above one unit per second") {
    Phase ph;
    pick(kGestureJump, ph);
    CHECK(std::string(pick(2, ph, 1).clip) == "atlas_moveJumpDownLand");
    CHECK(std::string(pick(kGestureRun, ph, 1.01f, false, false, "atlas_moveJumpDownLand").clip) == "atlas_moveCoreRunFwd");
    CHECK_FALSE(ph.landing);
}

TEST_CASE("clip state: one-shots fit stock gesture time with safe bounds") {
    for (auto clip : {"atlas_hitReactLgtFwd", "atlas_downedGetup", "atlas_hitReactKnockdownInpl", "atlas_shutdownPwron"}) {
        CHECK(onceRate(clip, 2, 30, 30) == 2);
        CHECK(onceRate(clip, 0.1f, 30, 30) == 0.5f);
        CHECK(onceRate(clip, 9, 30, 30) == 3);
        CHECK(onceRate(clip, 2, 0, 30) == 1);
        CHECK(onceRate(clip, 2, 30, 0) == 1);
    }
    CHECK(onceRate("atlas_moveJumpDownLand", 4, 0, 0) == 2);
}

TEST_CASE("clip state: sim gesture change replaces a one-shot with idle or walk") {
    // Dispatch coverage only: select ignores activeClipFinished. This does not prove
    // imported clips end on the idle pose, including pelvis roll and translation.
    // That owner 11-16 data regression needs external animation assets; the checked-in
    // BT2018 fixtures contain chassis/socket data, not sampled animation channels.
    for (int gesture : {kGestureHitFront, kGestureHitBack, kGestureHitLeft, kGestureHitRight,
                        kGestureParkToStand, kGestureGetUp, kGestureRollover}) {
        Phase phase;
        const auto shot = pick(gesture, phase);
        REQUIRE(shot.mode == Mode::Once);
        const auto idle = pick(2, phase, 0.0f, false, false, shot.clip);
        CHECK(std::string(idle.clip) == "atlas_moveCoreIdle");
        CHECK(idle.mode == Mode::Loop);
        CHECK_FALSE(idle.locomotion);
        const auto walk = pick(kGestureWalk, phase, 5.0f, false, false, shot.clip);
        CHECK(std::string(walk.clip) == "atlas_moveCoreWalkFwd");
        CHECK(walk.mode == Mode::Loop);
        CHECK(walk.locomotion);
    }
}

TEST_CASE("clip state: fades use longer prone transitions and advance outgoing clips") {
    CHECK(locomotionPhase(1.5f, 2.0f, 0.8f) == doctest::Approx(0.6f));
    CHECK(locomotionPhase(0.6f, 0.8f, 2.0f) == doctest::Approx(1.5f));
    CHECK(locomotionPhase(2.0f, 2.0f, 0.8f) == 0);
    CHECK(locomotionPhase(1.0f, 0, 0.8f) == 0);
    CHECK(fadeDuration("walk", "run") == 0.15f);
    for (auto prone : {"atlas_downedIdle", "atlas_downedGetup", "atlas_deathIdle", "atlas_deathKnockdown", "atlas_hitReactKnockdownInpl"}) {
        CHECK(fadeDuration("walk", prone) == 0.25f);
        CHECK(fadeDuration(prone, "walk") == 0.25f);
    }
    CHECK(advanceClipTime(0.5f, 0.1f, 2, 1, Mode::Loop) == doctest::Approx(0.7f));
    CHECK(advanceClipTime(0.9f, 0.1f, 2, 1, Mode::Loop) == doctest::Approx(0.1f));
    CHECK(advanceClipTime(0.9f, 0.1f, 2, 1, Mode::Once) == 1);
}

TEST_CASE("clip state: a forward gesture plays the forward clip nearest its declared speed") {
    // MW5 Mad Cat, world units/s: its WalkFwd amble covers 14.9, its RunFwd 77.7, and the pack has no sprint. MC2 declares
    // the Mad Cat at 12 m/s walking and 23 running (x 5.01 u/s), so the walk gesture played the amble at 4.03x.
    const std::map<std::string, float> mw5{{"atlas_moveCoreWalkFwd", 14.93f}, {"atlas_moveCoreRunFwd", 77.66f}};
    const auto speed = [&](std::string_view clip) {
        const auto it = mw5.find(std::string(clip));
        return it == mw5.end() ? 0.0f : it->second;
    };
    CHECK(nearestForwardClip("atlas_moveCoreWalkFwd", 60.12f, speed) == "atlas_moveCoreRunFwd");
    CHECK(nearestForwardClip("atlas_moveCoreRunFwd", 115.23f, speed) == "atlas_moveCoreRunFwd");
    // A pack whose clips carry their own gesture speeds (BT2018 Atlas: walk 40.4, run 78.8 u/s) keeps them.
    const std::map<std::string, float> bt{{"atlas_moveCoreWalkFwd", 40.4f}, {"atlas_moveCoreRunFwd", 78.8f}};
    const auto btSpeed = [&](std::string_view clip) {
        const auto it = bt.find(std::string(clip));
        return it == bt.end() ? 0.0f : it->second;
    };
    CHECK(nearestForwardClip("atlas_moveCoreWalkFwd", 39.2f, btSpeed) == "atlas_moveCoreWalkFwd");
    CHECK(nearestForwardClip("atlas_moveCoreRunFwd", 75.1f, btSpeed) == "atlas_moveCoreRunFwd");
    // A run clip 2.5x slow stays when nothing is within 3/2 of the declared speed; so does an unknown or unmeasured case.
    CHECK(nearestForwardClip("atlas_moveCoreRunFwd", 155.0f, btSpeed) == "atlas_moveCoreRunFwd");
    CHECK(nearestForwardClip("atlas_moveCoreWalkFwd", 0.0f, speed) == "atlas_moveCoreWalkFwd");
    CHECK(nearestForwardClip("atlas_moveCoreWalkFwd", 60.12f, [](std::string_view) { return 0.0f; }) == "atlas_moveCoreWalkFwd");
}

TEST_CASE("clip grounding: adopting a locomotion clip continues the stance under a resting foot") {
    // Alternating stances: each foot is down for 8 of 20 frames, sliding back a half unit a frame in the body's frame.
    mc2ground::PlantTrack track;
    const int n = 20;
    track.feet.resize(n); track.contact.resize(n);
    for (int f = 0; f < n; ++f) for (int side = 0; side < 2; ++side) {
        const int since = side == 0 ? f : (f + 10) % n;
        const bool down = since < 8;
        track.contact[f][side] = down;
        track.feet[f][side] = glm::vec3(side ? -2.0f : 2.0f, down ? 0.0f : 1.0f, down ? 3.0f - 0.5f * since : 9.0f);
    }
    const std::array<glm::vec3, 2> rest{glm::vec3(2.0f, 0.0f, 1.5f), glm::vec3(-2.0f, 0.0f, 1.5f)};
    const float phase = mc2ground::adoptionPhase(track, rest);
    CHECK(phase >= 0.0f);
    const size_t f = static_cast<size_t>(phase * n) % n;
    // The left foot keeps its stance where it stands (1.5 back, three frames in); the right one is mid-swing, so it lifts.
    CHECK(f == 3);
    CHECK(track.contact[f][0]);
    CHECK_FALSE(track.contact[f][1]);
    // A foot the track has down where the resting foot is not (a double-support frame) costs a step and loses.
    CHECK(mc2ground::adoptionPhase(mc2ground::PlantTrack{}, rest) < 0.0f);
}

TEST_CASE("clip state: world distance follows rendered chassis scale") {
    DistanceCurve curve{1, {0, 1, 2, 3, 4}};
    for (float scale : {0.5f, 2.0f, 4.0f}) {
        CHECK(curve.advanceWorld(0, scale, scale) == doctest::Approx(0.25f));
        CHECK(curve.advanceWorld(0.75f, scale * 2, scale) == doctest::Approx(0.25f));
        CHECK(curve.advanceWorld(0.25f, 0, scale) == doctest::Approx(0.25f));
    }
}

namespace anchor_test {
// A 16-frame cycle: the left foot is planted on frames 0-7 and swings 8-15, the right foot half a cycle behind. A
// planted foot slides back `step` a frame in the body's frame; a swinging foot comes forward over its swing and lifts.
mc2ground::PlantTrack walkTrack(float step) {
    mc2ground::PlantTrack track;
    const int n = 16;
    for (int f = 0; f < n; ++f) {
        std::array<glm::vec3, 2> feet;
        std::array<bool, 2> contact;
        for (int side = 0; side < 2; ++side) {
            const int k = (f + side * n / 2) % n;
            contact[side] = k <= 8;
            const float z = k <= 8 ? 4 * step - k * step : -4 * step + (k - 8) * step;
            feet[side] = glm::vec3(side ? -2.0f : 2.0f, k <= 8 ? 0.0f : 0.5f, 3 + z);
        }
        track.feet.push_back(feet);
        track.contact.push_back(contact);
        track.rotations.push_back({glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0)});
    }
    return track;
}
// The sim's body: it moves along its heading (travel read in its frame before the turn), then turns. World = body +
// yawBody(body-frame point, heading), heading in the sim's sign (the anchors turn by the opposite).
struct Body {
    glm::vec3 at{0.0f};
    float heading = 0.0f;
    glm::vec3 world(const glm::vec3& v) const { return at + mc2ground::yawBody(v, heading); }
    mc2ground::AnchorStep tick(const glm::vec3& travel, float dh) {
        at += mc2ground::yawBody(travel, heading);
        heading += dh;
        return {travel, -dh};
    }
};
}

TEST_CASE("clip grounding: a planted foot stays where it touched down through the body's travel and heading steps") {
    using namespace anchor_test;
    const float step = .25f;
    const auto track = walkTrack(step);
    // Grid corners at the tonnage turn rate (24 degrees a tick), a sidestep and speed changes: none of it may move a
    // planted foot in the world, at the ticks or at any draw between two of them.
    const float turns[] = {0, 0, 24, 21, 0, 0, -24, -24, -24, -18, 0, 5.5f, 0, 0, 24, 0, -7, 0, 0, 0};
    for (const float speed : {0.6f, 1.0f, 1.7f}) {
        INFO("speed ", speed);
        std::array<mc2ground::FootAnchor, 2> feet{};
        Body body;
        std::array<glm::vec3, 2> landed{};
        std::array<float, 2> facing{};
        int held = 0;
        for (int k = 0; k < 80; ++k) {
            const Body before = body;
            const glm::vec3 travel(k % 7 == 3 ? 0.05f : 0.0f, 0.0f, step * speed);
            const auto bodyStep = body.tick(travel, turns[k % 20]);
            const float phase = std::fmod((k + .5f) * speed / 16.0f, 1.0f);
            mc2ground::advanceAnchors(feet, track, phase, 1.0f, bodyStep, k > 0, true);
            for (int side = 0; side < 2; ++side) {
                if (!feet[side].held) {
                    landed[side] = body.world(feet[side].target);
                    facing[side] = body.heading + feet[side].yaw;
                    continue;
                }
                ++held;
                CHECK(glm::length(body.world(feet[side].target) - landed[side]) < 1e-4f);
                for (const float alpha : {.25f, .5f, .75f}) {
                    Body drawn = before;
                    drawn.at += (body.at - before.at) * alpha;
                    drawn.heading += (body.heading - before.heading) * alpha;
                    std::array<glm::vec3, 2> targets;
                    std::array<glm::quat, 2> rotations;
                    mc2ground::anchorTargets(feet, bodyStep, track, phase, 1.0f, alpha, targets, rotations);
                    CHECK(glm::length(drawn.world(targets[side]) - landed[side]) < 1e-4f);
                    // The planted foot keeps its world heading: it turns against the body by exactly what the body turned.
                    const glm::vec3 toe = drawn.world(targets[side] + rotations[side] * glm::vec3(0, 0, 1)) - drawn.world(targets[side]);
                    const glm::vec3 then = mc2ground::yawBody(glm::vec3(0, 0, 1), facing[side]);
                    CHECK(std::abs(toe.x - then.x) + std::abs(toe.z - then.z) < 2e-3f);
                }
            }
        }
        // Slow, a stance spans enough of the corners' turn that the foot steps rather than twist past kStepYaw.
        CHECK(held > 24);
    }
}

TEST_CASE("clip grounding: a lifted foot sheds its stance offset over the swing and lands on the clip's touchdown") {
    using namespace anchor_test;
    const float step = .25f;
    const auto track = walkTrack(step);
    std::array<mc2ground::FootAnchor, 2> feet{};
    Body body;
    float worstJump = 0;
    glm::vec3 last[2] = {};
    for (int k = 0; k < 64; ++k) {
        // A 24 degree corner every 16 ticks builds a large offset in each stance.
        const auto bodyStep = body.tick(glm::vec3(0, 0, step), k % 16 == 2 ? 24.0f : 0.0f);
        const float phase = std::fmod((k + .5f) / 16.0f, 1.0f);
        mc2ground::advanceAnchors(feet, track, phase, 1.0f, bodyStep, k > 0, true);
        const auto clip = track.sample(phase);
        for (int side = 0; side < 2; ++side) {
            const auto& a = feet[side];
            // A touchdown lands on the clip's own touchdown target: nothing carried over.
            if (a.event == mc2ground::FootAnchor::Event::Landed && k > 0)
                CHECK(glm::length(a.landed - track.sample(a.eventPhase)[side]) < 1e-5f);
            if (!a.down) CHECK(glm::length(a.target - clip[side]) <= glm::length(a.lift) + 1e-5f);
        }
        for (const float alpha : {.25f, .5f, .75f, 1.0f}) {
            std::array<glm::vec3, 2> targets;
            std::array<glm::quat, 2> rotations;
            const float drawPhase = std::fmod((k - 1 + alpha + .5f) / 16.0f + 1.0f, 1.0f);
            mc2ground::anchorTargets(feet, bodyStep, track, drawPhase, 1.0f, alpha, targets, rotations);
            Body drawn = body;
            drawn.at -= mc2ground::yawBody(glm::vec3(0, 0, step), body.heading - (k % 16 == 2 ? 24.0f : 0.0f)) * (1 - alpha);
            drawn.heading -= (k % 16 == 2 ? 24.0f : 0.0f) * (1 - alpha);
            for (int side = 0; side < 2; ++side) {
                const glm::vec3 world = drawn.world(targets[side]);
                if (k > 2) worstJump = std::max(worstJump, glm::length(glm::vec2(world.x - last[side].x, world.z - last[side].z)));
                last[side] = world;
            }
        }
    }
    // A swinging foot moves about twice the body (0.125 a quarter tick) plus what it sheds; a 24 degree offset dropped at
    // once would move it well over a unit.
    INFO("worst jump ", worstJump);
    CHECK(worstJump < .5f);
}

TEST_CASE("clip grounding: a clip change keeps a planted foot planted and a fresh lock takes the clip's own targets") {
    using namespace anchor_test;
    const auto walk = walkTrack(.25f), run = walkTrack(.4f);
    std::array<mc2ground::FootAnchor, 2> feet{};
    Body body;
    for (int k = 0; k < 3; ++k)
        mc2ground::advanceAnchors(feet, walk, (k + .5f) / 16.0f, 1.0f, body.tick(glm::vec3(0, 0, .25f), 10.0f), k > 0, true);
    REQUIRE(feet[0].held);
    const glm::vec3 landed = body.world(feet[0].target);
    // The switch: same stance on the new clip (gain 1.6), so the planted foot holds; its clip target moved away.
    const auto bodyStep = body.tick(glm::vec3(0, 0, .3f), -12.0f);
    mc2ground::advanceAnchors(feet, run, 3.5f / 16.0f, 1.6f, bodyStep, true, false);
    CHECK(feet[0].held);
    CHECK(glm::length(body.world(feet[0].target) - landed) < 1e-4f);
    CHECK(glm::length(feet[0].target - run.sample(3.5f / 16.0f, 1.6f)[0]) > .1f);
    // A lock that did not run at the last tick starts from the clip: no stale anchor.
    std::array<mc2ground::FootAnchor, 2> fresh = feet;
    mc2ground::advanceAnchors(fresh, run, 4.5f / 16.0f, 1.0f, body.tick(glm::vec3(0, 0, .3f), 30.0f), false, false);
    for (int side = 0; side < 2; ++side) {
        CHECK_FALSE(fresh[side].held);
        CHECK(glm::length(fresh[side].target - run.sample(4.5f / 16.0f)[side]) < 1e-5f);
    }
}

TEST_CASE("clip state: MW5 and BT2018 contact allowlists keep only measured passing pairs") {
    unsigned mw5Rows = 0, mw5Bits = 0, btRows = 0, btBits = 0;
    for (const auto& row : mc2ground::contactPasses) {
        unsigned bits = 0;
        for (unsigned i = 0; i < 5; ++i) bits += (row.gaits >> i) & 1u;
        if (row.chassis.starts_with("mw5_")) { ++mw5Rows; mw5Bits += bits; }
        else { ++btRows; btBits += bits; }
    }
    CHECK(mw5Rows == 48);
    CHECK(mw5Bits == 198);
    CHECK(btRows == 51);
    CHECK(btBits == 236);
    CHECK(mc2ground::contactCurveAllowed("tgl/mw5_kitfox.glb", "atlas_moveCoreRunFwd"));
    CHECK_FALSE(mc2ground::contactCurveAllowed("tgl/mw5_kitfox.glb", "atlas_moveCoreWalkLimpFwdRight"));
    CHECK_FALSE(mc2ground::contactCurveAllowed("tgl/mw5_atlas.glb", "atlas_moveCoreRunFwd"));
    CHECK_FALSE(mc2ground::contactCurveAllowed("tgl/mw5_archer.glb", "atlas_moveCoreRunFwd"));
    CHECK_FALSE(mc2ground::contactCurveAllowed("tgl/unknown.glb", "atlas_moveCoreWalkFwd"));
    CHECK(mc2ground::contactCurveAllowed("data/tgl/bt2018/atlas.glb", "atlas_moveCoreRunFwd"));
    CHECK(mc2ground::contactCurveAllowed("data/tgl/bt2018/hunchback.glb", "atlas_moveCoreWalkFwd"));
    CHECK_FALSE(mc2ground::contactCurveAllowed("data/tgl/bt2018/urbanmech.glb", "atlas_moveCoreWalkFwd"));
    CHECK(mc2ground::contactCurveAllowed("data/tgl/bt2018/urbanmech.glb", "atlas_moveCoreRunFwd"));
}

// Both feet's joint globals per 30 Hz sample, as the importer samples a pack without distanceCurves.
template<class Plan>
static std::vector<std::array<glm::vec3, 2>> footTrack(const Plan& plan, const mc2ground::Rig& rig,
                                                        const char* clip, float seconds) {
    const int frames = std::max(1, static_cast<int>(std::ceil(seconds * 30)));
    std::vector<std::array<glm::vec3, 2>> track(frames + 1);
    std::vector<mc2skel::GpuBone> bones;
    for (int f = 0; f <= frames; ++f) {
        REQUIRE(mc2skel::EvaluateClipGpuBones(plan, clip, f * seconds * 30.0f / frames, bones));
        for (int k = 0; k < 2; ++k)
            track[f][k] = glm::vec3(bones[rig.legs[k].foot].m[3], bones[rig.legs[k].foot].m[7], bones[rig.legs[k].foot].m[11]);
    }
    return track;
}

TEST_CASE("clip state: MW5 grounded stance drift at installed gesture speeds") {
    const char* root = std::getenv("MW5_TEST_TGL");
    if (!root) { WARN("set MW5_TEST_TGL to private installed pack"); return; }
    int chassis = 0, stanced = 0;   // stanced: clips with a stance to check (the drift CHECKs below are vacuous without one)
    std::vector<std::filesystem::directory_entry> assets;
    for (const auto& asset : std::filesystem::directory_iterator(root))
        if (asset.path().extension() == ".glb") assets.push_back(asset);
    std::stable_sort(assets.begin(), assets.end(), [](const auto& a, const auto& b) {
        return a.path().stem() == "mw5_kitfox" && b.path().stem() != "mw5_kitfox";
    });
    for (const auto& asset : assets) {
        auto package = asset.path(); package.replace_extension(".package.json");
        std::ifstream input(package); nlohmann::json pkg; input >> pkg;
        const float height = mc2mechscale::targetHeight(pkg.at("chassisId").get<std::string>());
        REQUIRE(height > 0);
        Assimp::Importer importer;
        const auto* scene = importer.ReadFile(asset.path().string(), 0);
        REQUIRE(scene != nullptr);
        float low = 1e30f, high = -1e30f;
        for (unsigned m = 0; m < scene->mNumMeshes; ++m)
            for (unsigned v = 0; v < scene->mMeshes[m]->mNumVertices; ++v) {
                const float y = scene->mMeshes[m]->mVertices[v].y;
                low = std::min(low, y); high = std::max(high, y);
            }
        const float scale = height / (high - low);
        auto ini = asset.path(); ini.replace_extension(".ini");
        // BT2018 packs keep their ini one directory up, prefixed with the pack's folder name.
        if (!std::filesystem::exists(ini))
            ini = asset.path().parent_path().parent_path() /
                (asset.path().parent_path().filename().string() + "_" + asset.path().stem().string() + ".ini");
        std::ifstream iniInput(ini);
        const std::string text((std::istreambuf_iterator<char>(iniInput)), {});
        std::vector<std::string> nodes;
        const auto visit = [&](const auto& self, const aiNode* node) -> void {
            nodes.push_back(node->mName.C_Str());
            for (unsigned i = 0; i < node->mNumChildren; ++i) self(self, node->mChildren[i]);
        };
        visit(visit, scene->mRootNode);
        // Only MW5 packs carry the measured contact table; BT packs take the contacts derived from their feet.
        const bool measured = std::find(nodes.begin(), nodes.end(), "mw5_forward") != nodes.end();
        const std::string family = measured ? "MW5" : "BT";
        const auto hasClip = [&](std::string_view clip) {
            for (unsigned a = 0; a < scene->mNumAnimations; ++a)
                if (clip == scene->mAnimations[a]->mName.C_Str()) return true;
            return false;
        };
        // As the engine: the plan and the rig know only the skin bones; leg roles resolve through the nodes.
        std::vector<std::string> names;
        std::vector<int> parents;
        std::vector<std::array<float, 16>> invBind;
        mc2skel::BuildSkeleton(scene, names, parents, invBind);
        const auto plan = mc2skel::BuildPlan(scene, names);
        const auto matrix = [](const mc2skel::GpuBone& b) {
            glm::mat4 m;
            for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) m[c][r] = b.m[r * 4 + c];
            return m;
        };
        std::vector<mc2skel::GpuBone> rest;
        mc2skel::EvaluateRestGpuBones(scene, names, rest);
        mc2ground::Rig rig; rig.floor = 1e30f;
        for (int side = 0; side < 2; ++side) {
            auto& leg = rig.legs[side];
            const std::string prefix = side ? "j_R" : "j_L";
            const auto carrier = mc2skel::carryingBones(*plan, prefix + "Foot");
            leg.thigh = mc2skel::carryingBones(*plan, prefix + "Thigh").bone;
            leg.calf = mc2skel::carryingBones(*plan, prefix + "Calf").bone;
            leg.foot = carrier.bone;
            REQUIRE(leg.foot >= 0);
            leg.restFoot = matrix(rest[leg.foot]);
            leg.children = carrier.below;
            for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
                const auto* mesh = scene->mMeshes[m];
                if (!mesh->mNumBones) continue;
                const int b = static_cast<int>(std::find(names.begin(), names.end(), mesh->mBones[0]->mName.C_Str()) - names.begin());
                if (b == names.size()) continue;
                if (b != leg.foot && std::find(leg.children.begin(), leg.children.end(), b) == leg.children.end()) continue;
                for (unsigned v = 0; v < mesh->mNumVertices; ++v) {
                    const auto p = mesh->mBones[0]->mOffsetMatrix * mesh->mVertices[v];
                    leg.sole.push_back({b, {p.x, p.y, p.z}});
                    rig.floor = std::min(rig.floor, (matrix(rest[b]) * glm::vec4(p.x, p.y, p.z, 1)).y);
                }
            }
            REQUIRE_FALSE(leg.sole.empty());
        }
        // The last entry is the engine's MW5 walk: the pack's run clip played at the walk speed (nearestForwardClip).
        for (const int variant : {0, 1, 2, 3, 4, 5}) {
            const int gesture = std::array{kGestureWalk, kGestureRun, kGestureReverse, kGestureLimpLeft, kGestureLimpRight, kGestureWalk}[variant];
            if (variant == 5 && !measured) continue;
            INFO(asset.path().stem().string(), " gesture=", gesture);
            std::smatch match;
            REQUIRE(std::regex_search(text, match, std::regex("\\[Gestures" + std::to_string(gesture) + "\\][\\s\\S]*?EndVel=([0-9.]+)")));
            const float speed = std::stof(match[1]);
            Phase phase;
            auto choice = select(gesture, speed, 0, 0, false, false, "", phase);
            REQUIRE(choice.locomotion);
            if (variant == 5) choice.clip = "atlas_moveCoreRunFwd";
            if (!hasClip(choice.clip)) {
                std::printf("%s_CONTACT %s %s reason=NO_CLIP\n", family.c_str(), asset.path().stem().string().c_str(), choice.clip);
                continue;
            }
            const bool refine = mc2ground::contactCurveAllowed(asset.path().string(), choice.clip);
            if (!measured && !refine) continue;   // as the engine: a BT pair outside the table keeps the stride-rate clock
            DistanceCurve curve;
            if (pkg.contains("distanceCurves") && pkg.at("distanceCurves").contains(choice.clip)) {
                std::istringstream encoded(pkg.at("distanceCurves").at(choice.clip).get<std::string>());
                encoded >> curve.duration;
                float d; while (encoded >> d) curve.distance.push_back(d);
            } else {
                // An installed pack carries no distanceCurves: the engine derives the travel from the feet.
                float seconds = 0;
                for (unsigned a = 0; a < scene->mNumAnimations; ++a)
                    if (std::string_view(choice.clip) == scene->mAnimations[a]->mName.C_Str()) {
                        const auto* an = scene->mAnimations[a];
                        seconds = static_cast<float>(an->mDuration / (an->mTicksPerSecond != 0.0 ? an->mTicksPerSecond : 1000.0));
                    }
                REQUIRE(seconds > 0);
                curve = mc2clip::footTravelCurve(footTrack(*plan, rig, choice.clip, seconds), seconds, gesture == kGestureReverse);
            }
            REQUIRE(curve.valid());
            std::vector<std::vector<glm::mat4>> poses;
            const auto samplePose = [&](float time) {
                std::vector<mc2skel::GpuBone> bones;
                mc2skel::EvaluateClipGpuBones(*plan, choice.clip, time * 30, bones);
                std::vector<glm::mat4> pose;
                for (const auto& bone : bones) pose.push_back(matrix(bone));
                return pose;
            };
            for (size_t f = 0; f < curve.distance.size(); ++f)
                poses.push_back(samplePose(float(f) * curve.duration / float(curve.distance.size() - 1)));
            const auto packageDistance = curve.distance;
            const auto plants = mc2ground::buildPlants(rig, poses, curve.distance, gesture == kGestureReverse, refine);
            if (!refine) CHECK(curve.distance == packageDistance);
            REQUIRE_FALSE(plants.feet.empty());
            if (std::getenv("MW5_TEST_DUMP")) for (size_t f = 0; f < plants.feet.size(); ++f)
                std::printf("PLANT %s f=%zu dist=%.3f cL=%d cR=%d L=%.3f,%.3f,%.3f R=%.3f,%.3f,%.3f\n", choice.clip, f, curve.distance[f], int(plants.contact[f][0]), int(plants.contact[f][1]), plants.feet[f][0].x, plants.feet[f][0].y, plants.feet[f][0].z, plants.feet[f][1].x, plants.feet[f][1].y, plants.feet[f][1].z);
            float time = 0, world = 0, peak = 0, maxVelocity = 0, reachError = 0, anyMiss = 0;
            double solveSeconds = 0;
            std::array<double, 600> solveSamples{};
            float drift[2] = {}, previousWorld[2][2] = {}, pop = 0;
            glm::vec2 previousAuthored[2] = {};
            int previousContact[2] = {-1, -1}, contactFrames = 0;
            int previousFrame = 0;
            // EndVel is metres a second; the engine moves a chassis worldUnitsPerMetre units per metre.
            const float dt = 1.0f / 60, moved = speed * mc2mechscale::worldUnitsPerMetre * dt;
            for (int f = 0; f < 600; ++f) {
                auto pose = samplePose(time);
                const auto targets = plants.sample(time / curve.duration);
                const auto rotations = plants.sampleRotations(time / curve.duration);
                const auto raw = pose;
                const auto started = std::chrono::steady_clock::now();
                mc2ground::solve(rig, pose, nullptr, &targets, &rotations);
                solveSamples[f] = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
                solveSeconds += solveSamples[f];
                const int frame = std::min(int(time / curve.duration * plants.feet.size()), int(plants.feet.size()) - 1);
                for (int k = 0; k < 2; ++k) {
                    const auto ankle = glm::vec3(pose[rig.legs[k].foot][3]);
                    const float x = ankle.x * scale, z = ankle.z * scale + world;
                    const bool contact = plants.contact[frame][k] && plants.contact[(frame + 1) % plants.feet.size()][k];
                    anyMiss = std::max(anyMiss, glm::length(ankle - targets[k]) * scale / mc2mechscale::worldUnitsPerMetre);
                    if (contact) {
                        const glm::vec2 error(ankle.x - targets[k].x, ankle.z - targets[k].z);
                        reachError = std::max(reachError, glm::length(error) * scale / mc2mechscale::worldUnitsPerMetre);
                    }
                    // A distance plateau can skip a complete swing in one tick.
                    // Those samples belong to different stances, even if both land.
                    bool sameStance = contact && previousContact[k] == 1;
                    for (int b = previousFrame; b != frame; b = (b + 1) % int(plants.feet.size()))
                        sameStance &= plants.contact[b][k];
                    if (sameStance) {
                        const float dx = x - previousWorld[k][0], dz = z - previousWorld[k][1];
                        const float step = std::sqrt(dx * dx + dz * dz) / mc2mechscale::worldUnitsPerMetre;
                        drift[k] += step; peak = std::max(peak, drift[k]);
                        maxVelocity = std::max(maxVelocity, step / dt); ++contactFrames;
                    } else drift[k] = 0;
                    // Swing and touchdown: how far one frame moves the drawn foot beyond what the authored clip moved it.
                    const glm::vec2 authoredNow(raw[rig.legs[k].foot][3].x * scale, raw[rig.legs[k].foot][3].z * scale + world);
                    if (f > 0) {
                        const glm::vec2 jump = glm::vec2(x - previousWorld[k][0], z - previousWorld[k][1]) - (authoredNow - previousAuthored[k]);
                        pop = std::max(pop, glm::length(jump) / mc2mechscale::worldUnitsPerMetre);
                    }
                    previousAuthored[k] = authoredNow;
                    previousWorld[k][0] = x; previousWorld[k][1] = z; previousContact[k] = contact ? 1 : 0;
                }
                previousFrame = frame;
                time = curve.advanceWorld(time, moved, scale);
                world += gesture == kGestureReverse ? -moved : moved;
            }
            // Before the fix an installed pack had no root travel: stride-matched rate, authored ankles, no lock.
            {
                std::vector<glm::vec3> authored[2];
                std::vector<mc2skel::GpuBone> bones;
                const int frames = static_cast<int>(curve.duration * 30.0f);
                for (int f = 0; f <= frames; ++f) {
                    mc2skel::EvaluateClipGpuBones(*plan, choice.clip, static_cast<float>(f), bones);
                    for (int k = 0; k < 2; ++k) {
                        const auto& m = bones[rig.legs[k].foot].m;
                        authored[k].push_back(glm::vec3(m[3], m[7], m[11]));
                    }
                }
                const auto stride = mc2clip::measureStride(authored, curve.duration);
                const float rate = mc2clip::strideRate(speed, stride.speed() * scale);
                // Distance-matched cadence at the installed gesture speed, in cycles a second and in authored rates.
                const float cadence = speed / (stride.speed() * scale * curve.duration);
                float t = 0, at = 0, worst = 0, slide[2] = {};
                glm::vec2 then[2] = {};
                int was[2] = {-1, -1};
                for (int f = 0; f < 600; ++f) {
                    const auto pose = samplePose(t);
                    const int frame = std::min(int(t / curve.duration * plants.feet.size()), int(plants.feet.size()) - 1);
                    for (int k = 0; k < 2; ++k) {
                        const glm::vec3 ankle(pose[rig.legs[k].foot][3]);
                        const glm::vec2 now(ankle.x * scale, ankle.z * scale + at);
                        const bool contact = plants.contact[frame][k] && plants.contact[(frame + 1) % plants.feet.size()][k];
                        if (contact && was[k] == 1) slide[k] += glm::length(now - then[k]) / mc2mechscale::worldUnitsPerMetre;
                        else slide[k] = 0;
                        worst = std::max(worst, slide[k]);
                        then[k] = now; was[k] = contact ? 1 : 0;
                    }
                    t = mc2clip::advanceClipTime(t, dt, rate, curve.duration, mc2clip::Mode::Loop);
                    at += gesture == kGestureReverse ? -moved : moved;
                }
                std::printf("%s_RATE %s %s stance_cm=%.3f rate=%.3f cadence_hz=%.3f authored_rate=%.2f\n", family.c_str(), asset.path().stem().string().c_str(),
                    choice.clip, worst * 100, rate, cadence, cadence * curve.duration);
            }
            std::printf("%s_CONTACT %s %s stance_cm=%.3f peak_cm_s=%.3f contact_frames=%d speed=%.3f reach_cm=%.3f pop_cm=%.1f miss_any_cm=%.1f\n",
                family.c_str(), asset.path().stem().string().c_str(), choice.clip, peak * 100, maxVelocity * 100, contactFrames, speed, reachError * 100, pop * 100, anyMiss * 100);
            const char* reason = !contactFrames ? "NO_MEASURABLE_CONTACT" : peak < .02f ? "PASS" :
                reachError > .0001f ? "REACH_CLAMP_RESIDUAL" : "PHASE_INTERPOLATION_DRIFT";
            // Keep the mean receipt, but use the median for the cost assertion:
            // compiler/merge-gate preemption is not time spent in this solver.
            std::sort(solveSamples.begin(), solveSamples.end());
            const double median20 = (solveSamples[299] + solveSamples[300]) * .5 * 1000 * 20;
            std::printf("%s_LOCK %s %s solve20_ms=%.4f median20_ms=%.4f reason=%s\n", family.c_str(),
                asset.path().stem().string().c_str(), choice.clip, solveSeconds * 1000 * 20 / 600, median20, reason);
            // At the true world speed a short run stance can fall between two drawn frames: nothing to measure then.
            if (!contactFrames) std::printf("%s_NOSTANCE %s %s no stance spans two drawn frames\n", family.c_str(), asset.path().stem().string().c_str(), choice.clip);
            CHECK(peak < .02f);
            CHECK(median20 < .05);
            if (contactFrames) ++stanced;
        }
        ++chassis;
    }
    CHECK(chassis >= 48);
    CHECK(stanced > 0);
}

// imported-walk-1: the production tick (sampleActorClip), presentation (presentImportedAnimation and the draw clock)
// and draw-side lock (groundActorPose) on an installed pack, driven as the sim drives a mech: each tick it moves along
// its heading, then turns toward its path at the tonnage rate (720 deg/s, 24 degrees a tick) past a 5 degree deadband,
// and the draw shows it between the two ticks. Reports how far each planted foot moves in the world during a stance.
namespace imported_walk_harness {
using namespace imported_runtime_test;
glm::mat4 boneMatrix(const mc2skel::GpuBone& b) {
    glm::mat4 m;
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) m[c][r] = b.m[r * 4 + c];
    return m;
}
glm::vec3 yawed(glm::vec3 v, float degrees) {
    const float a = degrees * 3.14159265f / 180.0f;
    return glm::vec3(v.x * std::cos(a) + v.z * std::sin(a), v.y, -v.x * std::sin(a) + v.z * std::cos(a));
}
struct Pack {
    std::unique_ptr<Assimp::Importer> importer;
    ImportedAnimEntry e;
    std::string stem, family, ini;
};
// As the importer: rig from the skin bones carrying the leg nodes, travel curves from the feet, plants per the table.
bool load(const std::filesystem::path& glb, Pack& pack) {
    auto package = glb; package.replace_extension(".package.json");
    std::ifstream input(package);
    if (!input) return false;
    nlohmann::json pkg; input >> pkg;
    const float height = mc2mechscale::targetHeight(pkg.at("chassisId").get<std::string>());
    pack.importer = std::make_unique<Assimp::Importer>();
    const aiScene* scene = pack.importer->ReadFile(glb.string(), 0);
    if (!scene || height <= 0) return false;
    float low = 1e30f, high = -1e30f;
    for (unsigned m = 0; m < scene->mNumMeshes; ++m)
        for (unsigned v = 0; v < scene->mMeshes[m]->mNumVertices; ++v) {
            low = std::min(low, scene->mMeshes[m]->mVertices[v].y); high = std::max(high, scene->mMeshes[m]->mVertices[v].y);
        }
    auto& e = pack.e;
    e.scene = scene; e.scale = height / (high - low); e.sourcePath = glb.generic_string();
    pack.stem = glb.stem().string();
    auto ini = glb; ini.replace_extension(".ini");
    if (!std::filesystem::exists(ini))
        ini = glb.parent_path().parent_path() / (glb.parent_path().filename().string() + "_" + pack.stem + ".ini");
    std::ifstream iniInput(ini);
    pack.ini.assign(std::istreambuf_iterator<char>(iniInput), {});
    const bool measured = scene->mRootNode->FindNode("mw5_forward") != nullptr;
    pack.family = measured ? "MW5" : "BT";
    std::vector<int> parents;
    std::vector<std::array<float, 16>> invBind;
    mc2skel::BuildSkeleton(scene, e.names, parents, invBind);
    e.plan = mc2skel::BuildPlan(scene, e.names);
    std::vector<mc2skel::GpuBone> rest;
    mc2skel::EvaluateRestGpuBones(scene, e.names, rest);
    e.grounding.floor = 1e30f;
    for (int side = 0; side < 2; ++side) {
        auto& leg = e.grounding.legs[side];
        const std::string prefix = side ? "j_R" : "j_L";
        const auto carrier = mc2skel::carryingBones(*e.plan, prefix + "Foot");
        leg.thigh = mc2skel::carryingBones(*e.plan, prefix + "Thigh").bone;
        leg.calf = mc2skel::carryingBones(*e.plan, prefix + "Calf").bone;
        leg.foot = carrier.bone;
        if (leg.foot < 0 || leg.thigh < 0 || leg.calf < 0) return false;
        leg.restFoot = boneMatrix(rest[leg.foot]);
        leg.children = carrier.below;
        for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
            const auto* mesh = scene->mMeshes[m];
            if (!mesh->mNumBones) continue;
            const int b = static_cast<int>(std::find(e.names.begin(), e.names.end(), mesh->mBones[0]->mName.C_Str()) - e.names.begin());
            if (b == static_cast<int>(e.names.size())) continue;
            if (b != leg.foot && std::find(leg.children.begin(), leg.children.end(), b) == leg.children.end()) continue;
            for (unsigned v = 0; v < mesh->mNumVertices; ++v) {
                const auto p = mesh->mBones[0]->mOffsetMatrix * mesh->mVertices[v];
                leg.sole.push_back({b, {p.x, p.y, p.z}});
                e.grounding.floor = std::min(e.grounding.floor, (boneMatrix(rest[b]) * glm::vec4(p.x, p.y, p.z, 1)).y);
            }
        }
        if (leg.sole.empty()) return false;
    }
    buildImportedPlants(e, e.sourcePath);
    return true;
}
float endVel(const Pack& pack, int gesture) {
    std::smatch match;
    if (!std::regex_search(pack.ini, match, std::regex("\\[Gestures" + std::to_string(gesture) + "\\][\\s\\S]*?EndVel=([0-9.]+)"))) return 0;
    return std::stof(match[1]);
}
// One drive: the sim's path is a list of (ticks, gesture, speed factor, heading target) legs.
struct Leg { int ticks, gesture; float speedFactor, heading; };
struct Drift {
    float peak = 0, sum = 0, miss = 0;   // worst stance drift, sum of per-stance worst (world units); worst lock miss (clip units)
    int stances = 0, frames = 0, unlocked = 0;   // unlocked: draws of a gait clip with no plant track
    int steps = 0;      // forced steps (a held foot left its reach or turned too far)
    float skid = 0;     // worst ground travel of a forced step: foot moving between draws no higher than 1 cm over the ground
    std::string clips;
};
constexpr float kSimWorldUnitsPerMetre = 5.01f;   // terrain.cpp worldUnitsPerMeter: EndVel metres/s to sim world units/s
Drift drive(const Pack& pack, const std::vector<Leg>& legs, int warmup, std::FILE* trace = nullptr) {
    const auto& e = pack.e;
    ActorAnimState s;
    std::vector<mc2skel::GpuBone> globals;
    const float dt = 1.0f / 30;
    glm::vec3 body(0);   // the harness's world: x right, z forward at heading 0, heading turns body +z toward +x
    float heading = 0;
    Drift out;
    std::array<glm::vec3, 2> touchdown{}, previous{};
    std::array<bool, 2> planted{};
    std::array<float, 2> drawnPhase{};
    std::string drawnClip;
    std::array<float, 2> stance{};
    std::array<bool, 2> air{};
    std::array<float, 2> plantHeight{1e30f, 1e30f}, liftHeight{}, lastHeight{};
    // Each draw of a step: the higher of its and the last draw's ankle, and its ground travel (a move on the ground starts
    // and ends there; one between draws that land on either side of a lift is the swing).
    std::array<std::vector<std::pair<float, float>>, 2> stepMoves;
    int tick = 0;
    for (const Leg& leg : legs)
        for (int t = 0; t < leg.ticks; ++t, ++tick) {
            const float gestureSpeed = endVel(pack, leg.gesture) * kSimWorldUnitsPerMetre;
            const float speed = gestureSpeed * leg.speedFactor;
            const glm::vec3 bodyBefore = body;
            const float headingBefore = heading;
            // BattleMech::update: the move along the heading, then updateDynamics' turn.
            body += yawed(glm::vec3(0, 0, leg.gesture == kGestureReverse ? -speed * dt : speed * dt), heading);
            float rel = std::fmod(leg.heading - heading + 540.0f, 360.0f) - 180.0f;
            if (std::abs(rel) > 5.0f) heading += std::clamp(rel, -24.0f, 24.0f);
            mc2mechanim::MechMotion motion;
            motion.gestureId = leg.gesture; motion.gestureSpeed = gestureSpeed;
            motion.px = body.x; motion.py = -body.z;   // MC2 ground plane: forward (sin h, -cos h)
            motion.legHeadingDeg = heading;
            const mc2::sim::ImportedAnimState before = s;
            REQUIRE(sampleActorClip(e, s, dt, motion, globals, true));
            for (int sub = 1; sub <= 4; ++sub) {
                const float alpha = sub / 4.0f;
                ActorAnimState draw = s;
                mc2::sim::ImportedAnimState presented = s;
                mc2::sim::presentImportedAnimation(before, presented, alpha);
                static_cast<mc2::sim::ImportedAnimState&>(draw) = presented;
                if (draw.presentTravel)
                    if (const auto curve = e.distanceCurves.find(draw.activeClip); curve != e.distanceCurves.end())
                        draw.clipTimeSec = std::get<1>(*curve).advanceWorld(draw.previousTickClipTimeSec, draw.presentAlpha * draw.travelStep, e.scale);
                std::vector<mc2skel::GpuBone> bones;
                auto twist = e.torsoTwist; twist.degrees = 0;
                REQUIRE(mc2skel::EvaluateActorClipGpuBones(*e.plan, draw, bones, &twist));
                groundActorPose(e, draw, bones, 0, nullptr);
                if (tick < warmup) continue;
                const glm::vec3 drawnBody = bodyBefore + (body - bodyBefore) * alpha;
                const float drawnHeading = headingBefore + (std::fmod(heading - headingBefore + 540.0f, 360.0f) - 180.0f) * alpha;
                const auto track = e.plants.find(draw.activeClip);
                const bool lock = draw.locomotion && track != e.plants.end() && !std::get<1>(*track).feet.empty();
                if (!lock) ++out.unlocked;
                if (const auto name = draw.activeClip.substr(std::min<size_t>(14, draw.activeClip.size())) + "/"; out.clips.find(name) == std::string::npos) out.clips += name;
                for (int side = 0; side < 2; ++side) {
                    const auto& m = bones[e.grounding.legs[side].foot].m;
                    glm::vec3 world = drawnBody + yawed(glm::vec3(m[3], m[7], m[11]) * e.scale, drawnHeading);
                    world.y = 0;
                    bool down = false, lifted = false, stepping = false;
                    const float phase = draw.clipTimeSec / draw.durationSec;
                    if (lock) {
                        const auto& plants = std::get<1>(*track);
                        // A forced step lifts the foot out of the clip's stance: it may move only while it is in the air.
                        stepping = mc2ground::steppingAt(draw.anchors[side], phase);
                        down = plants.stanceAt(phase, side) && !stepping;
                        // A swing of a frame or two can fall between two draws: the clip lifted the foot, a new stance.
                        lifted = planted[side] && drawnClip == draw.activeClip &&
                                 mc2ground::stanceBoundary(plants, drawnPhase[side], phase, side, false) >= 0.0f;
                    }
                    drawnPhase[side] = phase;
                    const float height = m[7] * e.scale;
                    if (stepping) {
                        if (!air[side]) { ++out.steps; stepMoves[side].clear(); liftHeight[side] = lastHeight[side]; }
                        if (plantHeight[side] < 1e29f)
                            stepMoves[side].push_back({std::max(height, lastHeight[side]), glm::length(world - previous[side])});
                    } else {
                        if (air[side]) {
                            // The ground under a step is the lowest of any stance's ankle (a rolling foot raises the ankle
                            // late), where it lifted and where it ended.
                            const float ground = std::min({plantHeight[side], liftHeight[side], height});
                            float slid = 0;
                            for (const auto& [h, move] : stepMoves[side])
                                if (h - ground < 0.01f * mc2mechscale::worldUnitsPerMetre) slid += move;
                            out.skid = std::max(out.skid, slid);
                        }
                        if (down) plantHeight[side] = std::min(plantHeight[side], height);
                    }
                    air[side] = stepping;
                    lastHeight[side] = height;
                    if (down && planted[side] && !lifted) {
                        stance[side] = std::max(stance[side], glm::length(world - touchdown[side]));
                        out.miss = std::max(out.miss, draw.anchorMiss[side]);
                        ++out.frames;
                    } else {
                        if (planted[side]) {
                            out.peak = std::max(out.peak, stance[side]); out.sum += stance[side]; ++out.stances;
                        }
                        touchdown[side] = world; stance[side] = 0;
                    }
                    if (trace) {
                        const auto& a = draw.anchors[side];
                        std::fprintf(trace, "%d %.2f %d %s %.4f %d %.3f %.3f %.3f %.3f %d %.3f ev=%d@%.4f/%.2f off=%.4f held=%d prev=%.4f lift=%.4f+%.4f step=%d\n",
                            tick, alpha, side, draw.activeClip.c_str(), phase, int(down), world.x, world.z, heading, draw.anchorMiss[side] * e.scale,
                            int(stepping), height, int(a.event), a.eventPhase, a.eventAlpha, a.offPhase, int(a.held), a.previousPhase,
                            a.liftPhase, a.liftSpan, int(a.stepping));
                    }
                    previous[side] = world; planted[side] = down;
                    if (side == 1) drawnClip = draw.activeClip;
                }
            }
        }
    return out;
}
}

TEST_CASE("imported walk: planted feet stay put through the game's speeds and heading steps on installed packs") {
    using namespace imported_walk_harness;
    std::vector<std::filesystem::path> roots;
    for (const char* env : {"MW5_TEST_TGL", "BT2018_TEST_TGL"})
        if (const char* root = std::getenv(env)) roots.push_back(root);
    if (roots.empty()) { WARN("set MW5_TEST_TGL / BT2018_TEST_TGL to installed packs"); return; }
    const char* only = std::getenv("IMPORTED_WALK_ONLY");
    const float cm = 100.0f / mc2mechscale::worldUnitsPerMetre;
    int packs = 0, rows = 0, unlocked = 0;
    float worst = 0;
    for (const auto& root : roots) {
        std::vector<std::filesystem::path> glbs;
        for (const auto& asset : std::filesystem::directory_iterator(root))
            if (asset.path().extension() == ".glb") glbs.push_back(asset.path());
        std::sort(glbs.begin(), glbs.end());
        for (const auto& glb : glbs) {
            if (only && glb.stem().string().find(only) == std::string::npos) continue;
            Pack pack;
            if (!load(glb, pack)) continue;
            ++packs;
            // Straight at speeds inside the gait's band, where a held foot never needs to step; a grid path with 45 and
            // 90 degree corners, where the sim pivots the legs 24 degrees a tick and a held foot steps when it would
            // leave its leg's reach or turn too far; and a walk-run switch, whose clip changes and fades move the reach.
            // All: planted feet within 2 cm, and a forced step moves the foot only while it is lifted.
            struct Scenario { const char* name; std::vector<Leg> legs; bool straight; };
            std::vector<Scenario> scenarios;
            for (int gesture : {kGestureWalk, kGestureRun})
                for (float k : {0.6f, 0.8f, 1.0f})
                    scenarios.push_back({gesture == kGestureWalk ? (k == 1.0f ? "walk1.0" : k == 0.8f ? "walk0.8" : "walk0.6")
                                                                 : (k == 1.0f ? "run1.0" : k == 0.8f ? "run0.8" : "run0.6"),
                                         {{240, gesture, k, 0}}, true});
            for (int gesture : {kGestureWalk, kGestureRun})
                scenarios.push_back({gesture == kGestureWalk ? "walk-corners" : "run-corners",
                    {{60, gesture, 1, 0}, {40, gesture, 1, 45}, {40, gesture, 1, 90}, {40, gesture, 1, 45},
                     {40, gesture, 1, -45}, {40, gesture, 1, 45}, {40, gesture, 1, 45}}, false});
            scenarios.push_back({"walk-run", {{90, kGestureWalk, 1, 0}, {90, kGestureRun, 1, 0}, {90, kGestureWalk, 1, 0}}, false});
            scenarios.push_back({"run-reverse", {{80, kGestureRun, 1, 0}, {80, kGestureRun, 1, 180}, {60, kGestureRun, 1, 60}}, false});
            for (const auto& scenario : scenarios) {
                if (endVel(pack, scenario.legs[0].gesture) <= 0) continue;
                std::FILE* trace = nullptr;
                if (const char* dump = std::getenv("IMPORTED_WALK_TRACE"); dump && only)
                    trace = std::fopen((std::string(dump) + "/" + pack.stem + "_" + scenario.name + ".txt").c_str(), "w");
                const Drift d = drive(pack, scenario.legs, 60, trace);
                if (trace) std::fclose(trace);
                std::printf("IMPWALK %s %s %s clips=%s stances=%d frames=%d max_cm=%.2f mean_cm=%.2f miss_cm=%.1f steps=%d skid_cm=%.2f\n",
                    pack.family.c_str(), pack.stem.c_str(), scenario.name, d.clips.c_str(), d.stances, d.frames, d.peak * cm,
                    d.stances ? d.sum / d.stances * cm : 0.0f, d.miss * pack.e.scale * cm, d.steps, d.skid * cm);
                worst = std::max(worst, d.peak * cm);
                ++rows;
                INFO(pack.family, " ", pack.stem, " ", scenario.name);
                if (d.unlocked) ++unlocked;
                CHECK(d.unlocked == 0);   // every gait clip is held: one without a plant track would slide unmeasured
                CHECK(d.peak * cm <= 2.0f);
                CHECK(d.skid * cm <= 2.0f);
                if (scenario.straight) CHECK(d.steps == 0);
            }
        }
    }
    std::printf("IMPWALK_SUMMARY packs=%d bounded_rows=%d unlocked_rows=%d worst_cm=%.2f\n", packs, rows, unlocked, worst);
    CHECK(packs > 0);
}

TEST_CASE("clip state: BT2018 planted stride bone oracle") {
    // Optional external art, supplied by the lane's installed mod; never substituted by synthetic bones.
    const char* root = std::getenv("BT2018_TEST_TGL");
    if (!root) { WARN("BT2018 art unavailable: set BT2018_TEST_TGL to run the bone oracle"); return; }
    int chassis = 0;
    for (const auto& asset : std::filesystem::directory_iterator(root)) {
        if (asset.path().extension() != ".glb") continue;
        ++chassis;
        Assimp::Importer importer;
        const auto* scene = importer.ReadFile(asset.path().string(), 0);
        REQUIRE(scene != nullptr);
        for (const char* gait : {"atlas_moveCoreWalkFwd", "atlas_moveCoreRunFwd"}) {
        INFO(asset.path().stem().string(), " ", gait);
        const aiAnimation* clip = nullptr;
        for (unsigned i = 0; i < scene->mNumAnimations; ++i)
            if (scene->mAnimations[i]->mName == aiString(gait)) clip = scene->mAnimations[i];
        REQUIRE(clip != nullptr);
        const float duration = static_cast<float>(clip->mDuration / (clip->mTicksPerSecond ? clip->mTicksPerSecond : 1000));
        const auto plan = mc2skel::BuildPlan(scene, {"j_LFoot", "j_RFoot"});
        std::vector<aiVector3D> feet[2];
        std::vector<mc2skel::GpuBone> bones;
        for (int f = 0; f <= static_cast<int>(duration * 30); ++f) {
            REQUIRE(mc2skel::EvaluateClipGpuBones(*plan, gait, static_cast<float>(f), bones));
            for (int k = 0; k < 2; ++k) feet[k].push_back({bones[k].m[3], bones[k].m[7], bones[k].m[11]});
        }
        const auto stride = measureStride(feet, duration);
        REQUIRE(stride.planted > 0);
        // Mean contact displacement per second, independent of the range fallback.
        // Scale cancels in this ratio; exercise walk/run rates without changing sim speeds.
        for (float rate : {0.5f, 1.0f, 2.0f}) {
            const float speed = stride.planted * rate;
            const float slip = std::abs(speed - strideRate(speed, stride.speed()) * stride.planted) / speed;
            CHECK(slip < 0.05f);
        }
        std::printf("Stride oracle: %s %s planted=%.6f estimate=%.6f selected=%.6f local u/s\n",
            asset.path().stem().string().c_str(), gait, stride.planted, stride.estimate, stride.speed());
        }
    }
    CHECK(chassis >= 51);
}

TEST_CASE("clip state: digitigrade contact-joint stride guard") {
    // The lower j_Foot moves much faster than 2R/T: it is not the planted contact joint.
    std::vector<aiVector3D> feet[2] = {{{0, 0, 0}, {0, 0, -1}, {0, 0, -2}},
                                     {{0, 1, -2}, {0, 1, -1}, {0, 1, 0}}};
    const auto stride = measureStride(feet, 1);
    CHECK(stride.planted == doctest::Approx(30));
    CHECK(stride.estimate == doctest::Approx(4));
    CHECK(stride.speed() == stride.estimate);
    CHECK(StrideMeasurement{1, 0.49f}.speed() == 1);
    CHECK(StrideMeasurement{1, 0.5f}.speed() == 0.5f);
    CHECK(StrideMeasurement{1, 1.425f}.speed() == 1.425f); // Jenner run, short stance
    CHECK(StrideMeasurement{1, 2.0f}.speed() == 2.0f);
    CHECK(StrideMeasurement{1, 2.01f}.speed() == 1.0f);
}

TEST_CASE("clip state: leg roles resolve to the skin bones that carry their rig nodes (MW5 _DM0 rig)") {
    // root -> j_LThigh -> Knee_Left -> j_LCalf -> j_LFoot -> { Foot0_Left_DM0 (at the origin), toe (ahead) }
    aiScene scene;
    scene.mRootNode = new aiNode("Root");
    auto* thigh = new aiNode("j_LThigh"); auto* knee = new aiNode("Knee_Left");
    auto* calf = new aiNode("j_LCalf"); auto* foot = new aiNode("j_LFoot");
    auto* thighSkin = new aiNode("Thigh_Left_DM0"); auto* calfSkin = new aiNode("Calf_Left_DM0");
    auto* carrier = new aiNode("Foot0_Left_DM0"); auto* toe = new aiNode("ToeMiddle0_Left");
    toe->mTransformation.a4 = 0.3f;
    const auto link = [](aiNode* parent, std::initializer_list<aiNode*> children) {
        parent->mNumChildren = static_cast<unsigned>(children.size());
        parent->mChildren = new aiNode*[parent->mNumChildren];
        unsigned i = 0;
        for (aiNode* child : children) { parent->mChildren[i++] = child; child->mParent = parent; }
    };
    link(scene.mRootNode, {thigh}); link(thigh, {knee, thighSkin}); link(knee, {calf}); link(calf, {foot, calfSkin});
    link(foot, {carrier, toe});
    // An installed MW5 pack animates the j_ nodes and skins only the coincident _DM0 joints below them.
    const auto mw5 = mc2skel::BuildPlan(&scene, {"Thigh_Left_DM0", "Calf_Left_DM0", "Foot0_Left_DM0", "ToeMiddle0_Left"});
    const auto mw5Foot = mc2skel::carryingBones(*mw5, "j_LFoot");
    CHECK(mw5Foot.bone == 2);
    CHECK(mw5Foot.below == std::vector<int>{3});
    CHECK(mc2skel::carryingBones(*mw5, "j_LCalf").bone == 1);
    CHECK(mc2skel::carryingBones(*mw5, "j_LThigh").bone == 0);
    CHECK(mc2skel::carryingBones(*mw5, "j_LCalf").below == std::vector<int>{2, 3});
    CHECK(mc2skel::carryingBones(*mw5, "j_LAnkle").bone == -1);
    CHECK(mc2skel::carryingBones(*mw5, "j_LAnkle").below.empty());
    // A BT2018 rig skins the nodes themselves: the bone at the node, every bone below it follows.
    const auto bt = mc2skel::BuildPlan(&scene, {"j_LThigh", "j_LCalf", "j_LFoot", "ToeMiddle0_Left"});
    const auto btFoot = mc2skel::carryingBones(*bt, "j_LFoot");
    CHECK(btFoot.bone == 2);
    CHECK(btFoot.below == std::vector<int>{3});
    CHECK(mc2skel::carryingBones(*bt, "j_LThigh").bone == 0);
    CHECK(mc2skel::carryingBones(*bt, "j_LThigh").below == std::vector<int>{1, 2, 3});
}

TEST_CASE("clip state: a drawn locomotion clock follows the blended travel, not the blended clip time") {
    // Travel is not linear in clip time (a foot decelerating into toe-off covers little ground per second).
    DistanceCurve curve;
    curve.duration = 1.0f; curve.distance = {0.0f, 1.0f, 2.0f, 2.2f, 2.4f};
    mc2::sim::ImportedAnimState previous;
    previous.activeClip = "run"; previous.locomotion = true; previous.durationSec = 1; previous.clipTimeSec = 0.5f;
    auto current = previous;
    current.travelStep = 0.8f;
    current.clipTimeSec = curve.advance(previous.clipTimeSec, current.travelStep);
    auto draw = current;
    mc2::sim::presentImportedAnimation(previous, draw, 0.5f);
    REQUIRE(draw.presentTravel);
    const float timeAt = curve.advance(draw.previousTickClipTimeSec, draw.presentAlpha * draw.travelStep);
    CHECK(curve.advance(timeAt, 0.4f) == doctest::Approx(current.clipTimeSec));   // half the travel, then the other half
    CHECK(timeAt != doctest::Approx(0.5f * (previous.clipTimeSec + current.clipTimeSec)).epsilon(0.01));
}

TEST_CASE("clip state: presentation clocks follow root alpha without changing simulation") {
    mc2::sim::ImportedAnimState previous;
    previous.activeClip = "walk"; previous.durationSec = 1; previous.playRate = 2;
    previous.clipTimeSec = 0.98f;
    const float dt = 1.0f / 30;
    auto current = previous;
    current.clipTimeSec = advanceClipTime(previous.clipTimeSec, dt, current.playRate, 1, Mode::Loop);
    for (float alpha : {0.0f, 0.25f, 0.5f, 1.0f}) {
        auto draw = current;
        mc2::sim::presentImportedAnimation(previous, draw, alpha);
        CHECK(draw.clipTimeSec == doctest::Approx(advanceClipTime(previous.clipTimeSec, alpha * dt, 2, 1, Mode::Loop)));
    }
    CHECK(previous.clipTimeSec == 0.98f);
    auto draw = current;
    previous = current; // paused: identical published clocks stay frozen
    mc2::sim::presentImportedAnimation(previous, draw, 0.5f);
    CHECK(draw.clipTimeSec == current.clipTimeSec);
    previous.mode = current.mode = Mode::Once;
    previous.clipTimeSec = 0.99f; current.clipTimeSec = 1;
    previous.previousClip = current.previousClip = "outgoing";
    previous.previousClipTimeSec = 0.1f; current.previousClipTimeSec = 0.2f;
    previous.fadeTimeSec = 0.02f; current.fadeTimeSec = 0.04f;
    draw = current;
    mc2::sim::presentImportedAnimation(previous, draw, 0.5f);
    CHECK(draw.clipTimeSec == doctest::Approx(0.995f));
    CHECK(draw.previousClipTimeSec == doctest::Approx(0.15f));
    CHECK(draw.fadeTimeSec == doctest::Approx(0.03f));
    current.activeClip = "land"; current.clipTimeSec = 0;
    draw = current;
    mc2::sim::presentImportedAnimation(previous, draw, 0.5f);
    CHECK(draw.clipTimeSec == 0);
}

// Trigger: mc2foot::worldPoint (foot grounding visual-surface read). The engine matrix is row-vector: point * M.
TEST_CASE("foot grounding: worldPoint uses the row-vector shapeToWorld layout") {
    glm::mat4 m(1.0f);
    m[0][0] = 0; m[0][2] = 1; m[2][0] = -1; m[2][2] = 0;   // rotation part, glm m[column][row]
    m[0][3] = 10; m[1][3] = 2; m[2][3] = -3;               // translation in m[c][3], as buildTranslation writes it
    const float p[3] = {1, 0, 0};
    const glm::vec3 w = mc2foot::worldPoint(m, p);          // out[c] = dot((x,y,z,1), m[c])
    CHECK(w.x == doctest::Approx(10));
    CHECK(w.y == doctest::Approx(2));
    CHECK(w.z == doctest::Approx(-4));
}

// Pins only the inputs inside updateGeometry, not its scheduling. The caller in
// mech3d_update.cpp runs it for turn<3, GPU/inView visibility, or GestureJump.
// Off-screen non-jumping actors after turn 2 can therefore retain an older pose;
// this test does not claim that their grounding is refreshed every tick.
TEST_CASE("imported grounding: draw-side pose inputs do not read visibility or screen size") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/mclib/mech3d_geometry.cpp", std::ios::binary);
    REQUIRE(in.good());
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    const auto begin = text.find("void Mech3DAppearance::updateGeometry");
    REQUIRE(begin != std::string::npos);
    const auto end = text.find("ZoneScopedN(\"GameLogic.Mech3D.UpdateGeometry\")", begin);
    REQUIRE(end != std::string::npos);
    const std::string body = text.substr(begin, end - begin);
    CHECK(body.find("CopyImportedActorPose") != std::string::npos);
    for (const char* camera : {"readback_isActorVisibleLagged", "inView", "lowerRight", "upperLeft", "solveFeet"})
        CHECK_MESSAGE(body.find(camera) == std::string::npos, "grounding input: ", camera);
}

TEST_CASE("clip state: stride gain lengthens a short stride to the target cadence within the leg's reach") {
    // A 40 u cycle at a 120 u/s gesture locks to 3 Hz; the gain brings it to the target.
    const float gain = mc2clip::strideGain(120.0f, 40.0f, 5.0f);
    CHECK(gain == doctest::Approx(120.0f / (mc2clip::kTargetCadenceHz * 40.0f)));
    CHECK(120.0f / (gain * 40.0f) == doctest::Approx(mc2clip::kTargetCadenceHz));
    CHECK(mc2clip::strideGain(120.0f, 40.0f, 1.5f) == doctest::Approx(1.5f));   // the leg's reach caps it
    CHECK(mc2clip::strideGain(30.0f, 40.0f, 5.0f) == doctest::Approx(1.0f));    // a slow gait is never shortened
    CHECK(mc2clip::strideGain(120.0f, 40.0f, 1.0f) == doctest::Approx(1.0f));   // no headroom
    CHECK(mc2clip::strideGain(0.0f, 40.0f, 5.0f) == doctest::Approx(1.0f));
    CHECK(mc2clip::strideGain(120.0f, 0.0f, 5.0f) == doctest::Approx(1.0f));
}

TEST_CASE("clip state: a clip that pauses its feet reports its hold share") {
    mc2clip::DistanceCurve curve;
    curve.duration = 1.0f;
    curve.distance = {0, 1, 2, 2.001f, 2.002f, 3, 4};
    CHECK(curve.holdFraction() == doctest::Approx(2.0f / 6.0f));
    curve.distance = {0, 1, 2, 3, 4};
    CHECK(curve.holdFraction() == doctest::Approx(0.0f));
}

TEST_CASE("imported grounding: stride gain stretches a stance about the hip and keeps it planted") {
    mc2ground::PlantTrack track;
    track.pivotZ = {1.0f, 2.0f};
    CHECK(track.stretch(3.0f, 0, 2.0f) == doctest::Approx(5.0f));
    CHECK(track.stretch(5.0f, 1, 1.0f) == doctest::Approx(5.0f));
    // A planted foot slides back by D(phase) in the body's frame. With the clock advancing by travel / gain, the
    // stretched foot slides back by gain * D, which is the travel of the body: it stays put in the world.
    const float gain = 1.8f, anchor = 0.7f, travelPerPhase = 0.25f;
    for (float phase : {0.0f, 0.1f, 0.2f}) {
        const float foot = anchor - travelPerPhase * phase;
        const float worldTravel = gain * travelPerPhase * phase;
        CHECK(track.stretch(foot, 0, gain) + worldTravel == doctest::Approx(track.stretch(anchor, 0, gain)));
    }
}

TEST_CASE("clip state: cadence band picks the clip whose cadence is natural for the speed") {
    using namespace mc2clip;
    // Cycle lengths (world units): a short walk, a longer run, a long sprint. Leg scale 1, no gain headroom.
    const CadenceClip clips[3] = {{"walk", 40.0f, 1.0f, false}, {"run", 80.0f, 1.0f, false}, {"sprint", 140.0f, 1.0f, false}};
    CHECK(pickCadenceClip(clips, 0, 40.0f, 1.0f) == 0);    // 1.0 Hz walk
    CHECK(pickCadenceClip(clips, 0, 60.0f, 1.0f) == 0);    // 1.5 Hz walk, still inside the band
    CHECK(pickCadenceClip(clips, 0, 100.0f, 1.0f) == 1);   // walk would be 2.5 Hz: run (1.25 Hz)
    CHECK(pickCadenceClip(clips, 0, 250.0f, 1.0f) == 2);   // run would be 3.1 Hz: sprint (1.8 Hz)
    CHECK(pickCadenceClip(clips, 0, 900.0f, 1.0f) == 2);   // nothing fits: the last clip
    CHECK(pickCadenceClip(clips, 1, 40.0f, 1.0f) == 1);    // a run gesture starts at the run clip
    CHECK(!pickCadenceClip(clips, 0, 0.0f, 1.0f));
    // Short legs step quicker: the same speed stays on the walk clip at scale 1.4.
    CHECK(pickCadenceClip(clips, 0, 100.0f, 1.4f) == 0);
    // A hold-heavy clip is skipped; an absent clip is skipped.
    const CadenceClip held[3] = {{"walk", 40.0f, 1.0f, true}, {"run", 80.0f, 1.0f, false}, {"sprint", 0.0f, 1.0f, false}};
    CHECK(pickCadenceClip(held, 0, 40.0f, 1.0f) == 1);
    // Stride gain lowers the cadence: 120 u/s on a 40 u cycle is 3 Hz, 1.4 Hz at gain 2.14.
    const CadenceClip gained[3] = {{"walk", 40.0f, 3.0f, false}, {"run", 80.0f, 1.0f, false}, {"sprint", 0.0f, 1.0f, false}};
    CHECK(clipCadence(120.0f, gained[0]) == doctest::Approx(1.4f));
    CHECK(pickCadenceClip(gained, 0, 120.0f, 1.0f) == 0);
}

TEST_CASE("clip state: cadence band hysteresis does not flicker at a band edge") {
    using namespace mc2clip;
    const CadenceClip clips[3] = {{"walk", 40.0f, 1.0f, false}, {"run", 80.0f, 1.0f, false}, {"sprint", 140.0f, 1.0f, false}};
    // 74 u/s is 1.85 Hz on the walk clip: just past the 1.8 Hz edge. Fresh pick moves to run; staying on walk is kept.
    CHECK(pickCadenceClip(clips, 0, 74.0f, 1.0f) == 1);
    CHECK(pickCadenceClip(clips, 0, 74.0f, 1.0f, 0) == 0);
    // Wobbling across the edge never changes the pick once on a clip.
    std::optional<int> cur = 0;
    for (float speed : {70.0f, 74.0f, 71.0f, 76.0f, 72.0f}) cur = pickCadenceClip(clips, 0, speed, 1.0f, cur);
    CHECK(cur == 0);
    // Well past the widened band it does move (2.16 Hz at 86 u/s > 1.8 * 1.2).
    CHECK(pickCadenceClip(clips, 0, 90.0f, 1.0f, 0) == 1);
}

TEST_CASE("clip state: rate is speed over stride and the planted foot does not drift inside the bounds") {
    using namespace mc2clip;
    for (float stride : {30.0f, 55.0f, 90.0f})
        for (float speed : {0.5f * stride, stride, 2.0f * stride, 3.9f * stride}) {
            CHECK(strideRate(speed, stride) == doctest::Approx(speed / stride));
            CHECK(footDrift(speed, stride) == doctest::Approx(0.0f).epsilon(1e-4).scale(1.0));
        }
    CHECK(footDrift(5.0f * 30.0f, 30.0f) == doctest::Approx(30.0f));   // past the bound there is drift: the pick must change clips
    CHECK(cadenceLegScale(5.0f) == doctest::Approx(1.0f));
    CHECK(cadenceLegScale(2.5f) > 1.0f);
    CHECK(cadenceLegScale(20.0f) == doctest::Approx(0.7f));
}

TEST_CASE("a loop's feet follow slopes, its legs never stretch, and flat ground leaves the clip alone") {
    mc2ground::Rig rig;
    std::vector<glm::mat4> clip(6, glm::mat4(1.0f));
    const glm::vec3 at[6] = {{1, 10, 0}, {1, 5.4f, 1}, {1, 1, 2}, {-1, 10, 0}, {-1, 5.4f, 1}, {-1, 1, -2}};
    for (int b = 0; b < 6; ++b) clip[b][3] = glm::vec4(at[b], 1);
    for (int side = 0; side < 2; ++side) {
        auto& leg = rig.legs[side];
        leg.thigh = side * 3; leg.calf = leg.thigh + 1; leg.foot = leg.thigh + 2;
        for (float z : {-1.f, 1.f}) leg.sole.push_back({leg.foot, {0, -1, z}});
    }
    auto pose = clip;
    CHECK_FALSE(mc2ground::followGround(rig, pose, [](const glm::vec3&) { return 0.0f; }));
    CHECK(std::memcmp(pose.data(), clip.data(), sizeof(glm::mat4) * 6) == 0);
    for (float pitch : {.25f, -.25f, .6f}) {
        pose = clip;
        REQUIRE(mc2ground::followGround(rig, pose, [&](const glm::vec3& p) { return pitch * p.z; }));
        for (const auto& leg : rig.legs) {
            CHECK(glm::length(glm::vec3(pose[leg.calf][3] - pose[leg.thigh][3])) == doctest::Approx(glm::length(glm::vec3(clip[leg.calf][3] - clip[leg.thigh][3]))));
            CHECK(glm::length(glm::vec3(pose[leg.foot][3] - pose[leg.calf][3])) == doctest::Approx(glm::length(glm::vec3(clip[leg.foot][3] - clip[leg.calf][3]))));
            if (pitch < .5f) for (const auto& p : leg.sole) {
                const glm::vec4 w = pose[p.bone] * glm::vec4(p.local, 1);
                CHECK(std::abs(w.y - pitch * w.z) < .15f);
            }
        }
        CHECK(pose[0][3].y >= clip[0][3].y - mc2ground::kHipDrop * 10);
    }
}

namespace {
// A pelvis over two bent legs (thigh, calf, foot each; ankles 3 above the floor at 0, the legs long enough to reach it),
// one clip per entry: the pelvis plays the keys it is given, a clip without keys plays nothing.
using ClipKeys = std::vector<std::pair<const char*, std::vector<aiVectorKey>>>;
const std::vector<std::string> kLegBones = {"Pelvis", "LThigh", "LCalf", "j_LFoot", "RThigh", "RCalf", "j_RFoot"};
void legScene(aiScene& scene, const ClipKeys& clips) {
    const auto node = [](const char* name, float x, float y, float z, aiNode* parent) {
        auto* n = new aiNode(name);
        n->mTransformation.a4 = x; n->mTransformation.b4 = y; n->mTransformation.c4 = z;
        n->mParent = parent;
        return n;
    };
    scene.mRootNode = node("Pelvis", 0, 10, 0, nullptr);
    scene.mRootNode->mNumChildren = 2;
    scene.mRootNode->mChildren = new aiNode*[2];
    for (int side = 0; side < 2; ++side) {
        const char* const names[3] = {kLegBones[1 + 3 * side].c_str(), kLegBones[2 + 3 * side].c_str(), kLegBones[3 + 3 * side].c_str()};
        const float at[3][3] = {{side ? -1.0f : 1.0f, 0, 0}, {0, -3.5f, 3.5f}, {0, -3.5f, -3.5f}};
        aiNode* parent = nullptr;
        for (int k = 0; k < 3; ++k) {
            aiNode* n = node(names[k], at[k][0], at[k][1], at[k][2], parent ? parent : scene.mRootNode);
            if (parent) { parent->mNumChildren = 1; parent->mChildren = new aiNode*[1]{n}; }
            else scene.mRootNode->mChildren[side] = n;
            parent = n;
        }
    }
    scene.mNumAnimations = static_cast<unsigned>(clips.size());
    scene.mAnimations = new aiAnimation*[clips.size()];
    for (size_t i = 0; i < clips.size(); ++i) {
        auto* a = scene.mAnimations[i] = new aiAnimation;
        a->mName = clips[i].first; a->mDuration = a->mTicksPerSecond = 1;
        if (clips[i].second.empty()) continue;
        a->mNumChannels = 1; a->mChannels = new aiNodeAnim*[1]{new aiNodeAnim};
        auto& c = *a->mChannels[0];
        c.mNodeName = "Pelvis";
        c.mNumPositionKeys = static_cast<unsigned>(clips[i].second.size());
        c.mPositionKeys = new aiVectorKey[c.mNumPositionKeys];
        std::copy(clips[i].second.begin(), clips[i].second.end(), c.mPositionKeys);
    }
}
void standOn(imported_runtime_test::ImportedAnimEntry& e) {   // the soles of legScene, one below the ankle
    for (int side = 0; side < 2; ++side) {
        auto& leg = e.grounding.legs[side];
        leg.thigh = 1 + 3 * side; leg.calf = 2 + 3 * side; leg.foot = 3 + 3 * side;
        for (float z : {-1.f, 1.f}) leg.sole.push_back({leg.foot, {0, -1, z}});
    }
}
}

TEST_CASE("own-speed fallback measures the played pelvis motion") {
    using namespace imported_runtime_test;
    const auto sway = [](float from, float to) { return std::vector<aiVectorKey>{{0, {0, 10, from}}, {.5, {0, 10, to}}, {1, {0, 10, from}}}; };
    aiScene scene;
    legScene(scene, {{"atlas_moveCoreWalkFwd", sway(0, .75f)}, {"atlas_moveCoreWalkBwd", sway(.75f, 0)}, {"atlas_moveCoreRunFwd", {}}});
    ImportedAnimEntry e;
    e.scene = &scene; e.plan = mc2skel::BuildPlan(&scene, kLegBones);
    REQUIRE(e.plan != nullptr);
    // What the import measured on the pose with the pelvis held still (measureClipStrides).
    for (const char* clip : {"atlas_moveCoreWalkFwd", "atlas_moveCoreWalkBwd", "atlas_moveCoreRunFwd"}) e.strideSpeed[clip] = 2;
    measureCycles(e);
    const float played = 2 * .75f;   // both feet ride the pelvis
    CHECK(e.cycles.at("atlas_moveCoreWalkFwd").speed == doctest::Approx(played));
    CHECK(e.cycles.at("atlas_moveCoreWalkBwd").speed == doctest::Approx(played));
    CHECK(e.cycles.at("atlas_moveCoreRunFwd").speed == 2);   // nothing played: the import's number stays
    e.cycles.clear();
    e.strideSpeed.clear();   // an old pack whose rotations alone show no stance
    measureCycles(e);
    CHECK(e.cycles.at("atlas_moveCoreWalkFwd").speed == doctest::Approx(played));
    CHECK_FALSE(e.cycles.contains("atlas_moveCoreRunFwd"));
    e.cycles.clear();
    e.ownSpeed["atlas_moveCoreWalkFwd"] = 3;   // the pack's own number is not measured again
    measureCycles(e);
    CHECK(e.cycles.at("atlas_moveCoreWalkFwd").speed == 3);
    CHECK(e.cycles.at("atlas_moveCoreWalkBwd").speed == doctest::Approx(played));
}

namespace {
// One tick of the simulation and the pose drawn `alpha` of the way through it, in the order of CopyImportedActorPose.
std::vector<mc2skel::GpuBone> drawnAt(const imported_runtime_test::ImportedAnimEntry& e, const mc2::sim::ImportedAnimState& before,
                                      imported_runtime_test::ActorAnimState& s, float alpha) {
    using namespace imported_runtime_test;
    ActorAnimState draw = s;
    mc2::sim::presentImportedAnimation(before, draw, alpha);
    beginHold(draw);
    if (!poseLoop(e, draw, e.torsoTwist, nullptr)) {
        REQUIRE(solvedPose(e, draw, draw.lastGlobals, e.torsoTwist, nullptr));
        fadeLeftLoop(e, draw, e.torsoTwist, nullptr);
    }
    s.hold = draw.hold;   // the game keeps it with the drawn shape
    return draw.lastGlobals;
}
}

TEST_CASE("one mech through several gaits and a hit: no jump, and a gait that is over has no say") {
    using namespace imported_runtime_test;
    const std::vector<aiVectorKey> bob = {{0, {0, 10, 0}}, {.5, {0, 11, 0}}, {1, {0, 10, 0}}};
    aiScene scene;   // a pack that mixes both kinds: the walk has no pelvis motion, the run has
    legScene(scene, {{"atlas_moveCoreIdle", {}}, {"atlas_moveCoreWalkFwd", {}}, {"atlas_moveCoreRunFwd", bob}, {"atlas_hitReactLgtFwd", {}}});
    ImportedAnimEntry e;
    e.scene = &scene; e.plan = mc2skel::BuildPlan(&scene, kLegBones);
    REQUIRE(e.plan != nullptr);
    standOn(e);
    e.ownSpeed = {{"atlas_moveCoreWalkFwd", 4.0f}, {"atlas_moveCoreRunFwd", 8.0f}};
    measureCycles(e);
    ActorAnimState s;
    s.activeClip = "atlas_moveCoreIdle";
    mc2mechanim::MechMotion motion;
    std::vector<mc2skel::GpuBone> globals, last;
    struct Part { int gesture, ticks; float speed; };
    for (const Part& part : {Part{2, 10, 0}, {kGestureWalk, 30, 4}, {kGestureRun, 2, 8}, {kGestureHitFront, 10, 8}, {kGestureRun, 2, 8},
                             {kGestureWalk, 30, 4}, {kGestureRun, 30, 8}, {kGestureWalk, 2, 4}, {kGestureHitFront, 10, 4}, {kGestureRun, 30, 8},
                             {2, 10, 0}, {kGestureHitFront, 2, 0}, {kGestureFallForward, 10, 0}, {2, 12, 0}, {kGestureWalk, 6, 14}, {kGestureJump, 10, 14}}) {
        // From here the walk has a foot lock: both feet stay back in the world. The pack has no jump clip: the walk stays, its lock goes.
        if (part.ticks == 12) e.plants["atlas_moveCoreWalkFwd"] = {std::vector(2, std::array{glm::vec3(1, 1, 0), glm::vec3(-1, 1, 0)}),
            std::vector(2, std::array{true, true}), std::vector(2, std::array{glm::quat(1, 0, 0, 0), glm::quat(1, 0, 0, 0)})};
        motion.gestureId = part.gesture; motion.gestureSpeed = part.speed;
        for (int t = 0; t < part.ticks; ++t) {
            motion.py -= part.speed / 30;
            const mc2::sim::ImportedAnimState before = s;
            REQUIRE(sampleActorClip(e, s, 1.0f / 30, motion, globals, true));
            for (float alpha : {0.0f, 0.5f, 1.0f}) {
                const auto now = drawnAt(e, before, s, alpha);
                CAPTURE(part.gesture); CAPTURE(t); CAPTURE(alpha);
                // The slowest fade carries 2 units in 0.15 s; what a snap loses is those 2 units in one picture.
                for (size_t b = 0; b < now.size() && !last.empty(); ++b) CHECK(std::max(std::abs(now[b].m[7] - last[b].m[7]), std::abs(now[b].m[11] - last[b].m[11])) < 0.5f);
                last = now;
            }
        }
        if (part.ticks == 30) CHECK(last[0].m[7] - last[3].m[7] == doctest::Approx(7));   // the legs as made
        if (part.gesture == kGestureWalk && part.ticks == 30) CHECK(last[3].m[7] == doctest::Approx(1));   // the walk stands
    }
}

// ---- the all-mech check's pure measuring (tools/toy_scene/mech_check_measure.h) ----
#include "../../tools/toy_scene/mech_check_measure.h"
namespace {
// Two feet walking at 60 units/s for 60 pictures: each stands (h 0, moving back) for 30 and swings (z forward, height amp * arc) for 30.
void walkingFeet(std::vector<mc2check::FootSample> feet[2], float amp, int dwellFrom = 0, int dwellTo = 0) {
    for (int side = 0; side < 2; ++side) {
        feet[side].clear();
        for (int i = 0; i < 60; ++i) {
            const int k = (i + 30 * side) % 60;
            feet[side].push_back(k < 30 ? mc2check::FootSample{-float(k), 0.f}
                                        : mc2check::FootSample{-30.f + float(k - 30), k - 30 >= dwellFrom && k - 30 < dwellTo ? amp
                                                                                       : amp * std::sin(3.14159265f * float(k - 30) / 30)});
        }
    }
}
struct TPic { float z; struct { std::vector<float> sole[2]; } frame; };
std::vector<TPic> standingPics(float heel, float slide, float travel) {
    std::vector<TPic> pics;
    for (int k = 0; k < 12; ++k) {
        TPic p{travel * float(k), {}};
        for (int side = 0; side < 2; ++side) p.frame.sole[side] = {slide * float(k), 0, 0, slide * float(k), heel, 5};   // toe, heel
        pics.push_back(p);
    }
    return pics;
}
const auto kAt = [](const TPic& p, int side, size_t i) { return mc2check::P2{p.frame.sole[side][3 * i], p.frame.sole[side][3 * i + 2] + p.z}; };
mc2check::Contacts contactsOf(const std::vector<TPic>& pics, bool requireFlat) {
    return mc2check::trackContacts(pics, 0, pics.size() - 1, 1.f / 60, 6.f, 15.f, 100.f, requireFlat, kAt);
}
}  // namespace

TEST_CASE("mech check: swing penetration retains signed height")
{
    std::vector<mc2check::FootSample> feet[2];
    walkingFeet(feet, -20.f);   // both feet swing under the ground, at different phases
    const auto under = mc2check::measureSourceFeet(feet, 1.f / 60, 6.f, 1);
    CHECK(under.error.empty());
    CHECK(under.swingLow < -10.f);
    CHECK(under.own == doctest::Approx(60.f));
    walkingFeet(feet, -20.f, 6, 16);   // a short dwell under the ground is still swing
    const auto dwell = mc2check::measureSourceFeet(feet, 1.f / 60, 6.f, 1);
    CHECK(dwell.error.empty());
    CHECK(dwell.swingLow < -10.f);
    walkingFeet(feet, -20.f, 1, 30);   // a dwell longer than the stance: still swing, by its direction of travel
    const auto longer = mc2check::measureSourceFeet(feet, 1.f / 60, 6.f, 1);
    CHECK(longer.error.empty());
    CHECK(longer.swingLow < -10.f);
    CHECK(longer.own == doctest::Approx(60.f));
    for (int side = 0; side < 2; ++side) for (auto& f : feet[side]) f.z = -f.z;   // the same feet walking backward
    const auto reversed = mc2check::measureSourceFeet(feet, 1.f / 60, 6.f, -1);
    CHECK(reversed.error.empty());
    CHECK(reversed.swingLow < -10.f);
    CHECK_FALSE(mc2check::measureSourceFeet(feet, 1.f / 60, 6.f, 0).error.empty());
    walkingFeet(feet, 20.f);   // a valid swing above the ground
    const auto above = mc2check::measureSourceFeet(feet, 1.f / 60, 6.f, 1);
    CHECK(above.error.empty());
    CHECK(above.swingLow >= -1.f);
    for (int side = 0; side < 2; ++side) for (auto& f : feet[side]) f = {f.z, 0.f};   // no swing at all
    CHECK_FALSE(mc2check::measureSourceFeet(feet, 1.f / 60, 6.f, 1).error.empty());
}

TEST_CASE("mech check: missing flat contact is an error")
{
    CHECK_FALSE(contactsOf(standingPics(10.f, 0, 0), true).errors.empty());       // the toe stands, the heel is up: no flat contact
    CHECK(contactsOf(standingPics(10.f, 0, 0), true).slipFlat < 0);                // unavailable stays unavailable
    CHECK_FALSE(contactsOf(standingPics(1.f, 0, 100.f), true).errors.empty());     // the body runs on, the sole does not: all rejected
    const auto still = contactsOf(standingPics(1.f, 0, 0), true);
    CHECK(still.errors.empty());
    CHECK(still.slipFlat == doctest::Approx(0.0));
    CHECK(contactsOf(standingPics(1.f, 0.3f, 0), true).slipFlat > 2.0);           // a sliding flat foot is measured
    CHECK(contactsOf(standingPics(10.f, 0, 0), false).errors.empty());            // a run is judged by its push-off contact
}

TEST_CASE("mech check: a row that measured nothing or never set a foot down does not pass")
{
    const auto row = [](const char* name, const mc2check::Contacts& c) {
        return mc2check::ContactRow{name, c.slipFlat, c.slipPush, true, c.standing, c.touchdowns};
    };
    const auto none = contactsOf(standingPics(1.f, 0, 100.f), true);   // the body runs on, the sole does not: nothing stands
    CHECK_FALSE(none.standing);
    CHECK_FALSE(mc2check::requireContact({row("turn", none)}).empty());
    auto lifted = standingPics(1.f, 0, 0);   // one foot leaves the ground for a while and comes down again
    for (size_t k = 4; k < 8; ++k) lifted[k].frame.sole[0] = {0, 50, 0, 0, 50, 5};
    const auto stepped = contactsOf(lifted, true);
    const auto held = contactsOf(standingPics(1.f, 0, 0), true);   // both feet stand throughout
    CHECK(stepped.touchdowns > 0);
    CHECK(held.touchdowns == 0);
    CHECK(held.standing);
    CHECK(held.slipFlat == doctest::Approx(0.0));
    CHECK_FALSE(mc2check::requireContact({row("walk", held)}).empty());   // a walk that never sets a foot down
    CHECK(mc2check::requireContact({row("turn", held)}).empty());         // a turn may rest on both feet
    CHECK(mc2check::requireContact({row("walk", stepped)}).empty());      // contact with no slip, and a touchdown
}

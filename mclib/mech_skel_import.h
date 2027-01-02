// mech_skel_import.h — shared skeleton/FK importer math (MECH-IMPORT-HARNESS-1C).
//
// ONE math path for both the standalone harness and the in-game importer. If the
// harness `gpu-bones` output is green, the game receives the identical bone
// matrices, because both call THESE functions.
//
// Assimp types appear here (aiScene*) — this is an INTERNAL importer header,
// included only by assimp_importer.cpp (game) and mech_import_harness.cpp
// (tool). It must NEVER be included by TG headers (tgl.h/msl.h): the invariant
// "Assimp types do not leak into TG/engine headers" is preserved.
//
// Output is plain data (row-major float[16]) so callers convert to their own
// matrix/GpuMechBone type without depending on Assimp.
#pragma once

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct aiScene;  // fwd; full def only in the .cpp
namespace mc2::sim { struct ImportedAnimState; }

namespace mc2skel {

// Per-bone JOINT GLOBAL (FK world) matrix at a given pose. Row-major (matches
// Assimp aiMatrix4x4 memory order and the engine's GpuMechBone upload layout).
//
// NOTE: this is the joint global ONLY, not global*inverseBind. The BT2018 rig
// stores a different inverse-bind per mesh-part for the same bone (verified:
// 19/28 bones have 2 distinct offsets across skins), so inverse-bind cannot be
// folded into one per-bone matrix. The importer bakes each part's own offset
// into its vertices; runtime skin = GpuBone(joint) * (offset_part * vertex). For
// the GPU this is the standard skinning matrix once verts are in bone-local space.
struct GpuBone { float m[16]; };

// Ordered, de-duplicated set of bones referenced by any mesh in the scene.
// parentIndex[i] = index (into these same arrays) of the nearest ancestor that
// is also a skinning bone, or -1 if its parent chain leaves the bone set.
// inverseBind[i] = the bone's offset matrix (row-major).
void BuildSkeleton(const aiScene* scene,
                   std::vector<std::string>& boneNames,
                   std::vector<int>& parentIndex,
                   std::vector<std::array<float, 16>>& inverseBind);

// Evaluate `clip` at `frame` (interpreted at 30 fps) and return per-bone skin
// matrices parallel to `boneNames`. Bones not animated by the clip fall back to
// their rest (node default) transform. Returns false if the clip is missing.
// outTimeTicks/outDurTicks (optional) report the sampled time and clip length.
bool EvaluateClipGpuBones(const aiScene* scene,
                          std::string_view clip,
                          float frame,
                          const std::vector<std::string>& boneNames,
                          std::vector<GpuBone>& out,
                          double* outTimeTicks = nullptr,
                          double* outDurTicks = nullptr);

// Rest pose (no animation): per-bone joint-global from node default transforms,
// parallel to boneNames. Used for bind-pose-parity import (bake each part's own
// offset into its vertices, then world = restGlobal(bone) * (offset * vertex)).
void EvaluateRestGpuBones(const aiScene* scene,
                          const std::vector<std::string>& boneNames,
                          std::vector<GpuBone>& out);

// ---- Prebuilt plan (S3): node tree flattened once, bone->node and channel tables, so the
// per-frame path does no std::map / std::string work. Build one per imported skeleton (the plan
// borrows `scene` pointers: it must not outlive the scene). Output is identical to the
// scene-based overloads above, which build a throwaway plan per call.
struct SkelPlan;
std::shared_ptr<const SkelPlan> BuildPlan(const aiScene* scene, const std::vector<std::string>& boneNames);

// Owning plain-values description of a SkelPlan (PRECOOK-03 S3a parity oracle; not for game paths). Channel values
// are indices into scene->mAnimations[anim]->mChannels, -1 = none. The scene passed to BuildPlan must outlive the
// plan while it is described (channel pointers are mapped back to indices through the scene).
struct SkelPlanDesc {
    struct Node {
        std::string name;
        int parent = -1;
        std::array<float, 16> rest{};                 // row-major mTransformation
        float scl[3] = {}, rot[4] = {}, pos[3] = {};  // Decompose of rest; rot is w,x,y,z
    };
    std::vector<Node> nodes;
    std::vector<int> boneNode;
    std::vector<std::vector<int>> chanByNode;         // [anim][node]
    std::vector<std::pair<std::string, int>> animByName;  // sorted by name, first scene index wins
    float anchorX = 0.0f, anchorZ = 0.0f;
};
SkelPlanDesc DescribePlan(const SkelPlan& plan);

// Skin bones that carry a rig node's part. `bone` poses in the node's place: the skin bone at the node, else a skin
// bone one node below it that sits at the node's origin (an installed MW5 pack animates the j_LFoot node and skins
// Foot0_Left_DM0 there). `below` lists every other skin bone under the node. bone is -1 when there is none.
struct Carrier { int bone = -1; std::vector<int> below; };
Carrier carryingBones(const SkelPlan& plan, std::string_view node);

// The node tree a pose is composed over: parent per node (preorder, -1 for the root), the node of each emitted bone (-1 = none)
// and the root centring the bone output subtracts. Borrows the plan's tables.
struct NodeTree {
    const std::vector<int>* parent = nullptr;
    const std::vector<int>* boneNode = nullptr;
    float anchorX = 0.0f, anchorZ = 0.0f;
};
NodeTree DescribeTree(const SkelPlan& plan);

// Extra rotation in one node's local frame, after clip sampling, before FK.
struct LocalRotation {
    int node = -1;
    std::array<float, 3> axis{0.0f, 1.0f, 0.0f};
    float degrees = 0.0f;
    bool cycleMotion = false; // Draw only. Keep periodic root and hip translation.
};
LocalRotation ResolveTorsoTwist(const SkelPlan& plan);

// The MC2_MECH_IMPORT_FORCE_POSE diagnostic lives only in the scene-based overload.
bool EvaluateClipGpuBones(const SkelPlan& plan, std::string_view clip, float frame,
                          std::vector<GpuBone>& out,
                          double* outTimeTicks = nullptr, double* outDurTicks = nullptr,
                          const LocalRotation* extra = nullptr);

// Clip cross-fade: the local TRS of both clips is blended (lerp pos/scale, slerp+normalise rot)
// by weightB in [0,1] BEFORE the FK walk; joint globals do not interpolate, so this is the only
// correct place to blend. weightB<=0 is exactly clipA, >=1 exactly clipB. False if either clip
// is missing. A pure function of its arguments: the caller keeps the fade clock in its own state.
bool EvaluateClipBlendGpuBones(const SkelPlan& plan,
                               std::string_view clipA, float frameA,
                               std::string_view clipB, float frameB,
                               float weightB, std::vector<GpuBone>& out,
                               const LocalRotation* extra = nullptr,
                               const std::vector<std::array<float, 16>>* source = nullptr,
                               std::vector<std::array<float, 16>>* locals = nullptr);

// Preserve an interrupted fade before replacing activeClip. Snapshot locals exclude torso yaw.
void BeginActorClipFade(const SkelPlan& plan, mc2::sim::ImportedAnimState& state);
bool EvaluateActorClipGpuBones(const SkelPlan& plan, mc2::sim::ImportedAnimState& state,
                              std::vector<GpuBone>& out, const LocalRotation* extra = nullptr);

void EvaluateRestGpuBones(const SkelPlan& plan, std::vector<GpuBone>& out);

}  // namespace mc2skel

// rig_plan.h -- SkelPlan logical tables built from a plain-data Rig (PRECOOK-03 slice 3a).
//
// Same tables as mc2skel::SkelPlan (mclib/mech_skel_import.cpp BuildPlan), but owned: the plan keeps the
// shared_ptr<const Rig> and holds no pointers into an aiScene. Slice 3a is the TABLES; slice 3b adds the REST and single-CLIP
// evaluators below, including interrupted clip fades and per-node torso twist.
//
// Same-name semantics (as BuildPlan): LAST node with a name owns a bone; LAST channel with a name in a clip wins and
// binds EVERY node of that name; FIRST clip with a name wins on lookup. Channels are resolved here from the raw
// channel list, not copied from ClipRec::nodeChannel.
#pragma once
#include "mech_skel_import.h"
#include "skin_rig.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::skin {

struct NodeDefault {                 // aiMatrix4x4::Decompose of the node rest matrix
    float scl[3] = {1, 1, 1};
    float rot[4] = {1, 0, 0, 0};     // w,x,y,z
    float pos[3] = {0, 0, 0};
};

struct RigPlan {
    std::shared_ptr<const Rig> rig;                // owner of the data every table below was built from
    std::vector<int> parent;                       // per node, -1 for the root (preorder: parent < child)
    std::vector<std::array<float, 16>> rest;       // per node, row-major rest matrix
    std::vector<NodeDefault> nodeDefaults;         // per node
    std::vector<int> boneNode;                     // parallel to the boneNames given to BuildRigPlan; -1 = no node
    std::vector<std::vector<int>> chanByNode;      // [clip][node] -> index into rig->clips[clip].channels, -1 = none
    float anchorX = 0.0f, anchorZ = 0.0f;          // horizontal rest offset of the skeleton root

    std::optional<size_t> findClip(std::string_view name) const { return findClipIndex(*rig, name); }
};

// Returns nullptr for a missing or structurally invalid rig.
std::shared_ptr<const RigPlan> BuildRigPlan(std::shared_ptr<const Rig> rig, const std::vector<std::string>& boneNames);

mc2skel::Carrier carryingBones(const RigPlan& plan, std::string_view node);
mc2skel::LocalRotation ResolveTorsoTwist(const RigPlan& plan);

// Slice 3b evaluators: same output as mc2skel::EvaluateRestGpuBones / EvaluateClipGpuBones(SkelPlan) on the scene the
// rig was extracted from (bone-parity test in tests/unit/test_rig_plan.cpp), computed from RigPlan alone.
// Production's rotation-only retarget (rotationOnlyEnabled() is hard-wired true there) is the only mode: a channel
// supplies rotation only, the node keeps its default scale and position; a channel without rotation keys keeps the
// default rotation. Same clip clamp (frame/30*tps into [0,duration], tps 0 -> 1000), same anchor subtraction.
// The forced-pose diagnostic stays on the scene path. An unknown clip returns false and leaves out alone.
void EvaluateRigRestGpuBones(const RigPlan& plan, std::vector<mc2skel::GpuBone>& out);
bool EvaluateRigClipGpuBones(const RigPlan& plan, std::string_view clip, float frame, std::vector<mc2skel::GpuBone>& out,
                             double* outTimeTicks = nullptr, double* outDurTicks = nullptr,
                             const mc2skel::LocalRotation* extra = nullptr);

// Clip cross-fade, same contract as mc2skel::EvaluateClipBlendGpuBones: the local
// TRS of both clips blends (lerp pos/scale, slerp+normalise rot) by weightB BEFORE the FK walk. weightB<=0 is exactly
// clipA and >=1 exactly clipB (single-clip path, so only that clip must exist, as in the scene evaluator); in between,
// false and out untouched if either clip is unknown. A node with no channel in a clip contributes its rest TRS.
bool EvaluateRigClipBlendGpuBones(const RigPlan& plan, std::string_view clipA, float frameA, std::string_view clipB,
                                  float frameB, float weightB, std::vector<mc2skel::GpuBone>& out,
                                  const mc2skel::LocalRotation* extra = nullptr,
                                  const std::vector<std::array<float, 16>>* source = nullptr,
                                  std::vector<std::array<float, 16>>* locals = nullptr);
void BeginActorClipFade(const RigPlan& plan, mc2::sim::ImportedAnimState& state);
bool EvaluateActorClipGpuBones(const RigPlan& plan, mc2::sim::ImportedAnimState& state,
                             std::vector<mc2skel::GpuBone>& out,
                             const mc2skel::LocalRotation* extra = nullptr);

}  // namespace mc2::skin

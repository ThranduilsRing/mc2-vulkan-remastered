// rig_plan.h -- SkelPlan logical tables built from a plain-data Rig (PRECOOK-03 slice 3a).
//
// Same tables as mc2skel::SkelPlan (mclib/mech_skel_import.cpp BuildPlan), but owned: the plan keeps the
// shared_ptr<const Rig> and holds no pointers into an aiScene. Slice 3a covers the TABLES only; clip/blend/rest
// evaluators are slice 3b. Nothing in the game builds a RigPlan yet.
//
// Same-name semantics (as BuildPlan): LAST node with a name owns a bone; LAST channel with a name in a clip wins and
// binds EVERY node of that name; FIRST clip with a name wins on lookup. Channels are resolved here from the raw
// channel list, not copied from ClipRec::nodeChannel.
#pragma once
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

// Returns nullptr when rig is null. boneNames is the same list handed to mc2skel::BuildPlan.
std::shared_ptr<const RigPlan> BuildRigPlan(std::shared_ptr<const Rig> rig, const std::vector<std::string>& boneNames);

}  // namespace mc2::skin

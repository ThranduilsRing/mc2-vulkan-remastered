// rig_plan.cpp -- see rig_plan.h.
#include "rig_plan.h"

#include <assimp/matrix4x4.h>
#include <assimp/quaternion.h>
#include <assimp/vector3.h>

#include <cstring>
#include <map>

namespace mc2::skin {

namespace {
aiMatrix4x4 toMatrix(const std::array<float, 16>& m) {
    aiMatrix4x4 out;
    std::memcpy(&out.a1, m.data(), sizeof(float) * 16);
    return out;
}
}  // namespace

std::shared_ptr<const RigPlan> BuildRigPlan(std::shared_ptr<const Rig> rig, const std::vector<std::string>& boneNames) {
    if (!rig) return nullptr;
    auto p = std::make_shared<RigPlan>();
    p->rig = rig;
    const size_t n = rig->nodes.size();
    p->parent.resize(n);
    p->rest.resize(n);
    p->nodeDefaults.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const NodeRec& node = rig->nodes[i];
        p->parent[i] = node.parent;
        std::memcpy(p->rest[i].data(), node.rest16, sizeof node.rest16);
        aiVector3D scl, pos;
        aiQuaternion rot;
        toMatrix(p->rest[i]).Decompose(scl, rot, pos);
        NodeDefault& d = p->nodeDefaults[i];
        d.scl[0] = scl.x; d.scl[1] = scl.y; d.scl[2] = scl.z;
        d.rot[0] = rot.w; d.rot[1] = rot.x; d.rot[2] = rot.y; d.rot[3] = rot.z;
        d.pos[0] = pos.x; d.pos[1] = pos.y; d.pos[2] = pos.z;
    }

    std::map<std::string, int> nodeByName;   // last node of a name owns it
    for (size_t i = 0; i < n; ++i) nodeByName[rig->nodes[i].name] = static_cast<int>(i);
    p->boneNode.assign(boneNames.size(), -1);
    for (size_t b = 0; b < boneNames.size(); ++b)
        if (const auto it = nodeByName.find(boneNames[b]); it != nodeByName.end()) {
            const auto& [name, node] = *it;
            p->boneNode[b] = node;
        }

    for (size_t b = 0; b < boneNames.size(); ++b) {   // the first bone with no bone ancestor is the skeleton root
        if (p->boneNode[b] < 0) continue;
        bool rooted = true;
        for (int a = p->parent[p->boneNode[b]]; a >= 0 && rooted; a = p->parent[a])
            for (int other : p->boneNode) rooted = rooted && other != a;
        if (!rooted) continue;
        aiMatrix4x4 world;
        for (int a = p->boneNode[b]; a >= 0; a = p->parent[a]) world = toMatrix(p->rest[a]) * world;
        p->anchorX = world.a4;
        p->anchorZ = world.c4;
        break;
    }

    p->chanByNode.resize(rig->clips.size());
    for (size_t c = 0; c < rig->clips.size(); ++c) {
        const ClipRec& clip = rig->clips[c];
        std::map<std::string, int> winner;   // last channel of a name wins
        for (size_t ch = 0; ch < clip.channels.size(); ++ch) winner[clip.channels[ch].nodeName] = static_cast<int>(ch);
        auto& tbl = p->chanByNode[c];
        tbl.assign(n, -1);
        for (size_t i = 0; i < n; ++i)
            if (const auto it = winner.find(rig->nodes[i].name); it != winner.end()) {
                const auto& [name, channel] = *it;
                tbl[i] = channel;
            }
    }
    return p;
}

}  // namespace mc2::skin

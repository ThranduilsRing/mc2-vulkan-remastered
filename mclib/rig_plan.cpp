// rig_plan.cpp -- see rig_plan.h.
#include "rig_plan.h"

#include <assimp/matrix4x4.h>
#include <assimp/quaternion.h>
#include <assimp/vector3.h>
#include <assimp/vector3.inl>   // aiVector3D operators (the blend lerp)

#include "clip_sample.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <span>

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

namespace {
// Adapters so mclib/clip_sample.h's templates (the code production samples with) run unchanged on rig keys.
struct QuatKey { double mTime; aiQuaternion mValue; int mInterpolation; };

void emitBones(const RigPlan& plan, const std::vector<aiMatrix4x4>& globals, std::vector<mc2skel::GpuBone>& out) {
    out.assign(plan.boneNode.size(), mc2skel::GpuBone{});
    for (size_t i = 0; i < plan.boneNode.size(); ++i) {
        const aiMatrix4x4 m = plan.boneNode[i] >= 0 ? globals[plan.boneNode[i]] : aiMatrix4x4();
        std::memcpy(out[i].m, &m.a1, sizeof out[i].m);
        if (plan.boneNode[i] >= 0) { out[i].m[3] -= plan.anchorX; out[i].m[11] -= plan.anchorZ; }
    }
}
}  // namespace

void EvaluateRigRestGpuBones(const RigPlan& plan, std::vector<mc2skel::GpuBone>& out) {
    thread_local std::vector<aiMatrix4x4> globals;
    globals.resize(plan.rest.size());
    for (size_t i = 0; i < plan.rest.size(); ++i)
        globals[i] = plan.parent[i] >= 0 ? globals[plan.parent[i]] * toMatrix(plan.rest[i]) : toMatrix(plan.rest[i]);
    emitBones(plan, globals, out);
}

namespace {
struct ClipTime { double t, sp; };
ClipTime clipTime(const ClipRec& rc, float frame) {
    const double tps = rc.ticksPerSecond != 0.0 ? rc.ticksPerSecond : 1000.0;
    double t = static_cast<double>(frame) / 30.0 * tps;   // clipTicks: clamp to [0, duration]
    t = std::min(t, rc.duration);
    t = std::max<double>(t, 0);
    return {t, 1.0 / tps};
}

aiQuaternion defaultRot(const NodeDefault& d) { return aiQuaternion(d.rot[0], d.rot[1], d.rot[2], d.rot[3]); }

// Rotation of node i in a clip (rotation-only retarget): no rotation keys keeps the default rotation.
aiQuaternion sampleRot(const RigPlan& plan, const ClipRec& rc, int channel, size_t i, const ClipTime& ct) {
    thread_local std::vector<QuatKey> keys;
    aiQuaternion q = defaultRot(plan.nodeDefaults[i]);
    const std::vector<KeyQ>& rot = rc.channels[channel].rot;
    if (rot.empty()) return q;
    keys.clear();
    for (const KeyQ& k : rot) keys.push_back({k.time, aiQuaternion(k.q[0], k.q[1], k.q[2], k.q[3]), k.interp});
    return mc2skel::clip::sampleQuat<QuatKey, aiQuaternion>(
        std::span<const QuatKey>(keys), ct.t, ct.sp,
        [](aiQuaternion& o, const aiQuaternion& a, const aiQuaternion& b, float f) {
            aiQuaternion::Interpolate(o, a, b, f);
            o.Normalize();
        });
}
}  // namespace

bool EvaluateRigClipGpuBones(const RigPlan& plan, std::string_view clip, float frame, std::vector<mc2skel::GpuBone>& out,
                             double* outTimeTicks, double* outDurTicks) {
    const std::optional<size_t> found = plan.findClip(clip);
    if (!found) return false;
    const ClipRec& rc = plan.rig->clips[*found];
    const ClipTime ct = clipTime(rc, frame);
    if (outTimeTicks) *outTimeTicks = ct.t;
    if (outDurTicks) *outDurTicks = rc.duration;

    const auto& chans = plan.chanByNode[*found];
    thread_local std::vector<aiMatrix4x4> globals;
    globals.resize(plan.rest.size());
    for (size_t i = 0; i < plan.rest.size(); ++i) {
        aiMatrix4x4 local = toMatrix(plan.rest[i]);
        if (chans[i] >= 0) {
            const NodeDefault& d = plan.nodeDefaults[i];
            const aiQuaternion q = sampleRot(plan, rc, chans[i], i, ct);
            local = aiMatrix4x4(aiVector3D(d.scl[0], d.scl[1], d.scl[2]), q, aiVector3D(d.pos[0], d.pos[1], d.pos[2]));
        }
        globals[i] = plan.parent[i] >= 0 ? globals[plan.parent[i]] * local : local;
    }
    emitBones(plan, globals, out);
    return true;
}

bool EvaluateRigClipBlendGpuBones(const RigPlan& plan, std::string_view clipA, float frameA, std::string_view clipB,
                                  float frameB, float weightB, std::vector<mc2skel::GpuBone>& out) {
    // Endpoints take the single-clip path exactly as the scene evaluator does (only that clip must exist there).
    if (weightB <= 0.0f) return EvaluateRigClipGpuBones(plan, clipA, frameA, out);
    if (weightB >= 1.0f) return EvaluateRigClipGpuBones(plan, clipB, frameB, out);
    const std::optional<size_t> ia = plan.findClip(clipA), ib = plan.findClip(clipB);
    if (!ia || !ib) return false;
    const ClipRec& ra = plan.rig->clips[*ia];
    const ClipRec& rb = plan.rig->clips[*ib];
    const ClipTime ta = clipTime(ra, frameA), tb = clipTime(rb, frameB);
    const auto& ca = plan.chanByNode[*ia];
    const auto& cb = plan.chanByNode[*ib];
    thread_local std::vector<aiMatrix4x4> globals;
    globals.resize(plan.rest.size());
    for (size_t i = 0; i < plan.rest.size(); ++i) {
        aiMatrix4x4 local = toMatrix(plan.rest[i]);
        if (ca[i] >= 0 || cb[i] >= 0) {   // a clip with no channel for this node contributes the node's rest TRS
            const NodeDefault& d = plan.nodeDefaults[i];
            const aiQuaternion qa = ca[i] >= 0 ? sampleRot(plan, ra, ca[i], i, ta) : defaultRot(d);
            const aiQuaternion qb = cb[i] >= 0 ? sampleRot(plan, rb, cb[i], i, tb) : defaultRot(d);
            const aiVector3D scl(d.scl[0], d.scl[1], d.scl[2]), pos(d.pos[0], d.pos[1], d.pos[2]);
            aiQuaternion q;
            aiQuaternion::Interpolate(q, qa, qb, weightB);
            q.Normalize();
            local = aiMatrix4x4(scl + (scl - scl) * weightB, q, pos + (pos - pos) * weightB);   // rotation-only: A.scl == B.scl
        }
        globals[i] = plan.parent[i] >= 0 ? globals[plan.parent[i]] * local : local;
    }
    emitBones(plan, globals, out);
    return true;
}

}  // namespace mc2::skin

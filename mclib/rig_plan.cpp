// rig_plan.cpp -- see rig_plan.h.
#include "rig_plan.h"

#include <assimp/types.h>

#include "clip_sample.h"
#include "unit_anim_state.h"

#include <algorithm>
#include <cmath>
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
    if (!rig || !validateRig(*rig)) return nullptr;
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

mc2skel::Carrier carryingBones(const RigPlan& plan, std::string_view name) {
    mc2skel::Carrier out;
    int top = -1;
    for (size_t i = plan.rig->nodes.size(); i-- > 0;)
        if (plan.rig->nodes[i].name == name) { top = static_cast<int>(i); break; }
    if (top < 0) return out;
    const auto direct = std::ranges::find(plan.boneNode, top);
    if (direct != plan.boneNode.end()) out.bone = static_cast<int>(direct - plan.boneNode.begin());
    int coincident = -1;
    for (size_t b = 0; b < plan.boneNode.size(); ++b) {
        const int at = plan.boneNode[b];
        if (at == top) continue;
        int ancestor = at;
        for (; ancestor >= 0 && ancestor != top; ancestor = plan.parent[ancestor]) {}
        if (ancestor != top) continue;
        const auto& m = plan.rest[at];
        if (out.bone < 0 && coincident < 0 && plan.parent[at] == top &&
            m[3] * m[3] + m[7] * m[7] + m[11] * m[11] < 1e-6f)
            coincident = static_cast<int>(b);
        else out.below.push_back(static_cast<int>(b));
    }
    if (out.bone < 0) out.bone = coincident;
    return out;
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

aiVector3D worldUpInNode(const RigPlan& plan, size_t node) {
    aiMatrix4x4 global = toMatrix(plan.rest[node]);
    for (int p = plan.parent[node]; p >= 0; p = plan.parent[p])
        global = toMatrix(plan.rest[p]) * global;
    aiMatrix3x3 inverse(global);
    aiVector3D axis = inverse.Inverse() * aiVector3D(0, 1, 0);
    return axis.Normalize();
}

void applyLocalRotation(aiMatrix4x4& local, size_t node, const mc2skel::LocalRotation* extra) {
    if (!extra || extra->node != static_cast<int>(node) || extra->degrees == 0.0f) return;
    const aiVector3D axis(extra->axis[0], extra->axis[1], extra->axis[2]);
    local = local * aiMatrix4x4(aiQuaternion(axis, extra->degrees * 0.01745329252f).GetMatrix());
}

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

aiVector3D cyclePos(const mc2skel::LocalRotation* extra, const ClipRec& rc, int index, ClipTime ct, aiVector3D pos) {
    if (!extra || !extra->cycleMotion || index < 0) return pos;
    const auto& ch = rc.channels[index];
    if (!mc2skel::clip::motionNode(ch.nodeName)) return pos;
    struct Key { double mTime; aiVector3D mValue; int mInterpolation; };
    thread_local std::vector<Key> keys;
    keys.clear();
    for (const auto& k : ch.pos) keys.push_back({k.time, {k.v[0], k.v[1], k.v[2]}, k.interp});
    return mc2skel::clip::cyclePosition<Key, aiVector3D>(keys, ct.t, ct.sp, pos, rc.duration);
}
}  // namespace

mc2skel::LocalRotation ResolveTorsoTwist(const RigPlan& plan) {
    mc2skel::LocalRotation result;
    const auto& nodes = plan.rig->nodes;
    const auto named = std::ranges::find(nodes, "j_Spine2", &NodeRec::name);
    if (named != nodes.end()) {
        result.node = static_cast<int>(named - nodes.begin());
    } else {
        const std::array clips{plan.findClip("atlas_torsoTwistLeft"), plan.findClip("atlas_torsoTwistRight")};
        float largestYaw = 0.000174533f; // 0.01 degrees, as in the scene evaluator.
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (!nodes[i].name.starts_with("j_Spine")) continue;
            int pelvis = plan.parent[i];
            while (pelvis >= 0 && nodes[pelvis].name != "j_Pelvis" && nodes[pelvis].name != "pelvis")
                pelvis = plan.parent[pelvis];
            if (pelvis < 0) continue;
            const aiVector3D axis = worldUpInNode(plan, i);
            auto inverse = defaultRot(plan.nodeDefaults[i]);
            inverse.Conjugate();
            for (const auto clip : clips) {
                if (!clip) continue;
                const int channel = plan.chanByNode[*clip][i];
                if (channel < 0) continue;
                for (const auto& key : plan.rig->clips[*clip].channels[channel].rot) {
                    aiQuaternion delta = inverse * aiQuaternion(key.q[0], key.q[1], key.q[2], key.q[3]);
                    delta.Normalize();
                    const float yaw = std::abs(2.0f * std::atan2(
                        aiVector3D(delta.x, delta.y, delta.z) * axis, std::abs(delta.w)));
                    if (yaw <= largestYaw) continue;
                    result.node = static_cast<int>(i);
                    largestYaw = yaw;
                }
            }
        }
    }
    if (result.node >= 0) {
        const auto axis = worldUpInNode(plan, result.node);
        result.axis = {axis.x, axis.y, axis.z};
    }
    return result;
}

bool EvaluateRigClipGpuBones(const RigPlan& plan, std::string_view clip, float frame, std::vector<mc2skel::GpuBone>& out,
                             double* outTimeTicks, double* outDurTicks, const mc2skel::LocalRotation* extra) {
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
            const aiVector3D p(d.pos[0], d.pos[1], d.pos[2]);
            local = aiMatrix4x4(aiVector3D(d.scl[0], d.scl[1], d.scl[2]), q, cyclePos(extra, rc, chans[i], ct, p));
        }
        applyLocalRotation(local, i, extra);
        globals[i] = plan.parent[i] >= 0 ? globals[plan.parent[i]] * local : local;
    }
    emitBones(plan, globals, out);
    return true;
}

bool EvaluateRigClipBlendGpuBones(const RigPlan& plan, std::string_view clipA, float frameA, std::string_view clipB,
                                  float frameB, float weightB, std::vector<mc2skel::GpuBone>& out,
                                  const mc2skel::LocalRotation* extra,
                                  const std::vector<std::array<float, 16>>* source,
                                  std::vector<std::array<float, 16>>* locals) {
    if (!source && !locals) {
        if (weightB <= 0.0f) return EvaluateRigClipGpuBones(plan, clipA, frameA, out, nullptr, nullptr, extra);
        if (weightB >= 1.0f) return EvaluateRigClipGpuBones(plan, clipB, frameB, out, nullptr, nullptr, extra);
    }
    weightB = std::clamp(weightB, 0.0f, 1.0f);
    if (source && source->size() != plan.rest.size()) return false;
    const std::optional<size_t> ia = plan.findClip(clipA), ib = plan.findClip(clipB);
    if (!ia || !ib) return false;
    const ClipRec& ra = plan.rig->clips[*ia];
    const ClipRec& rb = plan.rig->clips[*ib];
    const ClipTime ta = clipTime(ra, frameA), tb = clipTime(rb, frameB);
    const auto& ca = plan.chanByNode[*ia];
    const auto& cb = plan.chanByNode[*ib];
    thread_local std::vector<aiMatrix4x4> globals;
    globals.resize(plan.rest.size());
    if (locals) locals->resize(plan.rest.size());
    for (size_t i = 0; i < plan.rest.size(); ++i) {
        aiMatrix4x4 local = toMatrix(plan.rest[i]);
        if (source && weightB == 0.0f) {
            local = toMatrix((*source)[i]);
        } else if (source || ca[i] >= 0 || cb[i] >= 0) {
            const NodeDefault& d = plan.nodeDefaults[i];
            aiQuaternion qa = ca[i] >= 0 ? sampleRot(plan, ra, ca[i], i, ta) : defaultRot(d);
            const aiQuaternion qb = cb[i] >= 0 ? sampleRot(plan, rb, cb[i], i, tb) : defaultRot(d);
            const aiVector3D scl(d.scl[0], d.scl[1], d.scl[2]), bind(d.pos[0], d.pos[1], d.pos[2]);
            const auto pos = cyclePos(extra, rb, cb[i], tb, bind);
            aiVector3D sclA = scl, posA = cyclePos(extra, ra, ca[i], ta, bind);
            if (source) toMatrix((*source)[i]).Decompose(sclA, qa, posA);
            aiQuaternion q;
            aiQuaternion::Interpolate(q, qa, qb, weightB);
            q.Normalize();
            local = aiMatrix4x4(sclA + (scl - sclA) * weightB, q, posA + (pos - posA) * weightB);
        }
        if (locals) std::memcpy((*locals)[i].data(), &local.a1, sizeof(float) * 16);
        applyLocalRotation(local, i, extra);
        globals[i] = plan.parent[i] >= 0 ? globals[plan.parent[i]] * local : local;
    }
    emitBones(plan, globals, out);
    return true;
}

void BeginActorClipFade(const RigPlan& plan, mc2::sim::ImportedAnimState& s) {
    std::vector<std::array<float, 16>> snapshot;
    std::vector<mc2skel::GpuBone> unused;
    if (!s.previousClip.empty())
        EvaluateRigClipBlendGpuBones(plan, s.previousClip, s.previousClipTimeSec * 30,
            s.activeClip, s.clipTimeSec * 30, s.fadeTimeSec / mc2clip::fadeDuration(s.previousClip, s.activeClip),
            unused, nullptr, s.fadeSourceLocals.empty() ? nullptr : &s.fadeSourceLocals, &snapshot);
    s.fadeSourceLocals = std::move(snapshot);
    s.previousClip = s.activeClip;
    s.previousClipTimeSec = s.clipTimeSec;
    s.previousPlayRate = s.playRate;
    s.previousDurationSec = s.durationSec;
    s.previousOnce = s.mode == mc2clip::Mode::Once;
    s.fadeTimeSec = 0;
}

bool EvaluateActorClipGpuBones(const RigPlan& plan, mc2::sim::ImportedAnimState& s,
                             std::vector<mc2skel::GpuBone>& out, const mc2skel::LocalRotation* extra) {
    if (!s.previousClip.empty() && (!plan.findClip(s.previousClip) ||
        (!s.fadeSourceLocals.empty() && s.fadeSourceLocals.size() != plan.rest.size()) ||
        s.fadeTimeSec >= mc2clip::fadeDuration(s.previousClip, s.activeClip))) {
        s.previousClip.clear();
        s.fadeSourceLocals.clear();
        s.fadeTimeSec = 0;
    }
    if (!s.previousClip.empty())
        return EvaluateRigClipBlendGpuBones(plan, s.previousClip, s.previousClipTimeSec * 30,
            s.activeClip, s.clipTimeSec * 30, s.fadeTimeSec / mc2clip::fadeDuration(s.previousClip, s.activeClip),
            out, extra, s.fadeSourceLocals.empty() ? nullptr : &s.fadeSourceLocals);
    return EvaluateRigClipGpuBones(plan, s.activeClip, s.clipTimeSec * 30, out, nullptr, nullptr, extra);
}

}  // namespace mc2::skin

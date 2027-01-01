// clip_sample.h -- glTF animation key sampling (STEP / LINEAR / CUBICSPLINE), header-only.
//
// Templated over the key/vector/quaternion types so the same code serves Assimp
// (aiVectorKey / aiQuatKey) and the Assimp-free unit test. A key type needs
// mTime (double), mValue and mInterpolation (int-convertible: 0 step, 1 linear,
// 2 spherical-linear, 3 cubic spline -- the aiAnimInterpolation values).
// Vec needs Vec(x,y,z) and .x/.y/.z; Quat needs Quat(w,x,y,z) and .w/.x/.y/.z.
//
// CUBICSPLINE keys are stored by Assimp as triplets [in-tangent, value, out-tangent]
// per logical key, all at the same mTime. Tangents are per second, so a segment's
// tangents are scaled by its length in seconds (secPerTick).
//
// LINEAR / SLERP segments keep the pre-existing behaviour bit-for-bit (stock BT2018
// clips are LINEAR); the quaternion slerp (and its normalise) is supplied by the caller.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <string_view>

namespace mc2skel::clip {

inline constexpr int kStep = 0, kLinear = 1, kSlerp = 2, kCubic = 3;

template <class Key>
bool isCubic(std::span<const Key> k) {
    return k.size() >= 3 && k.size() % 3 == 0 && static_cast<int>(k[0].mInterpolation) == kCubic;
}

// Hermite basis for s in [0,1].
struct Hermite {
    float h00, h10, h01, h11;
    explicit Hermite(float s) {
        const float s2 = s * s, s3 = s2 * s;
        h00 = 2 * s3 - 3 * s2 + 1;
        h10 = s3 - 2 * s2 + s;
        h01 = -2 * s3 + 3 * s2;
        h11 = s3 - s2;
    }
    // One scalar component: p0/p1 are the segment values, m0 the out-tangent of key i, m1 the in-tangent of key i+1.
    float at(float p0, float m0, float p1, float m1, float dts) const {
        return h00 * p0 + h10 * dts * m0 + h01 * p1 + h11 * dts * m1;
    }
};

// Where a time lands in a key track. Indices address the raw key array.
struct Segment {
    enum class Kind { Hold, Linear, Cubic } kind = Kind::Hold;
    std::size_t a = 0, b = 0;       // value keys (Hold uses a only)
    std::size_t outA = 0, inB = 0;  // Cubic: out-tangent of a, in-tangent of b
    float f = 0.0f;                 // Linear: blend factor; Cubic: clamped s
    float dts = 0.0f;               // Cubic: segment length in seconds
};

template <class Key>
Segment locate(std::span<const Key> k, double t, double secPerTick) {
    Segment r;
    const bool cubic = isCubic<Key>(k);
    const std::size_t m = cubic ? k.size() / 3 : k.size();
    auto idx = [cubic](std::size_t j) { return cubic ? 3 * j + 1 : j; };
    std::size_t i = 0;
    while (i + 1 < m && k[idx(i + 1)].mTime <= t) ++i;
    r.a = idx(i);
    if (m == 1 || i + 1 >= m || static_cast<int>(k[r.a].mInterpolation) == kStep) return r;  // Hold
    const double t0 = k[r.a].mTime, t1 = k[idx(i + 1)].mTime;
    r.b = idx(i + 1);
    if (cubic) {
        const double dt = t1 - t0;
        if (dt <= 0.0) return r;
        const double sd = (t - t0) / dt;
        r.kind = Segment::Kind::Cubic;
        r.f = static_cast<float>(sd < 0.0 ? 0.0 : (sd > 1.0 ? 1.0 : sd));
        r.dts = static_cast<float>(dt * secPerTick);
        r.outA = 3 * i + 2;
        r.inB = 3 * (i + 1);
        return r;
    }
    r.kind = Segment::Kind::Linear;
    r.f = (t1 > t0) ? static_cast<float>((t - t0) / (t1 - t0)) : 0.0f;
    return r;
}

template <class Key, class Vec>
Vec sampleVec3(std::span<const Key> k, double t, double secPerTick) {
    const Segment g = locate<Key>(k, t, secPerTick);
    const auto& p0 = k[g.a].mValue;
    if (g.kind == Segment::Kind::Hold) return p0;
    const auto& p1 = k[g.b].mValue;
    if (g.kind == Segment::Kind::Linear)
        return Vec(p0.x * (1.0f - g.f) + p1.x * g.f, p0.y * (1.0f - g.f) + p1.y * g.f, p0.z * (1.0f - g.f) + p1.z * g.f);
    const Hermite h(g.f);
    const auto& m0 = k[g.outA].mValue;
    const auto& m1 = k[g.inB].mValue;
    return Vec(h.at(p0.x, m0.x, p1.x, m1.x, g.dts), h.at(p0.y, m0.y, p1.y, m1.y, g.dts),
               h.at(p0.z, m0.z, p1.z, m1.z, g.dts));
}

// The pelvis is the one bone whose position is played; every other bone stays rotation only.
inline bool motionNode(std::string_view n) {
    const auto same = [&](std::string_view w) {
        return n.size() == w.size() && std::equal(n.begin(), n.end(), w.begin(), [](char x, char y) {
            return (x >= 'A' && x <= 'Z' ? x + 32 : x) == y; });
    };
    return same("pelvis") || same("j_pelvis");
}
// The key as the animator made it, with the fore and aft (+Z) travel minus its mean and minus what the track gains from its
// first to its last key (a loop must close): the unit supplies the body's travel, the clip keeps the bob, sway, crouch and lean.
// The time mean of the curve's +Z over the key span, by the segment's own interpolation (step holds, linear trapezoid,
// cubic Hermite integral); tangents of a cubic track are not positions.
template<class Key>
double meanZ(std::span<const Key> k, double sp) {
    const bool cubic = isCubic<Key>(k);
    const std::size_t m = cubic ? k.size() / 3 : k.size();
    auto idx = [cubic](std::size_t j) { return cubic ? 3 * j + 1 : j; };
    const double span = k[idx(m - 1)].mTime - k[idx(0)].mTime;
    if (m == 1 || !(span > 0.0)) return k[idx(0)].mValue.z;
    double sum = 0.0;
    for (std::size_t j = 0; j + 1 < m; ++j) {
        const double dt = k[idx(j + 1)].mTime - k[idx(j)].mTime;
        if (dt <= 0.0) continue;
        const double p0 = k[idx(j)].mValue.z, p1 = k[idx(j + 1)].mValue.z;
        if (static_cast<int>(k[idx(j)].mInterpolation) == kStep) sum += p0 * dt;
        else if (cubic) sum += dt * ((p0 + p1) / 2 + dt * sp * (k[3 * j + 2].mValue.z - k[3 * (j + 1)].mValue.z) / 12);
        else sum += dt * (p0 + p1) / 2;
    }
    return sum / span;
}
template<class Key, class V>
V cyclePosition(std::span<const Key> keys, double t, double sp, V bind, double duration) {
    if (keys.empty()) return bind;
    V p = sampleVec3<Key, V>(keys, t, sp);
    p.z = p.z - static_cast<float>(meanZ<Key>(keys, sp)) + bind.z;
    const std::size_t first = isCubic<Key>(keys) ? 1 : 0;
    const Key &a = keys[first], &b = keys[keys.size() - 1 - first];
    if (b.mTime > a.mTime) {
        // A STEP track whose last key is the wrap point never reaches it inside the loop: it holds the one before, so that is
        // what it gains. When the animation runs on past the last key (duration in key time units), that key is reached and held.
        const bool held = first == 0 && keys.size() >= 2 && duration <= b.mTime &&
                          static_cast<int>(keys[keys.size() - 2].mInterpolation) == kStep;
        const float gain = (held ? keys[keys.size() - 2].mValue.z : b.mValue.z) - a.mValue.z;
        p.z -= gain * static_cast<float>((std::clamp<double>(t, a.mTime, b.mTime) - a.mTime) / (b.mTime - a.mTime) - .5);
    }
    return p;
}

// slerp(out, from, to, f): caller-supplied spherical interpolation + normalise
// (Assimp: aiQuaternion::Interpolate then Normalize).
template <class Key, class Quat, class SlerpFn>
Quat sampleQuat(std::span<const Key> k, double t, double secPerTick, SlerpFn slerp) {
    const Segment g = locate<Key>(k, t, secPerTick);
    Quat rot = k[g.a].mValue;
    if (g.kind == Segment::Kind::Hold) return rot;
    const auto& p0 = k[g.a].mValue;
    const auto& p1 = k[g.b].mValue;
    if (g.kind == Segment::Kind::Linear) {
        slerp(rot, p0, p1, g.f);
        return rot;
    }
    const Hermite h(g.f);
    const auto& m0 = k[g.outA].mValue;
    const auto& m1 = k[g.inB].mValue;
    float w = h.at(p0.w, m0.w, p1.w, m1.w, g.dts), x = h.at(p0.x, m0.x, p1.x, m1.x, g.dts);
    float y = h.at(p0.y, m0.y, p1.y, m1.y, g.dts), z = h.at(p0.z, m0.z, p1.z, m1.z, g.dts);
    const float len = std::sqrt(w * w + x * x + y * y + z * z);
    if (len > 0.0f) { w /= len; x /= len; y /= len; z /= len; }
    return Quat(w, x, y, z);
}

}  // namespace mc2skel::clip

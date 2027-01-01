#pragma once
// Procedural PPC look (ProceduralBeams option): a blue-white HDR core/glow ribbon pair along the bolt plus a few jagged lightning arcs
// that wrap the bolt and trail behind it. Pure geometry from the bolt's own head/tail and a travelled-distance hash: no history, no
// time uniform, no sim state. Drawn through gos_tube_ribbon_enqueue with the beam flag and profile 5 (arcs) / 6 (core), shaded by
// beamColor() in vfx_particle.frag. Positions are MC2 world, like the laser ribbons. doctest: tests/unit/test_beam_vfx.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mc2::ppc_arcs {

inline constexpr unsigned kProfileArc = 5, kProfileCore = 6;
inline constexpr unsigned kArcs = 9, kPoints = 24;
inline constexpr unsigned kArcVerts = kArcs * kPoints * 2, kArcIndices = kArcs * (kPoints - 1) * 6;
inline constexpr unsigned kBodySteps = 9, kTailSteps = 4, kCoreSections = 2 + kBodySteps + kTailSteps;   // close enough together that the width limit near the eye holds between them
inline constexpr unsigned kCoreVerts = 3 * kCoreSections * 2, kCoreIndices = 3 * (kCoreSections - 1) * 6;

struct Mesh {
    float position[kArcVerts][3];
    float color[kArcVerts][4];
    float uv[kArcVerts][2];
    unsigned short index[kArcIndices];
    unsigned numVerts = 0, numIndices = 0;
};

inline float hash01(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return static_cast<float>(x & 0xffffffu) * (1.0f / 16777216.0f);
}

struct Frame { float dir[3], u[3], w[3], len; };

inline bool makeFrame(Frame& f, const float head[3], const float tail[3]) {
    float d[3];
    f.len = 0;
    for (int a = 0; a < 3; ++a) { d[a] = head[a] - tail[a]; f.len += d[a] * d[a]; }
    f.len = std::sqrt(f.len);
    if (!(f.len > 1e-3f) || !std::isfinite(f.len)) return false;
    for (int a = 0; a < 3; ++a) f.dir[a] = d[a] / f.len;
    // u: horizontal-ish perpendicular (MC2 z is up); w completes the frame.
    float ux = f.dir[1], uy = -f.dir[0], uz = 0.0f;
    float un = std::sqrt(ux * ux + uy * uy);
    if (un < 1e-3f) { ux = 1; uy = 0; un = 1; }
    f.u[0] = ux / un; f.u[1] = uy / un; f.u[2] = uz;
    f.w[0] = f.dir[1] * f.u[2] - f.dir[2] * f.u[1];
    f.w[1] = f.dir[2] * f.u[0] - f.dir[0] * f.u[2];
    f.w[2] = f.dir[0] * f.u[1] - f.dir[1] * f.u[0];
    return true;
}

// Near the eye a fixed world width fills the window: a ribbon's width over its distance has a limit (about 1.1 degrees for the arcs, 2.3
// for the core; more for a bolt so long that the limit would reach past kNear, 15 m). Returns the factor (<= 1) that keeps `width` at
// `p` under that; 1 with no eye given.
inline constexpr float kMaxArcAngle = 0.02f, kMaxCoreAngle = 0.04f, kNear = 75.0f;
inline float nearScale(const float* eye, const float p[3], float width, float maxAngle) {
    if (!eye || !(width > 0.0f)) return 1.0f;
    const float dx = p[0] - eye[0], dy = p[1] - eye[1], dz = p[2] - eye[2];
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    return std::min(1.0f, std::max(maxAngle * dist / width, dist / kNear));
}

// The stock muzzle flash is a cloud many metres across: nearer than kNear it is drawn smaller, as big on screen as from there.
inline float flashScale(const float eye[3], const float gun[3]) { return nearScale(eye, gun, 1.0f, 0.0f); }

// Core: crossed ribbons, `width` world units across, from just ahead of the head back to `trail` units behind it.
// `eye` (MC2 world, may be null) limits the width on screen near the camera.
inline void buildCore(Mesh& m, const float head[3], const float tail[3], float width, float trail, const float rgb[3], const float* eye = nullptr) {
    m.numVerts = m.numIndices = 0;
    Frame f;
    if (!makeFrame(f, head, tail)) return;
    // Three ribbons 60 degrees apart so the tube has no flat side from any camera direction; constant width and alpha along the
    // body with a short fade at the nose and a long soft fade at the tail (no wedge).
    float at[kCoreSections], alpha[kCoreSections];
    at[0] = -0.15f * f.len; alpha[0] = 0.0f;
    for (unsigned s = 0; s <= kBodySteps; ++s) {
        const float t = static_cast<float>(s) / kBodySteps;
        at[1 + s] = 0.05f * f.len + (0.7f * trail - 0.05f * f.len) * t;
        alpha[1 + s] = 1.0f - 0.1f * t;
    }
    for (unsigned s = 1; s <= kTailSteps; ++s) {
        const float t = static_cast<float>(s) / kTailSteps;
        at[1 + kBodySteps + s] = (0.7f + 0.3f * t) * trail;
        alpha[1 + kBodySteps + s] = 0.9f * (1.0f - t);
    }
    unsigned n = 0;
    for (unsigned r = 0; r < 3; ++r) {
        const float ang = 3.14159265f * static_cast<float>(r) / 3.0f, ca = std::cos(ang), sa = std::sin(ang);
        float side[3];
        for (int a = 0; a < 3; ++a) side[a] = f.u[a] * ca + f.w[a] * sa;
        for (unsigned s = 0; s < kCoreSections; ++s)
            for (unsigned e = 0; e < 2; ++e, ++n) {
                float c[3];
                for (int a = 0; a < 3; ++a) c[a] = head[a] - f.dir[a] * at[s];
                const float w = width * nearScale(eye, c, width, kMaxCoreAngle);
                for (int a = 0; a < 3; ++a) {
                    m.position[n][a] = c[a] + side[a] * w * (e ? 0.5f : -0.5f);
                    m.color[n][a] = rgb[a];
                }
                m.color[n][3] = alpha[s];
                m.uv[n][0] = at[s] + 0.15f * f.len;
                m.uv[n][1] = e ? 0.999999f : 0.0f;
            }
    }
    unsigned k = 0;
    for (unsigned r = 0; r < 3; ++r)
        for (unsigned s = 0; s + 1 < kCoreSections; ++s) {
            const unsigned short a = static_cast<unsigned short>((r * kCoreSections + s) * 2);
            const unsigned short quad[6] = {a, static_cast<unsigned short>(a + 2), static_cast<unsigned short>(a + 3), a, static_cast<unsigned short>(a + 1), static_cast<unsigned short>(a + 3)};
            for (unsigned short q : quad) m.index[k++] = q;
        }
    m.numVerts = n;
    m.numIndices = k;
}

// Arcs: kArcs jagged polylines spiralling around the bolt axis, from the head back `trail` units; they shrink to the axis at the
// head (they wrap the bolt) and open up behind it. The jitter is re-hashed every `jitterStep` units of bolt travel, so the arcs
// crackle as the bolt flies with no stored state. `ribbonWidth` is the world width of each arc (the shader draws a thin core in it).
inline void buildArcs(Mesh& m, const float head[3], const float tail[3], float radius, float trail, float ribbonWidth,
                      float jitterStep, uint32_t seed, const float rgb[3], const float* eye = nullptr) {
    m.numVerts = m.numIndices = 0;
    Frame f;
    if (!makeFrame(f, head, tail)) return;
    const float travelled = head[0] * f.dir[0] + head[1] * f.dir[1] + head[2] * f.dir[2];
    const uint32_t slice = static_cast<uint32_t>(static_cast<int32_t>(std::floor(travelled / jitterStep)));
    constexpr float kTwoPi = 6.28318530718f;
    unsigned n = 0, k = 0;
    for (unsigned arc = 0; arc < kArcs; ++arc) {
        const uint32_t h0 = seed * 7919u + arc * 104729u;
        const float turns = 0.8f + 1.4f * hash01(h0 + 1u);
        const float theta0 = kTwoPi * (static_cast<float>(arc) / kArcs + 0.1f * hash01(h0 + 2u));
        const float reach = 0.85f + 0.15f * hash01(h0 + 3u);   // how far back this arc trails
        const unsigned base = n;
        for (unsigned i = 0; i < kPoints; ++i) {
            const float s = static_cast<float>(i) / (kPoints - 1);
            const float sr = s * reach;
            const float env = std::min(1.0f, 0.45f + 3.0f * sr) * (1.0f - 0.12f * sr);
            const uint32_t hp = h0 * 31u + i * 2654435761u + slice * 40503u;
            const float jr = 0.45f + 1.1f * hash01(hp), ja = (hash01(hp + 17u) - 0.5f) * 2.2f;   // radial and angular jag
            const float theta = theta0 + kTwoPi * turns * sr + ja;
            const float along = trail * sr;
            // Near the eye both the ribbon and the spiral it rides shrink together, so the arcs stay a thin crackle instead of a white area.
            float axisPt[3];
            for (int a = 0; a < 3; ++a) axisPt[a] = head[a] - f.dir[a] * along;
            const float nearK = nearScale(eye, axisPt, ribbonWidth, kMaxArcAngle);
            const float r = radius * env * jr * nearK;
            const float ct = std::cos(theta) * r, st = std::sin(theta) * r;
            const float* side = (arc & 1u) ? f.w : f.u;
            const float fade = (1.0f - 0.6f * s) * std::min(1.0f, 4.0f * s + 0.6f);
            for (unsigned e = 0; e < 2; ++e, ++n) {
                for (int a = 0; a < 3; ++a) {
                    m.position[n][a] = head[a] - f.dir[a] * along + f.u[a] * ct + f.w[a] * st + side[a] * ribbonWidth * nearK * (e ? 0.5f : -0.5f);
                    m.color[n][a] = rgb[a];
                }
                m.color[n][3] = fade;
                m.uv[n][0] = along;
                m.uv[n][1] = e ? 0.999999f : 0.0f;
            }
        }
        for (unsigned i = 0; i + 1 < kPoints; ++i) {
            const unsigned short a = static_cast<unsigned short>(base + i * 2);
            const unsigned short quad[6] = {a, static_cast<unsigned short>(a + 2), static_cast<unsigned short>(a + 3), a, static_cast<unsigned short>(a + 1), static_cast<unsigned short>(a + 3)};
            for (unsigned short q : quad) m.index[k++] = q;
        }
    }
    m.numVerts = n;
    m.numIndices = k;
}

// The whole bolt as the game draws it: core and arcs from the head back 2 and 2.2 bolt lengths, but never past the gun. A head the gun
// has (almost) caught up with is drawn just ahead of the gun, far enough for every section of the core: a short flash there.
// `eye` (may be null): see nearScale.
inline void buildBolt(Mesh& core, Mesh& arcs, const float head[3], const float tail[3], const float gun[3], const float rgb[3],
                      const float* eye = nullptr) {
    core.numVerts = core.numIndices = arcs.numVerts = arcs.numIndices = 0;
    Frame f;
    if (!makeFrame(f, head, tail)) return;
    const float flown = (head[0] - gun[0]) * f.dir[0] + (head[1] - gun[1]) * f.dir[1] + (head[2] - gun[2]) * f.dir[2];
    const float shown = std::max(flown, 0.15f * f.len);
    float h[3], t[3];
    for (int a = 0; a < 3; ++a) { h[a] = head[a] + f.dir[a] * (shown - flown); t[a] = tail[a] + f.dir[a] * (shown - flown); }
    buildCore(core, h, t, 0.10f * f.len, std::min(2.0f * f.len, shown), rgb, eye);
    buildArcs(arcs, h, t, 0.065f * f.len, std::min(2.2f * f.len, shown), 0.05f * f.len, 0.3f * f.len, 1u, rgb, eye);
}

}  // namespace mc2::ppc_arcs

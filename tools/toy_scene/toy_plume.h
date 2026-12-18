// Toy-scene engine plume (MODDING-11.2): additive geometry on the game's own additive queue (MC2_ISSPOTLGT, the one the lamp glow uses),
// drawn after the opaque mechs. Variant A = stacked camera-facing sprite strips, B = tapered cone with a hot-core gradient,
// S = glsl-studies volumes/lib/19 shock cells (their medium + march, shock_cells_study19.h; the owner's "their versions" pick).
// Deterministic: the flicker is a hash of (tick, slot), no wall clock. Toy only; nothing here runs in the game.
#pragma once
#include "gameos.hpp"
#include "render_submissions.h"
#include "shock_cells_study19.h"
#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>
#include <vector>

namespace toy_plume {

struct Params {
    char variant = 'A';         // 'A' stacked sprites, 'B' tapered cone
    float thrust = 1.f;         // 0..1: scales length, width and brightness
    long tick = 0;              // flicker input (scene clock tick)
    glm::mat4 worldToClip{1.f}; // column-vector, render-space positions in
    float viewMulX = 1, viewMulY = 1, viewAddX = 0, viewAddY = 0;
    glm::vec3 eye{0.f};         // render space
};

inline float flicker(long tick, int slot) {
    uint32_t h = uint32_t(tick) * 2654435761u ^ uint32_t(slot) * 40503u;
    h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
    return float(h & 0xffff) / 65535.f;   // 0..1
}

inline DWORD pack(glm::vec3 c, float k) {
    c = glm::clamp(c * k * 5.f, 0.f, 1.f) * 255.f;
    return (255u << 24) | (DWORD(c.r) << 16) | (DWORD(c.g) << 8) | DWORD(c.b);
}

// Core colour at t = 0 (nozzle) fading through orange to nothing at the tip (additive: dark = invisible).
inline glm::vec3 ramp(float t) {
    const glm::vec3 hot(1.f, 0.92f, 0.7f), mid(1.f, 0.45f, 0.1f), cold(0.35f, 0.08f, 0.02f);
    return t < 0.4f ? glm::mix(hot, mid, t / 0.4f) : glm::mix(mid, cold, (t - 0.4f) / 0.6f);
}

struct Tri { gos_VERTEX v[3]; };

inline bool project(const Params& p, const glm::vec3& w, DWORD argb, gos_VERTEX& out) {
    const glm::vec4 c = p.worldToClip * glm::vec4(w, 1.f);
    if (c.w <= 0.f) return false;
    const float rhw = 1.f / c.w, z = c.z * rhw;
    if (z < 0.f || z >= 1.f) return false;
    out.x = (c.x * rhw * 0.5f + 0.5f) * p.viewMulX + p.viewAddX;   // vp gives NDC; the legacy queue takes 0..1 times the viewport
    out.y = (0.5f - c.y * rhw * 0.5f) * p.viewMulY + p.viewAddY;
    out.z = z; out.rhw = rhw; out.argb = argb;
    return true;
}

inline void quad(std::vector<Tri>& out, const Params& p, const glm::vec3 w[4], const DWORD c[4]) {
    gos_VERTEX v[4]{};
    for (int i = 0; i < 4; ++i) if (!project(p, w[i], c[i], v[i])) return;
    out.push_back({{v[0], v[1], v[2]}});
    out.push_back({{v[0], v[2], v[3]}});
}

// Variant S (MODDING-11.2 1217c): glsl-studies volumes/lib/19 shock cells, their medium and march (shock_cells_study19.h).
// A camera-facing grid through the jet; each vertex carries the study's glow integrated along the eye ray through it
// (64 steps), shown with the study's display transform. Vertex-shaded (Gouraud between grid points): a per-pixel march
// needs a fragment shader (slice 2). Additive, so the jet cannot darken what is behind it (the study's T * background).
inline constexpr int kStudyGridU = 64, kStudyGridV = 16;   // 2 * 64 * 16 tris per plume (pool: startVertices 30000)
inline void buildStudy19(std::vector<Tri>& out, const Params& p, const glm::vec3& nozzle, const glm::vec3& axis, float length, float th) {
    const float s = length / study19::kJetLength * (0.6f + 0.4f * th);   // world units per study unit
    const glm::vec3 X = axis;
    glm::vec3 Y = glm::vec3(0, 1, 0) - X * X.y;
    Y = glm::length(Y) > 1e-4f ? glm::normalize(Y) : glm::vec3(1, 0, 0);
    const glm::vec3 Z = glm::cross(X, Y);
    const glm::vec3 centre = nozzle - X * (study19::kNozzleX * s);       // study origin: the nozzle sits at x = -1.24
    const glm::vec3 n = glm::normalize(p.eye - centre);
    glm::vec3 a = X - n * glm::dot(X, n);
    const float along = glm::length(a);                                  // foreshortening of the jet axis on the grid plane
    a = along > 1e-3f ? a / along : Y;
    const glm::vec3 b = glm::cross(n, a);
    const float u0 = (study19::kNozzleX - 0.08f) * s * along - 0.6f * s, u1 = (study19::kNozzleX + study19::kJetLength) * s * along + 0.6f * s;
    const float v0 = -0.6f * s, v1 = 0.6f * s;
    const float seconds = float(p.tick) / 60.f;
    const glm::vec3 rel = (p.eye - centre) / s;                          // the eye in study space (same for every ray)
    const glm::vec3 o(glm::dot(rel, X), glm::dot(rel, Y), glm::dot(rel, Z));
    std::vector<glm::vec3> w((kStudyGridU + 1) * (kStudyGridV + 1));
    std::vector<DWORD> c(w.size());
    for (int j = 0; j <= kStudyGridV; ++j)
        for (int i = 0; i <= kStudyGridU; ++i) {
            const glm::vec3 at = centre + a * glm::mix(u0, u1, float(i) / kStudyGridU) + b * glm::mix(v0, v1, float(j) / kStudyGridV);
            const glm::vec3 dirWorld = glm::normalize(at - p.eye);
            const glm::vec3 d(glm::dot(dirWorld, X), glm::dot(dirWorld, Y), glm::dot(dirWorld, Z));
            const glm::vec3 col = study19::display(study19::march(o, d, seconds).glow) * th * 255.f;
            const size_t k = size_t(j) * (kStudyGridU + 1) + i;
            w[k] = at;
            c[k] = (255u << 24) | (DWORD(glm::clamp(col.r, 0.f, 255.f)) << 16) | (DWORD(glm::clamp(col.g, 0.f, 255.f)) << 8) | DWORD(glm::clamp(col.b, 0.f, 255.f));
        }
    for (int j = 0; j < kStudyGridV; ++j)
        for (int i = 0; i < kStudyGridU; ++i) {
            const size_t k00 = size_t(j) * (kStudyGridU + 1) + i, k10 = k00 + 1, k01 = k00 + kStudyGridU + 1, k11 = k01 + 1;
            if ((c[k00] | c[k10] | c[k01] | c[k11]) == 0xff000000u) continue;   // all four black: adds nothing
            const glm::vec3 q[4] = {w[k00], w[k10], w[k11], w[k01]};
            const DWORD qc[4] = {c[k00], c[k10], c[k11], c[k01]};
            quad(out, p, q, qc);
        }
}

// Builds one plume from `nozzle` along `axis` (unit, render space), `slot` salts the flicker so twin nozzles differ.
inline void build(std::vector<Tri>& out, const Params& p, const glm::vec3& nozzle, const glm::vec3& axis, float length, float radius, int slot) {
    const float th = glm::clamp(p.thrust, 0.f, 1.f);
    if (th <= 0.f) return;
    if (p.variant == 'S') { buildStudy19(out, p, nozzle, axis, length, th); return; }   // the study's own flicker is its uTime term
    const float f = 0.85f + 0.3f * flicker(p.tick, slot);
    const float len = length * th * f, rad = radius * (0.5f + 0.5f * th);
    if (p.variant == 'A') {
        // 8 strips stacked along the axis, each a camera-facing ribbon (width across the view), overlapping so the additive sum builds a hot core.
        const glm::vec3 toEye = glm::normalize(p.eye - nozzle);
        glm::vec3 side = glm::cross(axis, toEye);
        side = glm::length(side) > 1e-4f ? glm::normalize(side) : glm::vec3(1, 0, 0);
        constexpr int N = 8;
        for (int i = 0; i < N; ++i) {
            const float t0 = float(i) / N, t1 = float(i + 1) / N + 0.08f;
            const float j = 0.85f + 0.3f * flicker(p.tick, slot * 16 + i + 1);
            const float r0 = rad * (1.f - 0.85f * t0) * j, r1 = rad * (1.f - 0.85f * t1) * j;
            const float k0 = 0.5f * (1.f - t0) * (1.f - t0) * f, k1 = 0.5f * (1.f - t1) * (1.f - t1) * f;
            const glm::vec3 a = nozzle + axis * (len * t0), b = nozzle + axis * (len * t1);
            const glm::vec3 w[4] = {a - side * r0, a + side * r0, b + side * r1, b - side * r1};
            // centre brighter than edges is not possible with one ribbon: add a thin inner ribbon (core) on top.
            const DWORD c[4] = {pack(ramp(t0), k0 * 0.5f), pack(ramp(t0), k0 * 0.5f), pack(ramp(t1), k1 * 0.5f), pack(ramp(t1), k1 * 0.5f)};
            quad(out, p, w, c);
            const glm::vec3 wc[4] = {a - side * r0 * 0.4f, a + side * r0 * 0.4f, b + side * r1 * 0.4f, b - side * r1 * 0.4f};
            const DWORD cc[4] = {pack(ramp(t0 * 0.6f), k0), pack(ramp(t0 * 0.6f), k0), pack(ramp(t1 * 0.6f), k1), pack(ramp(t1 * 0.6f), k1)};
            quad(out, p, wc, cc);
        }
    } else {
        // 12-sided cone, 6 bands: radius tapers to 15% at the tip, brightness falls with a hot-white core at the nozzle.
        glm::vec3 u = glm::cross(axis, glm::abs(axis.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0));
        u = glm::normalize(u);
        const glm::vec3 v = glm::cross(axis, u);
        constexpr int bands = 6, sides = 12;
        for (int b = 0; b < bands; ++b)
            for (int s = 0; s < sides; ++s) {
                glm::vec3 w[4]; DWORD c[4];
                for (int k = 0; k < 4; ++k) {
                    const float t = float(b + (k >= 2 ? 1 : 0)) / bands;
                    const float ang = float(s + (k == 1 || k == 2 ? 1 : 0)) * 6.2831853f / sides;
                    const float r = rad * (1.f - 0.85f * t) * (0.92f + 0.16f * flicker(p.tick, slot * 64 + int(t * bands) + 7));
                    w[k] = nozzle + axis * (len * t) + (u * std::cos(ang) + v * std::sin(ang)) * r;
                    c[k] = pack(ramp(t), 0.22f * (1.f - t) * (1.f - t) * f);
                }
                quad(out, p, w, c);
            }
    }
}

// Reserve then fill (the queue sizes its vertex block at the first addVertices from the reservations so far).
inline size_t submit(const std::vector<Tri>& tris) {
    if (!mc2::renderSubmissions().active()) return 0;
    for (size_t i = 0; i < tris.size(); ++i) mc2::renderSubmissions().addTriangle(0xffffffff, MC2_ISSPOTLGT);
    for (auto t : tris) mc2::renderSubmissions().addVertices(0xffffffff, t.v, MC2_ISSPOTLGT);
    return tris.size();
}

}  // namespace toy_plume

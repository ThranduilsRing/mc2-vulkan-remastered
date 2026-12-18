// shock_cells_study19.h -- MODDING-11.2 engine plume, toy only: a faithful C++ port of glsl-studies
// volumes/lib/19_shock_cells.glsl (the medium) and the parts of volumes/lib/00_common.glsl +
// volumes/examples/components.glsl it is rendered with (ellipsoid span, envelope, segment weight,
// the 64-step emission/extinction march). Owner 11-29 12:40: "I just want their versions".
//
// Adapted from https://github.com/gokayfem/glsl-studies (MIT License, copyright (c) 2026 Gokay Aydogan):
// volumes/lib/19_shock_cells.glsl, volumes/lib/00_common.glsl, volumes/examples/components.glsl.
// Maths and constants kept; the study's light sources (sourceCount = 0), sky and floor are not used:
// the toy adds the march's glow on the game's additive queue (no background absorption, see toy_plume.h).
//
// Study frame: x along the jet (nozzle at x = -1.24), y up (the jet sags/rises by .05 + .018 x^2 in y),
// z across. Pure (glm + <cmath>): no engine state, deterministic for a given (ray, seconds).
#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace study19 {

inline constexpr float kNozzleX = -1.24f;              // p.x where the study's jet coordinate x = 0
inline constexpr float kJetLength = 2.78f;             // support ends at x = 2.78 (study units)
inline constexpr int kMarchSteps = 64;                 // components.glsl: uReference == 0 -> 64 samples
inline glm::vec3 domainExtent() { return {1.93f, 1.37f, 1.42f}; }

struct Medium { glm::vec3 extinction, emission; };     // scattering is zero in this study
struct Glow { glm::vec3 glow{0.f}; glm::vec3 transmittance{1.f}; };

inline float smoothstep(float e0, float e1, float x) {
    const float t = glm::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
inline float fract(float x) { return x - std::floor(x); }
inline float gaussianProfile(float offset) { return std::exp(-offset * offset); }

// 19_shock_cells.glsl optics(p). `sinTerm` = sin(.9 * uTime), hoisted out of the march (constant per frame).
inline Medium optics(const glm::vec3& p, float sinTerm) {
    const float x = p.x + 1.24f;
    const float support = smoothstep(-.06f, .04f, x) * (1.f - smoothstep(2.1f, 2.78f, x));
    const float phase = 15.f * x - .5f * sinTerm;
    const float radius = .11f + .045f * x + .075f * (.5f + .5f * std::cos(phase)) * std::exp(-.40f * std::max(x, 0.f));
    const float r = glm::length(glm::vec2(p.y, p.z) - glm::vec2(.05f + .018f * x * x, 0.f));
    const float core = gaussianProfile(r / std::max(.03f, radius)) * support;
    const float coneRadius = .023f + .145f * std::abs(fract(phase / 6.2831853f) - .5f) * 2.f;
    const float diamonds = gaussianProfile((r - coneRadius) / .033f) * std::exp(-.8f * std::max(x, 0.f));
    const glm::vec3 emit = core * (glm::vec3(.18f, .52f, 2.6f) + diamonds * glm::vec3(7.f, 3.3f, 1.8f));
    return {glm::vec3(.4f * core), emit};
}

// 00_common.glsl volumeSpan: entry/exit distances of the ray o + t d through the domain ellipsoid; (1, 0) = miss.
inline glm::vec2 volumeSpan(const glm::vec3& o, const glm::vec3& d) {
    const glm::vec3 a = o / domainExtent(), b = d / domainExtent();
    const float v = glm::dot(a, b), q = glm::dot(b, b);
    const float h = v * v - q * (glm::dot(a, a) - 1.f);
    if (h <= 0.f) return {1.f, 0.f};
    const float s = std::sqrt(h);
    return {(-v - s) / q, (-v + s) / q};
}

inline float envelope(const glm::vec3& p) { return 1.f - smoothstep(.77f, 1.f, glm::length(p / domainExtent())); }

// 00_common.glsl segmentWeight: integral of exp(-sigma x) over [0, ds], with the vacuum limit.
inline glm::vec3 segmentWeight(const glm::vec3& sigma, float ds) {
    glm::vec3 out;
    for (int i = 0; i < 3; ++i) {
        const float x = sigma[i] * ds;
        out[i] = x < .002f ? ds * (1.f - .5f * x + x * x / 6.f) : (1.f - std::exp(-x)) / std::max(sigma[i], 1.e-20f);
    }
    return out;
}

// components.glsl main(): the emission part of the march (glow) and the transmittance, for a ray in study space.
// `d` must be unit length (distances are study units). No floor: the toy's own ground is real geometry.
inline Glow march(const glm::vec3& o, const glm::vec3& d, float seconds, int steps = kMarchSteps) {
    Glow g;
    const glm::vec2 span = volumeSpan(o, d);
    const float lo = std::max(0.f, span.x), hi = span.y;
    if (!(hi > lo) || steps <= 0) return g;
    const float sinTerm = std::sin(.9f * seconds);
    const float ds = (hi - lo) / float(steps);
    for (int i = 0; i < steps; ++i) {
        const glm::vec3 p = o + d * (lo + (float(i) + .5f) * ds);
        const Medium m = optics(p, sinTerm);
        const float e = envelope(p);
        const glm::vec3 sigma = m.extinction * e;
        const glm::vec3 weight = g.transmittance * segmentWeight(sigma, ds) * e;
        g.glow += weight * m.emission;
        g.transmittance *= glm::exp(-sigma * ds);
    }
    return g;
}

// The study's display transform, pow(L / (1 + L), 1 / 2.2), applied to the glow alone (additive over the scene).
inline glm::vec3 display(const glm::vec3& glow) {
    const glm::vec3 c = glow / (glm::vec3(1.f) + glow);
    return glm::pow(glm::max(c, glm::vec3(0.f)), glm::vec3(1.f / 2.2f));
}

}  // namespace study19

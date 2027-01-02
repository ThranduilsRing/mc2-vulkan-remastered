// pt_sampling.h -- the pure part of the path-tracer reference (shaders/vulkan/pt_reference.comp.slang carries the same formulas).
//
// WHAT: a counter-based hash of (pixel, sample, bounce, dimension), the cosine-weighted hemisphere draw and the uniform draw over the sun's disc, plus the
// named constants of the reference picture. No state: the same inputs give the same numbers on every card, so two runs of one switch setting agree.
// WHY here: the shader cannot be unit-tested; this twin is, and the shader is written line for line from it.
#pragma once

#include <cmath>
#include <cstdint>

namespace mc2::pt {

inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kSunDiameterDegrees = 0.53f;                  // the sun's true angular diameter
inline constexpr float kSunHalfAngle = kSunDiameterDegrees * 0.5f * kPi / 180.0f;
inline constexpr float kGroundAndMoverAlbedo = 0.5f;                  // terrain and movers have no colour at a hit yet
inline constexpr float kSunIrradiance = kPi;                          // on a surface facing the sun: a white matte surface then has radiance 1
inline constexpr float kSkyRadiance[3] = {0.25f, 0.33f, 0.50f};       // constant sky; the sun disc is not part of it (the sun is counted by the shadow ray only)
inline constexpr uint32_t kBounces = 3;                               // indirect bounces after the camera hit; the ray leaving the last one only collects sky

// Solid angle of the sun's cap; the sun ray's pdf is 1 / this.
inline float sunSolidAngle() { return 2.0f * kPi * (1.0f - std::cos(kSunHalfAngle)); }

// pcg-style integer hash (Jarzynski/Olano), applied to a counter: no state between draws.
constexpr uint32_t hash32(uint32_t v) {
    v = v * 747796405u + 2891336453u;
    const uint32_t w = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return (w >> 22u) ^ w;
}
constexpr uint32_t hashCounter(uint32_t px, uint32_t py, uint32_t sample, uint32_t bounce, uint32_t dim) {
    uint32_t h = hash32(px ^ hash32(py ^ 0x9e3779b9u));
    h = hash32(h ^ hash32(sample + 0x85ebca6bu));
    return hash32(h ^ (bounce * 0x27d4eb2fu + dim * 0x165667b1u));
}
// [0, 1): the top 24 bits.
constexpr float toUnit(uint32_t h) { return static_cast<float>(h >> 8u) * (1.0f / 16777216.0f); }

// Cosine-weighted direction about +z: pdf = cos / pi.
inline void cosineHemisphere(float u1, float u2, float out[3]) {
    const float r = std::sqrt(u1), phi = 2.0f * kPi * u2;
    out[0] = r * std::cos(phi);
    out[1] = r * std::sin(phi);
    out[2] = std::sqrt(std::fmax(0.0f, 1.0f - u1));
}
// Uniform direction over the cap of half-angle `halfAngle` about +z: pdf = 1 / solid angle.
inline void sunDisc(float u1, float u2, float halfAngle, float out[3]) {
    const float cosMax = std::cos(halfAngle);
    const float z = 1.0f - u1 * (1.0f - cosMax), r = std::sqrt(std::fmax(0.0f, 1.0f - z * z)), phi = 2.0f * kPi * u2;
    out[0] = r * std::cos(phi);
    out[1] = r * std::sin(phi);
    out[2] = z;
}

}  // namespace mc2::pt

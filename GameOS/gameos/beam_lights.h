#pragma once
#include "gos_terrain_lighting.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace mc2::beam_lights {
inline constexpr unsigned kBudget = 256;   // a 12-mech fight of 400 wu beams: 15 samples per beam plus an impact each (12 x 16 = 192)
inline constexpr float kImpactDuration = 0.16f;
inline constexpr float kSampleSpacing = 28.0f;   // target distance between samples along a beam (light radius is 70)
inline constexpr float kRefSpacing = 55.0f;      // the spacing the per-sample radiance was tuned at
inline constexpr unsigned kMaxSamples = 24;      // 600 wu beams keep <= 28 wu spacing against the 70 wu radius
inline constexpr unsigned kLegacyBudget = 32;       // BeamLighting off: the earlier caps and night gain
inline constexpr unsigned kLegacyMaxSamples = 10;
inline constexpr float kLegacyGain = 2.0f;
inline constexpr float kMergeRadius = 10.0f;     // only near-coincident samples (crossing beams, impacts) fold together

// Render-frame values only: no registry slots, persistent emitters or sim state.
struct Segment {
    std::array<float, 3> start{}, end{};
    uint32_t rgb = 0;
    float remaining = 0;
    bool impact = false;
    float gain = 1.0f;   // look multiplier on the radiance, applied at night only by the caller (1 = original strength)
    float radius = 1.0f; // look multiplier on light radius and sample spacing (night only, set by the caller; radiance per overlap is kept)
};

class Pool {
public:
    std::array<gos_terrain_lighting::GpuTerrainLight, kBudget> lights{};
    unsigned count = 0;
    unsigned budget = kBudget;         // the BeamLighting option off restores the legacy caps below
    unsigned maxSamples = kMaxSamples;

    template<class Visible>
    void add(const Segment& beam, Visible visible) {
        const float fade = std::clamp(beam.remaining / kImpactDuration, 0.0f, 1.0f);
        if (!(fade > 0)) return;
        float length2 = 0;
        for (unsigned a = 0; a < 3; ++a) {
            const float d = beam.end[a] - beam.start[a];
            length2 += d * d;
        }
        if (!std::isfinite(length2)) return;
        // Samples sit a third to a half of the light radius apart so their overlap reads as one continuous glow along the
        // beam; each carries its share (spacing / kRefSpacing) of the former 55-unit sample's radiance.
        const unsigned n = beam.impact ? 1u : static_cast<unsigned>(
            std::clamp(std::ceil(std::sqrt(length2) / (kSampleSpacing * beam.radius)), 1.0f, static_cast<float>(maxSamples)));
        const float spacing = beam.impact ? 1.0f : std::sqrt(length2) / n;
        const float share = beam.impact ? 1.0f : std::min(1.0f, spacing / (kRefSpacing * beam.radius));
        for (unsigned i = 0; i < n; ++i) {
            gos_terrain_lighting::GpuTerrainLight light{};
            const float t = beam.impact ? 1.0f : (i + 0.5f) / n;
            for (unsigned a = 0; a < 3; ++a)
                light.position[a] = beam.start[a] + (beam.end[a] - beam.start[a]) * t;
            if (!visible(light.position)) continue;
            light.lightType = 1;
            light.closeDistance = 8.0f * std::min(1.0f, beam.radius);
            light.farDistance = (beam.impact ? 85.0f : 70.0f) * beam.radius;
            light.oneOverDistance = 1.0f / (light.farDistance - light.closeDistance);
            // Fold radiance into color, allowing max-channel merging without whiteout.
            const float strength = (beam.impact ? 0.30f : 0.12f) * fade * share * beam.gain;
            for (unsigned a = 0; a < 3; ++a)
                light.color[a] = ((beam.rgb >> (16 - 8 * a)) & 255u) / 255.0f * strength;
            light.intensity = 1.0f;
            bool merged = false;
            for (unsigned j = 0; j < count; ++j) {
                auto& old = lights[j];
                float d2 = 0;
                for (unsigned a = 0; a < 3; ++a) {
                    const float d = old.position[a] - light.position[a];
                    d2 += d * d;
                }
                if (d2 > kMergeRadius * kMergeRadius) continue;
                for (unsigned a = 0; a < 3; ++a)
                    old.color[a] = std::max(old.color[a], light.color[a]);
                old.farDistance = std::max(old.farDistance, light.farDistance);
                old.oneOverDistance = 1.0f / (old.farDistance - old.closeDistance);
                merged = true;
                break;
            }
            if (!merged && count < budget) lights[count++] = light;
        }
    }
};
// Main-thread extract hook: the terrain vertex pack precedes projectile packets.
// Append only after those packets exist, before the render frame is frozen.
void appendFrameLights();
} // namespace mc2::beam_lights

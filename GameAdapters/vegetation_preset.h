#pragma once
// Ground-cover look presets: one named JSON (data/vegetation/presets/<name>.json) picks the density, height, clumping,
// colour and wind of the grass and the size and placement of the scattered rocks. MC2_GROUND_COVER=<name> selects it.
// Absent or invalid values keep the shipped meadow look, so a mod preset can name only what it changes.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include "../3rdparty/include/nlohmann/json.hpp"

namespace mc2::vegetation {

struct GroundCover {
    bool active = false;
    // Clump layer (shrubs and grass tufts under the stock trees).
    float clumpKeep = 1.0f, woodyKeep = 1.0f;
    // Meadow field. spacing/height <= 0 keep the biome schema's values.
    float fieldSpacing = 0.0f, fieldHeight = 0.0f, fieldKeep = 1.0f, flowers = 1.0f;
    // Tuft noise: below gapBelow is bare ground, above it the blade height ramps from heightLow to heightHigh over rampWidth.
    float gapBelow = 0.14f, gapScale = 14.0f, heightLow = 0.85f, heightHigh = 1.10f, rampWidth = 0.50f;
    // Rocks: per100 = pebbles and rocks per 100x100 world units; radii in world units.
    float rocksPer100 = 0.0f, rockMin = 0.5f, rockMax = 1.5f, boulderChance = 0.0f, boulderMin = 3.0f, boulderMax = 7.0f;
    float satellites = 0.0f, slopeBoost = 0.0f, rockCluster = 0.0f, rockTone = 0.5f;
    // Shader look: wind and lift are multipliers (1 = shipped), dry 0..1 bleaches the sward, variation scales colour contrast.
    float wind = 1.0f, dry = 0.0f, variation = 1.0f, lift = 1.0f;
};

[[nodiscard]] inline float presetNumber(const nlohmann::json& o, std::string_view key, float fallback, float lo, float hi) {
    if (!o.is_object() || !o.contains(key) || !o[key].is_number()) return fallback;
    return std::clamp(o[key].get<float>(), lo, hi);
}

[[nodiscard]] inline GroundCover readGroundCover(const nlohmann::json& doc) {
    GroundCover g;
    if (!doc.is_object()) return g;
    g.active = true;
    static const nlohmann::json none = nlohmann::json::object();
    const auto sub = [&](std::string_view key) -> const nlohmann::json& { return doc.contains(key) && doc[key].is_object() ? doc[key] : none; };
    const auto& c = sub("clumps"); const auto& f = sub("field"); const auto& r = sub("rocks"); const auto& l = sub("look");
    g.clumpKeep = presetNumber(c, "keep", g.clumpKeep, 0, 1);
    g.woodyKeep = presetNumber(c, "woody_keep", g.woodyKeep, 0, 1);
    g.fieldSpacing = presetNumber(f, "spacing", g.fieldSpacing, 0, 32);
    g.fieldHeight = presetNumber(f, "height", g.fieldHeight, 0, 14);
    g.fieldKeep = presetNumber(f, "keep", g.fieldKeep, 0, 1);
    g.flowers = presetNumber(f, "flowers", g.flowers, 0, 1);
    g.gapBelow = presetNumber(f, "gap_below", g.gapBelow, 0, 0.95f);
    g.gapScale = presetNumber(f, "gap_scale", g.gapScale, 4, 400);
    g.heightLow = presetNumber(f, "height_low", g.heightLow, 0.05f, 3);
    g.heightHigh = presetNumber(f, "height_high", g.heightHigh, 0.05f, 3);
    g.rampWidth = presetNumber(f, "ramp_width", g.rampWidth, 0.02f, 1);
    g.rocksPer100 = presetNumber(r, "per100", g.rocksPer100, 0, 60);
    g.rockMin = presetNumber(r, "min", g.rockMin, 0.1f, 20);
    g.rockMax = std::max(g.rockMin, presetNumber(r, "max", g.rockMax, 0.1f, 20));
    g.boulderChance = presetNumber(r, "boulder_chance", g.boulderChance, 0, 1);
    g.boulderMin = presetNumber(r, "boulder_min", g.boulderMin, 0.5f, 40);
    g.boulderMax = std::max(g.boulderMin, presetNumber(r, "boulder_max", g.boulderMax, 0.5f, 40));
    g.satellites = presetNumber(r, "satellites", g.satellites, 0, 8);
    g.slopeBoost = presetNumber(r, "slope_boost", g.slopeBoost, 0, 12);
    g.rockCluster = presetNumber(r, "cluster", g.rockCluster, 0, 1);
    g.rockTone = presetNumber(r, "tone", g.rockTone, 0, 1);
    g.wind = presetNumber(l, "wind", g.wind, 0, 2);
    g.dry = presetNumber(l, "dry", g.dry, 0, 1);
    g.variation = presetNumber(l, "variation", g.variation, 0, 2);
    g.lift = presetNumber(l, "lift", g.lift, 0.5f, 1.5f);
    return g;
}

// Blade height factor at tuft noise value `tuft` (0..1); 0 = bare ground.
[[nodiscard]] inline float groundTuftHeight(const GroundCover& g, float tuft) {
    if (tuft < g.gapBelow) return 0.0f;
    return g.heightLow + (g.heightHigh - g.heightLow) * std::clamp((tuft - g.gapBelow) / g.rampWidth, 0.0f, 1.0f);
}

// The four look bytes the vegetation shaders read (flags.y): wind, dry, variation, lift. 128 = x1 for wind, variation and lift.
[[nodiscard]] inline uint32_t packLook(const GroundCover& g) {
    const auto byte = [](float v) { return static_cast<uint32_t>(std::clamp(std::lround(v), 0l, 255l)); };
    return byte(g.wind * 128.0f) | byte(g.dry * 255.0f) << 8 | byte(g.variation * 128.0f) << 16 | byte(g.lift * 128.0f) << 24;
}
inline constexpr uint32_t kNeutralLook = 128u | 128u << 16 | 128u << 24;   // wind x1, dry 0, variation x1, lift x1

// atlasFrame of a rock instance: bits 6 and 7 together (never set together for cards); low bits pick the silhouette.
inline constexpr unsigned kRockFrame = 0xC0u;

} // namespace mc2::vegetation

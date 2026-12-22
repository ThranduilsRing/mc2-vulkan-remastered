#pragma once
// GameOS/gameos/utils/colour_grade.h
// COLOUR GRADE (owner 12-21 "our color grading is off"): the ColourGrade option 0-3 as PURE MATH plus the mission-load latch.
// (value, day weight) -> the settings the terrain tint, the day sky and the composite consume. Value 0 or weight 0 returns the EXACT
// neutral, so night and the default stay pixel-identical. Day weight = lighting.daylightLevel.
//
// Lifecycle: Terrain::init calls reset() at every mission load; the first publishFrameLightState after it calls capture() with the
// option and that mission's daylight level. Until then, and after a reset, every consumer reads neutral. One latch feeds terrain, sky,
// composite and the water reflection key, so a moving daylight value never chases the terrain bake.
namespace colour_grade {

struct Settings {
    float tintScale;       // multiplies the terrain material tint strength scale
    float skyEncode;       // 0 = linear sky as before, 1 = sRGB encoded
    float gain[3];
    float shadows[3];
    float highlights[3];
};

constexpr Settings kNeutral{1.0f, 0.0f, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};

namespace detail {
constexpr Settings kPreset[4] = {
    kNeutral,
    {0.25f, 1.0f, {1.00f, 1.00f, 1.00f}, {1, 1, 1}, {1.00f, 1.00f, 1.00f}},   // 1 Painted
    {0.25f, 1.0f, {1.02f, 1.00f, 0.98f}, {1, 1, 1}, {1.02f, 1.00f, 0.97f}},   // 2 Warm afternoon
    {0.00f, 1.0f, {1.00f, 1.00f, 1.00f}, {1, 1, 1}, {1.00f, 1.00f, 1.00f}},   // 3 Fully painted
};
constexpr float lerp(float a, float b, float t) { return a + (b - a) * t; }
}

constexpr Settings settings(int value, float dayWeight) {
    if (value <= 0 || value > 3 || !(dayWeight > 0.0f)) return kNeutral;
    const float w = dayWeight > 1.0f ? 1.0f : dayWeight;
    const Settings& p = detail::kPreset[value];
    Settings s = kNeutral;
    s.tintScale = detail::lerp(1.0f, p.tintScale, w);
    s.skyEncode = detail::lerp(0.0f, p.skyEncode, w);
    for (int i = 0; i < 3; ++i) {
        s.gain[i] = detail::lerp(1.0f, p.gain[i], w);
        s.shadows[i] = detail::lerp(1.0f, p.shadows[i], w);
        s.highlights[i] = detail::lerp(1.0f, p.highlights[i], w);
    }
    return s;
}

struct Latch {
    Settings s = kNeutral;
    bool pending = true;
};
inline Latch& latch() { static Latch l; return l; }
inline void reset() { latch() = Latch{}; }
inline void capture(int value, float dayWeight) {
    Latch& l = latch();
    if (!l.pending) return;
    l.s = settings(value, dayWeight);
    l.pending = false;
}
inline const Settings& latched() { return latch().s; }
// The terrain tint scale in effect: a mission biome owns its own tints and is exempt.
inline float effectiveTintScale(bool biomeActive) { return biomeActive ? 1.0f : latched().tintScale; }

}  // namespace colour_grade

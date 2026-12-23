#pragma once
// GameOS/gameos/utils/colour_grade.h
// COLOUR GRADE (owner 12-21 "our color grading is off"): the ColourGrade option 0-3 as PURE MATH plus the mission-load latch.
// (value, day weight, night sky) -> the settings the terrain tint, the day sky and the composite consume. Value 0 or weight 0 returns the
// EXACT neutral, so night missions and value 0 stay pixel-identical to the ungraded build. Ships 1 (owner 12-22).
//
// Lifecycle: Terrain::init calls reset() at every mission load (fresh start and quickload); the first publishFrameLightState after it calls
// capture() with the option, the mission's day weight and whether its sky is a night sky. Until then, and after a reset, every consumer reads
// neutral. One latch feeds terrain, sky, composite and the water reflection key, so a moving daylight value never chases the terrain bake.
#include "terrain_daylight.h"
#include "../../../mclib/mission_light_profile.h"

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

// nightSky: the mission draws a night HDRI under a day sun (mc2_13: pitch 37, sky 5 night_moon). Its sky keeps the linear encode;
// the ground tint and the composite still follow the sun.
constexpr Settings settings(int value, float dayWeight, bool nightSky = false) {
    if (value <= 0 || value > 3 || !(dayWeight > 0.0f)) return kNeutral;
    const float w = dayWeight > 1.0f ? 1.0f : dayWeight;
    const Settings& p = detail::kPreset[value];
    Settings s = kNeutral;
    s.tintScale = detail::lerp(1.0f, p.tintScale, w);
    s.skyEncode = nightSky ? 0.0f : detail::lerp(0.0f, p.skyEncode, w);
    for (int i = 0; i < 3; ++i) {
        s.gain[i] = detail::lerp(1.0f, p.gain[i], w);
        s.shadows[i] = detail::lerp(1.0f, p.shadows[i], w);
        s.highlights[i] = detail::lerp(1.0f, p.highlights[i], w);
    }
    return s;
}

// The day weight of a mission from its AUTHORED sun only: the daylight level with the runtime night factor the sun alone would give.
// The live factor is not used: rain raises it while it falls (code/weather.cpp), so a latch taken in rain would grade a day mission as
// dusk, and a quickload in dry weather would grade the same mission differently. Equal to lighting.daylightLevel when it is dry.
inline float missionDayWeight(float authoredPitchDeg) {
    return terrain_daylight::level(authoredPitchDeg, false, mc2_mission_light::nightFromSun(authoredPitchDeg));
}

struct Latch {
    Settings s = kNeutral;
    bool pending = true;
};
inline Latch& latch() { static Latch l; return l; }
inline void reset() { latch() = Latch{}; }
// Mission end: neutral, and no capture until the next Terrain::init re-arms the latch (the menus draw through the same composite).
inline void endMission() { latch() = Latch{kNeutral, false}; }
// True when this call latched (the first after a reset), so the caller logs once per mission load.
inline bool capture(int value, float dayWeight, bool nightSky = false) {
    Latch& l = latch();
    if (!l.pending) return false;
    l.s = settings(value, dayWeight, nightSky);
    l.pending = false;
    return true;
}
// A lighting preset (toy scene) is a mission load with an explicit night state: its weight is the daylight level of that state, and a
// night preset keeps the linear sky whatever its sun pitch says. Returns the settings it latched.
inline const Settings& capturePreset(int value, float pitchDeg, bool night, float nightFactor) {
    reset();
    capture(value, terrain_daylight::level(pitchDeg, night, nightFactor), night);
    return latch().s;
}
inline const Settings& latched() { return latch().s; }
// The terrain tint scale in effect: a mission biome owns its own tints and is exempt.
inline float effectiveTintScale(bool biomeActive) { return biomeActive ? 1.0f : latched().tintScale; }

}  // namespace colour_grade

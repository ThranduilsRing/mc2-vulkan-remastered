#include "doctest.h"
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include "colour_grade.h"
#include "../../tools/toy_scene/ToySceneHost.h"

namespace cg = colour_grade;

static bool sameBits(const cg::Settings& a, const cg::Settings& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

TEST_CASE("colour grade/value 0 is exactly neutral at every weight") {
    for (float w : {0.0f, 0.3f, 1.0f, 2.0f}) CHECK(sameBits(cg::settings(0, w), cg::kNeutral));
}

TEST_CASE("colour grade/weight 0 is exactly neutral for every value") {
    for (int v = 0; v <= 3; ++v) CHECK(sameBits(cg::settings(v, 0.0f), cg::kNeutral));
    CHECK(sameBits(cg::settings(2, -1.0f), cg::kNeutral));
    CHECK(sameBits(cg::settings(9, 1.0f), cg::kNeutral));
}

TEST_CASE("colour grade/presets at full day weight: every field against the brief's table (RULING 12-21 item 4)") {
    // tint, sky encode, gain, shadows, highlights. Weight 1 gives the preset exactly (a + (b - a) * 1 is exact for these values).
    const cg::Settings expected[4] = {
        {1.00f, 0.0f, {1.00f, 1.00f, 1.00f}, {1, 1, 1}, {1.00f, 1.00f, 1.00f}},   // 0 Original tint
        {0.25f, 1.0f, {1.00f, 1.00f, 1.00f}, {1, 1, 1}, {1.00f, 1.00f, 1.00f}},   // 1 Painted ground (ships, owner 12-22)
        {0.25f, 1.0f, {1.02f, 1.00f, 0.98f}, {1, 1, 1}, {1.02f, 1.00f, 0.97f}},   // 2 Warm afternoon
        {0.00f, 1.0f, {1.00f, 1.00f, 1.00f}, {1, 1, 1}, {1.00f, 1.00f, 1.00f}},   // 3 Fully painted
    };
    for (int v = 0; v <= 3; ++v) {
        CAPTURE(v);
        CHECK(sameBits(cg::settings(v, 1.0f), expected[v]));
    }
}

TEST_CASE("colour grade/a night sky under a day sun keeps the linear sky; ground and composite still follow the sun") {
    // mc2_13: pitch 37 (weight 1), sky 5 = night_moon.
    for (int v = 1; v <= 3; ++v) {
        CAPTURE(v);
        const auto night = cg::settings(v, 1.0f, true), day = cg::settings(v, 1.0f, false);
        CHECK(night.skyEncode == 0.0f);
        CHECK(day.skyEncode == 1.0f);
        CHECK(night.tintScale == day.tintScale);
        CHECK(std::memcmp(night.gain, day.gain, sizeof day.gain) == 0);
        CHECK(std::memcmp(night.highlights, day.highlights, sizeof day.highlights) == 0);
    }
}

TEST_CASE("colour grade/the mission day weight comes from the authored sun, not from rain at load") {
    // A day mission loaded while it rains: the live night factor is raised (weather.cpp) and the daylight level drops to .25.
    CHECK(terrain_daylight::level(50.0f, false, 0.75f) == doctest::Approx(0.25f));
    CHECK(cg::missionDayWeight(50.0f) == 1.0f);
    // Dry, it equals the published daylight level: full day, the mc2_09 dusk sun (pitch 22.5) and the mc2_10 horizon night.
    for (float pitch : {50.0f, 37.0f, 22.5f, 180.0f}) {
        CAPTURE(pitch);
        CHECK(cg::missionDayWeight(pitch) == terrain_daylight::level(pitch, false, mc2_mission_light::nightFromSun(pitch)));
    }
    CHECK(cg::missionDayWeight(22.5f) == doctest::Approx(0.8333f).epsilon(0.001));
    CHECK(cg::missionDayWeight(180.0f) == 0.0f);
}

TEST_CASE("colour grade/mission end is neutral and stays closed until the next load re-arms it") {
    cg::reset(); cg::capture(2, 1.0f);
    CHECK(cg::latched().gain[0] == 1.02f);
    cg::endMission();
    CHECK(sameBits(cg::latched(), cg::kNeutral));
    CHECK_FALSE(cg::capture(2, 1.0f));   // a menu camera publish latches nothing
    CHECK(sameBits(cg::latched(), cg::kNeutral));
    cg::reset();
    CHECK(cg::capture(2, 1.0f));
    CHECK(cg::latched().gain[0] == 1.02f);
    cg::reset();
}

TEST_CASE("colour grade/dusk weight lerps from neutral") {
    const auto s = cg::settings(3, 0.5f);
    CHECK(s.tintScale == doctest::Approx(0.5f));
    CHECK(s.skyEncode == doctest::Approx(0.5f));
}

TEST_CASE("colour grade/latch: neutral until captured, captures once, reset re-arms") {
    cg::reset();
    CHECK(sameBits(cg::latched(), cg::kNeutral));
    cg::capture(3, 1.0f);
    CHECK(cg::latched().tintScale == 0.0f);
    cg::capture(1, 1.0f);                       // a later publish in the same mission changes nothing
    CHECK(cg::latched().tintScale == 0.0f);
    cg::reset();                                // next mission load
    CHECK(sameBits(cg::latched(), cg::kNeutral));
    cg::capture(2, 0.0f);                       // night mission: neutral whatever the option says
    CHECK(sameBits(cg::latched(), cg::kNeutral));
    cg::reset();
    cg::capture(1, 1.0f);                       // same mission reloaded with a changed option
    CHECK(cg::latched().tintScale == doctest::Approx(0.25f));
}

// One process, four mission loads in a row (the chain the game run cannot show in 60 s): each step must give terrain, sky and composite
// the settings of THAT mission, never the previous one's. Terrain::init's reset() is what re-arms the latch between them.
TEST_CASE("colour grade/chain of mission loads: biome, day, night, day with another option each get their own settings") {
    struct Step { int value; float weight; bool nightSky; bool biome; };
    const Step steps[] = {
        {1, 1.0f, false, true},    // biome mission at day: terrain exempt (1.0), sky and composite graded
        {1, 1.0f, false, false},   // day map: tint 0.25, sky encoded
        {1, 0.0f, false, false},   // night map: everything neutral, the day look must be gone
        {3, 1.0f, false, false},   // the day map again with another option value
    };
    for (const Step& st : steps) {
        cg::reset();   // Terrain::init
        CHECK(cg::capture(st.value, st.weight, st.nightSky));
        const cg::Settings want = cg::settings(st.value, st.weight, st.nightSky);
        CHECK(cg::effectiveTintScale(st.biome) == (st.biome ? 1.0f : want.tintScale));
        CHECK(cg::latched().skyEncode == want.skyEncode);
        CHECK(sameBits(cg::latched(), want));
    }
    // the last step is value 3 at full weight, the night step in the middle is exactly neutral
    CHECK(cg::latched().tintScale == 0.0f);
    cg::reset(); cg::capture(1, 0.0f);
    CHECK(sameBits(cg::latched(), cg::kNeutral));
    CHECK(cg::latched().skyEncode == 0.0f);
    cg::reset();
}

TEST_CASE("colour grade/a biome mission is exempt from the tint scale, and the exemption is per call") {
    cg::reset(); cg::capture(3, 1.0f);
    CHECK(cg::effectiveTintScale(true) == 1.0f);
    CHECK(cg::effectiveTintScale(false) == 0.0f);
    cg::reset();
}

// 910 tip review 12-22 #1: the toy's lighting presets are mission loads with an explicit night state; the night preset (pitch 40, night)
// must not get the day look, for every option value.
TEST_CASE("colour grade/every shipped toy lighting preset latches by its own night state") {
    for (const toy_scene::LightPreset& p : toy_scene::kPresets) {
        for (int value = 0; value <= 3; ++value) {
            const cg::Settings& got = cg::capturePreset(value, p.pitch, p.night, p.nightFactor);
            if (p.night) {
                CHECK_MESSAGE(sameBits(got, cg::kNeutral), p.name << " value " << value);
                CHECK(cg::effectiveTintScale(false) == 1.0f);
            } else {
                const float w = terrain_daylight::level(p.pitch, false, p.nightFactor);
                CHECK_MESSAGE(sameBits(got, cg::settings(value, w, false)), p.name << " value " << value);
            }
        }
    }
    cg::reset();
}

// 910 tip review 12-22 #2: an editor sky change re-arms the latch, so the sky encode follows the new set in both directions.
TEST_CASE("colour grade/an editor sky change re-latches the sky encode, day to night and night to day, under one day sun") {
    cg::reset(); cg::capture(1, 1.0f, false);          // sky 4 (day set) at a day sun
    CHECK(cg::latched().skyEncode == 1.0f);
    cg::reset(); cg::capture(1, 1.0f, true);           // the editor changes to sky 5 (night set): reset, next publish
    CHECK(cg::latched().skyEncode == 0.0f);
    CHECK(cg::latched().tintScale == cg::settings(1, 1.0f, true).tintScale);
    cg::reset(); cg::capture(1, 1.0f, false);          // and back
    CHECK(cg::latched().skyEncode == 1.0f);
    cg::reset();
}

TEST_CASE("colour grade/source pin: the editor re-arms the latch where it changes the sky") {
    std::ifstream in(std::string(MC2_COLOUR_SOURCE_ROOT) + "/editor/EditorCamera.h");
    REQUIRE(in.good());
    std::stringstream ss; ss << in.rdbuf();
    const std::string src = ss.str();
    const size_t at = src.find("GameAdapters::Sky::setSkyNumber(");
    REQUIRE(at != std::string::npos);
    const size_t close = src.find('}', at);
    const std::string body = src.substr(at, close - at);
    CHECK(body.find("colour_grade::reset()") != std::string::npos);
}

TEST_CASE("colour grade/source pin: the toy latches a preset through its own night state") {
    std::ifstream in(std::string(MC2_COLOUR_SOURCE_ROOT) + "/tools/toy_scene/main.cpp");
    REQUIRE(in.good());
    std::stringstream ss; ss << in.rdbuf();
    CHECK(ss.str().find("capturePreset(mc2::options::current().colourGrade, preset.pitch, preset.night, preset.nightFactor)") != std::string::npos);
}

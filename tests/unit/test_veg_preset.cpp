// Ground-cover presets (GameAdapters/vegetation_preset.h): parsing bounds, neutral look bytes, and the rock frame marker (offline, header-only).
#include "doctest.h"
#include "GameAdapters/vegetation_clumps.h"
#include "GameAdapters/vegetation_hardsurface.h"
#include "GameAdapters/vegetation_preset.h"

using namespace mc2::vegetation;

TEST_CASE("ground cover preset defaults reproduce the shipped meadow") {
    const GroundCover g = readGroundCover(nlohmann::json::object());
    CHECK(g.active);
    CHECK(packLook(g) == kNeutralLook);
    for (float tuft : {0.0f, 0.1f, 0.14f, 0.3f, 0.64f, 1.0f}) CHECK(groundTuftHeight(g, tuft) == doctest::Approx(fieldTuftHeight(tuft)));
    CHECK_FALSE(readGroundCover(nlohmann::json()).active);
}

TEST_CASE("ground cover preset values are clamped and read by name") {
    const auto g = readGroundCover(nlohmann::json::parse(R"({"field":{"spacing":99,"height":-3,"keep":0.5},"rocks":{"per100":4,"min":2,"max":1},"look":{"wind":9,"dry":0.5}})"));
    CHECK(g.fieldSpacing == 32.0f);
    CHECK(g.fieldHeight == 0.0f);
    CHECK(g.fieldKeep == 0.5f);
    CHECK(g.rocksPer100 == 4.0f);
    CHECK(g.rockMax >= g.rockMin);
    const uint32_t look = packLook(g);
    CHECK((look & 255u) == 255u);          // wind 2.0 (the cap) = 256 clamps to the byte
    CHECK(((look >> 8) & 255u) == 128u);   // dry 0.5
}

TEST_CASE("rock frames never collide with a card frame the placement emits") {
    for (unsigned role = 0; role < 4; ++role) for (unsigned frame = 0; frame < 16; ++frame)
        for (unsigned flags : {0u, kWeedFlagBit, 128u}) CHECK(((frame | role << 4 | flags) & kRockFrame) != kRockFrame);
    for (unsigned type = 0; type < 4; ++type) CHECK(((kRockFrame | type) & 0xF8u) == kRockFrame);   // no field, role or fringe bits
}

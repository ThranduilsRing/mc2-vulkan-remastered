// VEGETATION-06.2: the pure part of the GroundScatter boundary (offline, no GPU).
#include "doctest.h"
#include "GameAdapters/GroundScatter.h"

using namespace GameAdapters::GroundScatter;

TEST_CASE("deriveActive: module off forces everything off") {
    for (bool cards : {false, true}) for (const char* name : {"", "pebbles", "meadow"}) {
        const ActiveConfig a = deriveActive(false, cards, name);
        CHECK(a.groundCover == Level::Off);
        CHECK(a.rocks == Level::Off);
    }
}

TEST_CASE("deriveActive: the shipped default (pebbles preset, cards off) is rocks only") {
    const ActiveConfig a = deriveActive(true, false, "pebbles");
    CHECK(a.groundCover == Level::Off);
    CHECK(a.rocks == Level::Low);
}

TEST_CASE("deriveActive: nothing configured is Off; cards alone is cover only; a named preset is both") {
    const ActiveConfig none = deriveActive(true, false, "");
    CHECK(none.groundCover == Level::Off);
    CHECK(none.rocks == Level::Off);
    const ActiveConfig nullName = deriveActive(true, false, std::string_view{});
    CHECK(nullName.groundCover == Level::Off);
    CHECK(nullName.rocks == Level::Off);
    const ActiveConfig cards = deriveActive(true, true, "");
    CHECK(cards.groundCover == Level::Low);
    CHECK(cards.rocks == Level::Off);
    const ActiveConfig meadow = deriveActive(true, false, "meadow");
    CHECK(meadow.groundCover == Level::Low);
    CHECK(meadow.rocks == Level::Low);
}

TEST_CASE("reconfigure: every field applies on the next mission load, whatever changes") {
    const ActiveConfig active{Level::Off, Level::Low};
    for (Level g : {Level::Off, Level::Low, Level::High}) for (Level r : {Level::Off, Level::Low, Level::High}) {
        const ApplyReport rep = reconfigure(RequestedConfig{g, r}, active);
        CHECK(rep.groundCover == Apply::NextMissionLoad);
        CHECK(rep.rocks == Apply::NextMissionLoad);
    }
}

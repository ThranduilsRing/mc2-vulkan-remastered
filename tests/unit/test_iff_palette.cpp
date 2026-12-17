// ACCESS-14: the Default IFF palette is exactly the colours the tactical map drew before code/iff_palette.h
// (literals copied from gametacmap.cpp at 00f67213c2); the other palettes never reuse one colour for two relations.
#include "doctest.h"
#include "../../code/iff_palette.h"

using namespace mc2::iff;

TEST_CASE("iff palette: Default equals the stock tactical-map colours") {
    CHECK(blipColor(Relation::Own, false) == 0xff00cc00u);
    CHECK(blipColor(Relation::Own, true) == 0xff4bff4bu);
    CHECK(ringColor(Relation::Own) == 0xff00cc00u);
    CHECK(blipColor(Relation::Ally, false) == 0xff0000ccu);
    CHECK(blipColor(Relation::Ally, true) == 0xff4b4bffu);
    CHECK(ringColor(Relation::Ally) == 0xff0000ccu);
    CHECK(blipColor(Relation::Neutral, false) == 0xff0000ffu);
    CHECK(blipColor(Relation::Neutral, true) == 0xff4c4cffu);
    CHECK(ringColor(Relation::Neutral) == 0xff0000ffu);
    CHECK(blipColor(Relation::Enemy, false) == 0xffff0000u);
    CHECK(blipColor(Relation::Enemy, true) == 0xffff3f3fu);
    CHECK(ringColor(Relation::Enemy) == 0xffff0000u);
}

TEST_CASE("iff palette: every palette is opaque and keeps the four relations apart") {
    for (int p = 0; p < kPaletteCount; ++p) {
        const auto palette = static_cast<Palette>(p);
        for (int a = 0; a < kRelationCount; ++a) {
            const Colors& ca = colors(static_cast<Relation>(a), palette);
            CHECK((ca.blip >> 24) == 0xffu);
            CHECK((ca.blipSelected >> 24) == 0xffu);
            CHECK((ca.ring >> 24) == 0xffu);
            CHECK(ca.blip != ca.blipSelected);
            for (int b = a + 1; b < kRelationCount; ++b) {
                const Colors& cb = colors(static_cast<Relation>(b), palette);
                CHECK(ca.blip != cb.blip);
                CHECK(ca.blipSelected != cb.blipSelected);
                CHECK(ca.ring != cb.ring);
            }
        }
    }
}

// ACCESS-02 slice 2: the options pick the palette and the shape cues; both default to the stock map.
TEST_CASE("iff palette: the IffPalette option value picks a palette, anything else reads Default") {
    CHECK(paletteFromOption(0) == Palette::Default);
    CHECK(paletteFromOption(1) == Palette::Deuteranopia);
    CHECK(paletteFromOption(2) == Palette::Protanopia);
    CHECK(paletteFromOption(3) == Palette::Tritanopia);
    CHECK(paletteFromOption(-1) == Palette::Default);
    CHECK(paletteFromOption(kPaletteCount) == Palette::Default);
}

TEST_CASE("iff shapes: enemy and neutral get distinct cues, own and ally keep the plain blip") {
    CHECK(cueFor(Relation::Own) == Cue::None);
    CHECK(cueFor(Relation::Ally) == Cue::None);
    CHECK(cueFor(Relation::Enemy) == Cue::Diamond);
    CHECK(cueFor(Relation::Neutral) == Cue::Bar);
    Segment seg[4];
    CHECK(cueSegments(Cue::None, 10.f, 10.f, 2.f, seg) == 0);
    REQUIRE(cueSegments(Cue::Diamond, 10.f, 20.f, 2.f, seg) == 4);
    // a closed diamond around the blip: each segment ends where the next starts, and it reaches kCueReach half-sizes out
    for (int s = 0; s < 4; ++s) {
        CHECK(seg[s].x1 == seg[(s + 1) % 4].x0);
        CHECK(seg[s].y1 == seg[(s + 1) % 4].y0);
    }
    CHECK(seg[0].y0 == doctest::Approx(20.f - 2.f * kCueReach));
    CHECK(seg[1].x0 == doctest::Approx(10.f + 2.f * kCueReach));
    REQUIRE(cueSegments(Cue::Bar, 10.f, 20.f, 2.f, seg) == 1);
    CHECK(seg[0].y0 == seg[0].y1);
    CHECK(seg[0].y0 > 20.f + 2.f);   // under the blip, clear of its 4 px square
}

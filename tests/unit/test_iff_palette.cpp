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

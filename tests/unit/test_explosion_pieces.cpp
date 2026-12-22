#include "doctest.h"
#include "explosion_pieces.h"
#include <limits>
#include <initializer_list>

TEST_CASE("explosion pieces bound malformed values and retain subtraction rounding") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (float chunk : {0.0f, -1.0f, nan, inf, 1e-7f, 0.0001f}) {
        mc2::explosion::Pieces pieces(10, chunk);
        CHECK(pieces.amount() == 5);
        int hits = 0;
        while (pieces.next()) ++hits;
        CHECK(hits == 2);
    }
    for (float damage : {2e8f, 1e9f, inf, nan}) {
        mc2::explosion::Pieces pieces(damage, 5);
        int hits = 0;
        while (pieces.next()) ++hits;
        CHECK(hits == (std::isfinite(damage) ? 30000 : 0));
    }
    mc2::explosion::Pieces rounded(3, 0.1f);
    int hits = 0;
    while (rounded.next()) ++hits;
    CHECK(hits == 31);
}

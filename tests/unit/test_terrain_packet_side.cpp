#include "doctest.h"
#include "terrain_packet_side.h"

TEST_CASE("terrain load: packet must hold an exact square vertex grid") {
    constexpr size_t v = 12;
    CHECK(mc2terrain::exactSquareSide(3600 * v, v) == 60);
    CHECK(mc2terrain::exactSquareSide(1 * v, v) == 1);
    CHECK(mc2terrain::exactSquareSide(3602 * v, v) == 0);      // floor(sqrt) = 60 overflowed the 60x60 grid
    CHECK(mc2terrain::exactSquareSide(3601 * v, v) == 0);
    CHECK(mc2terrain::exactSquareSide(3600 * v + 1, v) == 0);  // partial vertex
    CHECK(mc2terrain::exactSquareSide(0, v) == 0);
    CHECK(mc2terrain::exactSquareSide(v, 0) == 0);
}

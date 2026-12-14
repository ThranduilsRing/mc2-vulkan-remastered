// EDITOR-PLAYTEST-1213 slice 2: bounded-copy kernels for 043-C1, 043-C2, 041-C5, 041-C4.

#include "doctest.h"

#include <string>
#include <cstring>

#include "../../editor/EditorBounds.h"

TEST_CASE("043-C1 pilot catalog: HasRoom refuses the 65th entry")
{
    CHECK(EditorBounds::HasRoom(0, 64));
    CHECK(EditorBounds::HasRoom(63, 64));
    CHECK_FALSE(EditorBounds::HasRoom(64, 64));   // old code wrote index 64 here
    CHECK_FALSE(EditorBounds::HasRoom(-1, 64));
}

TEST_CASE("043-C2 CSV field: long field truncates inside the destination")
{
    std::string line = std::string(200, 'A') + ",next";
    const unsigned char* p = (const unsigned char*)line.c_str();
    char guarded[64 + 8];
    memset(guarded, 0x7f, sizeof guarded);
    int n = EditorBounds::ExtractField(p, guarded, 64);
    CHECK(n == 63);
    CHECK(guarded[63] == '\0');
    for (int i = 64; i < 72; ++i) CHECK(guarded[i] == 0x7f);   // no write past 64 bytes
    char next[16];
    CHECK(EditorBounds::ExtractField(p, next, 16) == 4);       // resynced on the next field
    CHECK(std::string(next) == "next");
}

TEST_CASE("043-C2 CSV field: short row never advances past the NUL")
{
    const unsigned char row[] = "a,b";
    const unsigned char* p = row;
    char b[8];
    CHECK(EditorBounds::ExtractField(p, b, 8) == 1);
    CHECK(EditorBounds::ExtractField(p, b, 8) == 1);
    CHECK(*p == '\0');
    for (int k = 0; k < 5; ++k)                                // missing columns: stays on the NUL
    {
        CHECK(EditorBounds::ExtractField(p, b, 8) == 0);
        CHECK(p == row + 3);
        CHECK(b[0] == '\0');
    }
}

TEST_CASE("041-C5 names: group larger than the caller array copies only capacity")
{
    CHECK(EditorBounds::NamesToCopy(256, 257) == 256);
    CHECK(EditorBounds::NamesToCopy(512, 513) == 512);
    CHECK(EditorBounds::NamesToCopy(512, 10) == 10);
    CHECK(EditorBounds::NamesToCopy(0, 10) == 0);
    CHECK(EditorBounds::NamesToCopy(-5, 10) == 0);
}

TEST_CASE("041-C4 tac-map marker: rows/cols i+1..i+3 and j-1..j+3 stay inside S x S")
{
    const long S = 183;   // side 61 * 3
    CHECK(EditorBounds::MarkerFits(10, 10, S));
    CHECK(EditorBounds::MarkerFits(S - 4, S - 4, S));
    CHECK_FALSE(EditorBounds::MarkerFits(S - 3, 10, S));   // row i+3 == S: old guard (i < S-1) let it through
    CHECK_FALSE(EditorBounds::MarkerFits(S - 2, 10, S));
    CHECK_FALSE(EditorBounds::MarkerFits(10, S - 3, S));
    CHECK_FALSE(EditorBounds::MarkerFits(0, 10, S));
    CHECK_FALSE(EditorBounds::MarkerFits(10, 0, S));
}

TEST_CASE("109 command line: argv room, bounded mission name, chop on empty")
{
    CHECK(EditorBounds::ArgvHasRoom(29, 30));
    CHECK_FALSE(EditorBounds::ArgvHasRoom(30, 30));   // old tokenizer wrote argv[30]
    char buf[16 + 8];
    memset(buf, 0x7f, sizeof buf);
    buf[0] = 0;
    for (int i = 0; i < 10; ++i)
    {
        EditorBounds::AppendBounded(buf, 16, " ");
        EditorBounds::AppendBounded(buf, 16, "word");
    }
    CHECK(strlen(buf) == 15);
    for (int i = 16; i < 24; ++i) CHECK(buf[i] == 0x7f);
    char empty[4] = "";
    EditorBounds::ChopLast(empty);                    // old code wrote empty[-1]
    CHECK(empty[0] == '\0');
}

TEST_CASE("109 brain cell and waypoint counts from a file are bounded")
{
    CHECK(EditorBounds::BrainCellCountOk(0));
    CHECK(EditorBounds::BrainCellCountOk(EditorBounds::kMaxBrainCells));
    CHECK_FALSE(EditorBounds::BrainCellCountOk(-1));
    CHECK_FALSE(EditorBounds::BrainCellCountOk(0x7fffffff));
    CHECK(EditorBounds::ClampWaypointCount(5) == 5);
    CHECK(EditorBounds::ClampWaypointCount(0xffffffffUL) == EditorBounds::kMaxWaypoints);
}

TEST_CASE("109 off-map drag: CellOnMap rejects negative and past-edge cells")
{
    CHECK(EditorBounds::CellOnMap(0, 0, 101));
    CHECK(EditorBounds::CellOnMap(299, 299, 101));
    CHECK_FALSE(EditorBounds::CellOnMap(300, 0, 101));
    CHECK_FALSE(EditorBounds::CellOnMap(0, -1, 101));
}

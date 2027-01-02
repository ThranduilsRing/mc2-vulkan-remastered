#include "doctest.h"
#include "multplyr.h"

static_assert(!MPlayer);
static_assert(static_cast<MultiPlayer*>(MPlayer) == nullptr);

TEST_CASE("MPlayer/the writers of the game files compile against the constant and change nothing")
{
    delete MPlayer;
    MPlayer = nullptr;
    CHECK_FALSE(MPlayer);
    CHECK(MPlayer == nullptr);

    decltype(MPlayer) old = MPlayer;   // the form of the combat retirement seam
    MPlayer = nullptr;
    MPlayer = old;
    CHECK(static_cast<MultiPlayer*>(MPlayer) == nullptr);
}

// VSync option -> present mode: On never maps to FIFO_RELAXED (it tears when a frame misses vblank).
#include "doctest.h"
#include "present_mode_select.h"

using mc2::present::chooseMode;
using mc2::present::Mode;

TEST_CASE("VSync On is strict FIFO whatever the surface offers")
{
	CHECK(chooseMode(1, true, true) == Mode::Fifo);
	CHECK(chooseMode(1, false, false) == Mode::Fifo);
}

TEST_CASE("Fast prefers mailbox, Off prefers immediate, both end at FIFO")
{
	CHECK(chooseMode(2, true, true) == Mode::Mailbox);
	CHECK(chooseMode(2, false, true) == Mode::Immediate);
	CHECK(chooseMode(2, false, false) == Mode::Fifo);
	CHECK(chooseMode(2, true, true, true) == Mode::LatestReady);
	CHECK(chooseMode(0, true, true, true) == Mode::Immediate);
	CHECK(chooseMode(1, true, true, true) == Mode::Fifo);
	CHECK(chooseMode(0, true, true) == Mode::Immediate);
	CHECK(chooseMode(0, true, false) == Mode::Mailbox);
	CHECK(chooseMode(0, false, false) == Mode::Fifo);
}

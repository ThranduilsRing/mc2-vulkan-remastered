// The "objective complete" voice waits for busy channels instead of being lost.
#include "doctest.h"
#include "pending_betty.h"

TEST_CASE("pending_betty: busy voices wait, free voices play") {
	CHECK(pendingBettyAction(10.f, 11.f, false) == PendingBetty::Wait);
	CHECK(pendingBettyAction(10.f, 11.f, true) == PendingBetty::Play);
}

TEST_CASE("pending_betty: a stale line or a clock that went back is dropped") {
	CHECK(pendingBettyAction(10.f, 10.f + kPendingBettyMaxSeconds + 1.f, true) == PendingBetty::Drop);
	CHECK(pendingBettyAction(10.f, 10.f + kPendingBettyMaxSeconds + 1.f, false) == PendingBetty::Drop);
	CHECK(pendingBettyAction(10.f, 9.f, true) == PendingBetty::Drop);
	CHECK(pendingBettyAction(10.f, 10.f + kPendingBettyMaxSeconds - 1.f, false) == PendingBetty::Wait);
}

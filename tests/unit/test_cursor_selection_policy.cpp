#include "doctest.h"
#include "cursor_selection_policy.h"
#include <vector>

using namespace mc2cursor;

TEST_CASE("capture_cursor_rejects_mixed_selection_in_any_roster_order")
{
	const CaptureCandidate ok{true, false}, support{false, false}, blocked{true, true};
	std::vector<CaptureCandidate> a{support, ok}, b{ok, support}, c{ok, blocked, ok}, d{blocked, ok};
	CHECK(captureVerdict(a.begin(), a.end()) == CaptureVerdict::XCapture);
	CHECK(captureVerdict(b.begin(), b.end()) == CaptureVerdict::XCapture);
	CHECK(captureVerdict(c.begin(), c.end()) == CaptureVerdict::XCapture);
	CHECK(captureVerdict(d.begin(), d.end()) == CaptureVerdict::XCapture);
	std::vector<CaptureCandidate> good{ok, ok}, none;
	CHECK(captureVerdict(good.begin(), good.end()) == CaptureVerdict::Capture);
	CHECK(captureVerdict(none.begin(), none.end()) == CaptureVerdict::None);
}

TEST_CASE("capture_cursor_accepts_a_ground_vehicle_alone")
{
	CHECK(isGroundCapturer(BATTLEMECH, MOVETYPE_GROUND, false));
	CHECK(isGroundCapturer(GROUNDVEHICLE, MOVETYPE_GROUND, true));
	CHECK(!isGroundCapturer(GROUNDVEHICLE, MOVETYPE_GROUND, false));   // MC2 missions keep stock's rule
	CHECK(!isGroundCapturer(BATTLEMECH, MOVETYPE_AIR, true));
	CHECK(!isGroundCapturer(GROUNDVEHICLE, MOVETYPE_AIR, true));
	CHECK(!isGroundCapturer(ELEMENTAL, MOVETYPE_GROUND, true));
	const CaptureCandidate vehicle{true, false}, blockedVehicle{true, true};
	std::vector<CaptureCandidate> alone{vehicle}, blockedAlone{blockedVehicle};
	CHECK(captureVerdict(alone.begin(), alone.end()) == CaptureVerdict::Capture);
	CHECK(captureVerdict(blockedAlone.begin(), blockedAlone.end()) == CaptureVerdict::XCapture);
}

namespace {
struct FakeMover { int selected; void setSelected(int v) { selected = v; } };
}

TEST_CASE("quickload_preserves_selection_and_capture_cursor")
{
	std::vector<FakeMover> movers{{1}, {0}, {0}};
	applyInitSelection(movers.begin(), movers.end(), true);
	CHECK(movers[0].selected == 1);
	CHECK(movers[1].selected == 0);
	CHECK(movers[2].selected == 0);
	applyInitSelection(movers.begin(), movers.end(), false);
	for (const auto& m : movers) CHECK(m.selected == 1);
}

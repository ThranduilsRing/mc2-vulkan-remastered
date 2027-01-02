// Trigger: code/agent_seat.h (who leads each commander).
#include "doctest.h"

#include "agent_seat.h"

using namespace mc2::agent;

TEST_CASE("agent seat: stock table is today's solo assignment") {
	for (long ai : {0L, 1L, 2L, 5L, 9L}) {
		const Seats s = stockSeats(ai, 0);
		CHECK(s.row[0].seat == Seat::Human);
		CHECK(s.row[0].level == -1);
		for (int c = 1; c < Seats::kMax; ++c) {
			CHECK(s.row[c].seat == (ai < 2 ? Seat::Script : Seat::Layer));
			CHECK(s.row[c].level == (ai < 2 ? -1 : (ai - 2 > 3 ? 3 : ai - 2)));
		}
		CHECK(valid(s, 1));
	}
}

TEST_CASE("agent seat: goal plan and layer truth table") {
	const Seat all[] = {Seat::Human, Seat::Script, Seat::Layer, Seat::Outside, Seat::Replay};
	const bool plan[] = {false, true, true, false, false};
	const bool layer[] = {false, false, true, false, false};
	for (int i = 0; i < 5; ++i) {
		SeatRow r;
		r.seat = all[i];
		CHECK(goalPlanRuns(r) == plan[i]);
		CHECK(layerRuns(r) == layer[i]);
	}
}

TEST_CASE("agent seat: today's two conditions as a table") {
	for (long ai : {0L, 4L}) {
		for (int home = 0; home < 2; ++home) {
			const Seats s = stockSeats(ai, home);
			for (int c = 0; c < 2; ++c) {
				const bool notHome = c != home;   // getCommander() != Commander::home
				CHECK(goalPlanRuns(s.row[c]) == notHome);
				CHECK(layerRuns(s.row[c]) == (ai >= 2 && notHome));
			}
		}
	}
}

TEST_CASE("agent seat: view and order rules") {
	SeatRow out;
	out.seat = Seat::Outside;
	CHECK_FALSE(mayView(out, true, false));
	CHECK(mayView(out, true, true));
	CHECK(mayView(out, false, false));
	CHECK(mayOrder(out, 3, 3));
	CHECK_FALSE(mayOrder(out, 3, 2));
	CHECK_FALSE(mayOrder(out, -1, -1));
	CHECK_FALSE(mayOrder(out, Seats::kMax, Seats::kMax));
}

TEST_CASE("agent seat: valid") {
	Seats two = stockSeats(0, 0);
	two.row[1].seat = Seat::Human;
	CHECK_FALSE(valid(two, 1));
	CHECK(valid(two, 2));
	Seats outside = stockSeats(0, 0);
	outside.row[2].seat = Seat::Outside;
	CHECK(valid(outside, 1));
	outside.row[2].level = 2;
	CHECK_FALSE(valid(outside, 1));
}

TEST_CASE("agent seat: digest") {
	Seats a = stockSeats(3, 0);
	Seats b = a;
	CHECK(digest(a) == digest(b));
	b.row[4].style = 1;
	CHECK(digest(a) != digest(b));
	// Pinned: FNV-1a 64 over the default table (every row Script, level -1, style 0, fair view), four bytes per row.
	CHECK(digest(Seats{}) == 0xf712211bc5e924f5ull);
}

// Who leads each commander: one table that answers the same on every PC.
// Today the answer is spread over conditions that ask for THIS PC's player (Commander::home, Team::home). This header is only the table
// and its rules; nothing in the game includes it yet. A later call site still has to combine it with inputs that stay separate:
// team ownership, legacy multiplayer, test-lance admission, the brain policy and the authored-runtime guard.
#pragma once

#include <algorithm>
#include <cstdint>

namespace mc2::agent {

// Human = a player at a PC. Script = the mission's own scripts and the stock goal plan, nothing added. Layer = Script plus our unit AI on
// top. Outside = orders arrive through the command entry from another program. Replay = orders come from a record.
enum class Seat : std::uint8_t { Human, Script, Layer, Outside, Replay };

// Commander ids are the small slot numbers 0..7 of code/comndr.h (MAX_COMMANDERS), not handles.
inline constexpr int kMaxCommanders = 8;
inline constexpr int kMaxLayerLevel = 3;

struct SeatRow {
	Seat seat = Seat::Script;
	std::int8_t level = -1;   // layer strength; -1 when no layer runs
	std::uint8_t style = 0;
	bool fairView = true;     // reserved for a later view policy; mayView does not read it yet
};

struct Seats {
	static constexpr int kMax = kMaxCommanders;
	SeatRow row[kMax];
};

// The ordinary solo assignment: the player's commander is Human, every other one Script, or Layer when the AI rule asks for it.
constexpr Seats stockSeats(long aiRule, int playerCommander) {
	Seats s{};
	for (int c = 0; c < Seats::kMax; ++c) {
		if (c == playerCommander) {
			s.row[c].seat = Seat::Human;
		} else if (aiRule >= 2) {
			s.row[c].seat = Seat::Layer;
			s.row[c].level = static_cast<std::int8_t>(std::min<long>(aiRule - 2, kMaxLayerLevel));
		}
	}
	return s;
}

constexpr bool goalPlanRuns(const SeatRow& r) { return r.seat == Seat::Script || r.seat == Seat::Layer; }
constexpr bool layerRuns(const SeatRow& r) { return r.seat == Seat::Layer; }

// A fair view is always allowed; the full view only with the test gate.
constexpr bool mayView(const SeatRow&, bool fullAsked, bool testGate) { return !fullAsked || testGate; }

// A seat orders only units of its own commander; ids outside the table never qualify.
constexpr bool mayOrder(const SeatRow&, int seatOfUnitCommander, int ownCommander) {
	return seatOfUnitCommander >= 0 && seatOfUnitCommander < Seats::kMax && ownCommander >= 0 && ownCommander < Seats::kMax &&
	       seatOfUnitCommander == ownCommander;
}

constexpr bool valid(const Seats& s, int humans) {
	int found = 0;
	for (const SeatRow& r : s.row) {
		if (r.seat == Seat::Human) ++found;
		if ((r.seat == Seat::Outside || r.seat == Seat::Replay) && r.level >= 0) return false;
	}
	return found <= humans;
}

// FNV-1a 64 over four bytes per row in table order: seat, level, style, fairView.
constexpr std::uint64_t digest(const Seats& s) {
	std::uint64_t h = 0xcbf29ce484222325ull;
	auto mix = [&h](std::uint8_t b) { h = (h ^ b) * 0x100000001b3ull; };
	for (const SeatRow& r : s.row) {
		mix(static_cast<std::uint8_t>(r.seat));
		mix(static_cast<std::uint8_t>(r.level));
		mix(r.style);
		mix(r.fairView ? 1 : 0);
	}
	return h;
}

}  // namespace mc2::agent

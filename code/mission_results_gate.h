// When the mission results countdown is over (ControlGui::resultsDone on the sim worker). Pure, so it is unit-tested offline.
// WHAT: single-player waits for the results screen latch (draw-driven). A network peer decides from simulation state alone.
// WHY: the latch timers advance with rendering, and a peer's local --headless flag is not part of the match; a decision that reads
// either one ends the mission on different sim ticks on the two peers (Astra HIGH 12-19 #24).
#pragma once

// A network peer ends at the natural mission end (objectives done, the 5 s countdown) whatever its headless setting.
inline bool resultsCountdownDone(bool netActive, [[maybe_unused]] bool headless, bool latchReady) {
	return netActive || latchReady;
}

// The objective status the results page reads (0 open, 1 successful, 2 failed). A mission whose goals are all held by its script ends when
// the script says so: done primary goals alone must not start the page and its fade to black while the script waits for something else.
constexpr int resultsStatus(bool scriptHeld, bool ended, bool won, int primaryStatus) {
	if (!scriptHeld) return primaryStatus;
	return !ended ? 0 : won ? 1 : 2;
}

// The headline at the end of a mission follows how the mission ended when it ended with a win (result above a draw) or a loss
// (result 1..2): a goal still open no longer turns a won mission into "failed", and a loss is not "successful" with every goal done.
// A draw, or no result yet, keeps the goal list's status.
constexpr int endedStatus(bool ended, int result, int status) {
	if (!ended) return status;
	return result > 3 ? 1 : (result >= 1 && result < 3) ? 2 : status;
}

// Safety net: a single-player screen that the results page or an end film keeps black this long ends the mission.
inline constexpr float kMaxBlackSeconds = 15.0f;
constexpr float blackSeconds(float before, bool black, float frame) { return black ? before + frame : 0.0f; }

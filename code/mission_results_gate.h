// When the mission results countdown is over (ControlGui::resultsDone on the sim worker). Pure, so it is unit-tested offline.
// WHAT: single-player waits for the results screen latch (draw-driven). A network peer decides from simulation state alone.
// WHY: the latch timers advance with rendering, and a peer's local --headless flag is not part of the match; a decision that reads
// either one ends the mission on different sim ticks on the two peers (Astra HIGH 12-19 #24).
#pragma once

// A network peer ends at the natural mission end (objectives done, the 5 s countdown) whatever its headless setting.
inline bool resultsCountdownDone(bool netActive, [[maybe_unused]] bool headless, bool latchReady) {
	return netActive || latchReady;
}

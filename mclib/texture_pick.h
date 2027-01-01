#pragma once
// A loose picture newer than its cooked copy wins: one mod provides both, both loose, the same rank, the source edited after the cook.
// Base-game files are exempt (their mtimes come from the install copy). Whole-second times: an edit inside the cook's own second is not newer.
#include <ctime>

namespace mc2::textures {

inline bool looseSourceBeatsCook(bool sourceExists, bool sameModOwner, int sourceRank, int cookedRank, bool bothLoose,
                                 std::time_t sourceTime, std::time_t cookedTime) {
	return sourceExists && sameModOwner && sourceRank == cookedRank && bothLoose && sourceTime > cookedTime;
}

} // namespace mc2::textures

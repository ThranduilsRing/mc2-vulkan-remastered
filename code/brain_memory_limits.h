// Brain memory cell limit shared by the runtime (warrior.h / warrior_brain.cpp)
// and the mission editor validators. Header-only, no dependencies.
#pragma once

inline constexpr int NUM_MEMORY_CELLS = 60;

// True if a brain FIT "Cell" index addresses a valid runtime memory cell.
constexpr bool isValidBrainMemoryCell(long long index) {
	return index >= 0 && index < NUM_MEMORY_CELLS;
}

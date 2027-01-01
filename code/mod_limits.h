// mod_limits.h - counts, lengths and ranges read from mod files, each checked by one small rule.
// Engine free, so the unit tier tests them directly.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdio>

namespace mc2::limits {

// A state of nameLen letters is stored as the numHandles-th entry of a table of maxHandles entries
// whose names hold nameCap bytes with the terminator.
constexpr bool stateFits(long numHandles, long maxHandles, std::size_t nameLen, std::size_t nameCap) {
	return numHandles >= 0 && numHandles < maxHandles && nameLen < nameCap;
}

// An effect file claims eventCount events of eventBytes each; the stream holds bytesRemaining.
constexpr bool eventCountFits(unsigned eventCount, std::size_t bytesRemaining, std::size_t eventBytes) {
	return eventBytes != 0 && eventCount <= bytesRemaining / eventBytes;
}

// A HUD layout count is usable when it was read and lies in required..maxCount.
constexpr bool layoutCountValid(bool readOk, long count, long required, long maxCount = 4096) {
	return readOk && count >= required && count <= maxCount;
}

// Reads a layout count through read(count) (true when the key was read) and returns it when usable, else
// required; badCount is set when the fallback was taken. The value is read before it is judged.
template <class Read>
long readLayoutCount(Read&& read, long required, bool& badCount, long maxCount = 4096) {
	long count = 0;
	const bool readOk = read(count);
	badCount = !layoutCountValid(readOk, count, required, maxCount);
	return badCount ? required : count;
}

// options.cfg difficulty: anything outside 0 to 3 is pulled to the nearest end.
constexpr long clampDifficulty(long value) {
	return value < 0 ? 0 : (value > 3 ? 3 : value);
}

// Last path step (exclusive) a lock of range steps may cover from step start, within lockCap list entries.
constexpr long pathLockLastStep(long start, long range, long lockCap, long stepLimit) {
	const long span = std::min<long>(range, lockCap);
	return std::min(start + (span < 0 ? 0 : span), stepLimit);
}

// Formats an after-mission save name without writing past out.
template <std::size_t N>
int formatSaveName(char (&out)[N], const char* format, const char* missionName) {
	return std::snprintf(out, N, format, missionName);
}

}  // namespace mc2::limits

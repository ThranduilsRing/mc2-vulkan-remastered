#pragma once
// ABL compiler/runtime capacity decisions, kept free of the interpreter so the
// unit tier can test them. No signed multiplication: Windows long is 32 bits.

#include <cstddef>
#include <string>
#include <string_view>

namespace abl {

// count elements of elemSize fit in an array declared declaredBytes long.
constexpr bool arrayCountFits(long declaredBytes, long count, std::size_t elemSize) {
	if (count < 0 || declaredBytes < 0 || elemSize == 0)
		return false;
	return static_cast<unsigned long long>(count) <= static_cast<unsigned long long>(declaredBytes) / elemSize;
}

// Adds size to total only while the sum stays within limit; total is unchanged on refusal.
constexpr bool addWithinLimit(long& total, long size, long limit) {
	if (size < 0 || total < 0 || total > limit || size > limit - total)
		return false;
	total += size;
	return true;
}

// A fixed table of capacity entries has a free slot at index used.
constexpr bool tableHasRoom(long used, long capacity) {
	return used >= 0 && used < capacity;
}

// Per-instance retry/quarantine state: three identical runtime errors in a row
// disable the instance. Transient: a restored module starts clean, like a fresh load.
struct RuntimeQuarantine {
	bool failed = false;
	std::string lastError;
	unsigned repeats = 0;

	bool noteError(std::string_view message) {
		if (lastError == message) ++repeats;
		else { lastError = message; repeats = 1; }
		failed = repeats >= 3;
		return failed;
	}
	void noteSuccess() { repeats = 0; }
	void reset() { *this = RuntimeQuarantine{}; }
};

} // namespace abl

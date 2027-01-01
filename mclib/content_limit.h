#pragma once
// A count or an index that comes out of a data file is checked HERE, where it comes in, before it sizes or indexes a table.
// One call, one message that names the file and the key, and a safe value back. Never a stop: the game goes on with less.
//
//   numSockets = mc2::content::limit(numSockets, 0, MAX_SOCKETS, Kind::Shape, fileName, "NumSockets");
//
// The message is counted once per (kind, file, text) by mc2::content::error, so a bad mod file says it once per mission.
#include "content_error.h"
#include <string>
#include <string_view>
#include <type_traits>

namespace mc2::content {

// value outside [low, high] -> the nearest end of the range, and one content error. high is the largest value ALLOWED
// (for a table of N entries pass N as the count limit, or N - 1 as the index limit).
template <class T>
[[nodiscard]] T limit(T value, std::type_identity_t<T> low, std::type_identity_t<T> high, Kind kind, std::string_view file, std::string_view key)
{
	if (value >= low && value <= high)
		return value;
	const T safe = value < low ? low : high;
	error(kind, file, std::string(key) + " = " + std::to_string(value) + " is outside " + std::to_string(low) + " to " +
		std::to_string(high) + "; " + std::to_string(safe) + " is used");
	return safe;
}

} // namespace mc2::content

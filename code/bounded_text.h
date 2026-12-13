// Bounded text writes into fixed char members/arrays (HUNT-028 C03, HUNT-027 09/10): always terminated, never past the array.
#pragma once
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace mc2::text {

// snprintf into a fixed array; truncates and terminates. Returns true when nothing was cut.
template <std::size_t N, typename... Args>
inline bool formatTruncated(char (&dst)[N], char const* const fmt, Args... args)
{
	const int n = std::snprintf(dst, N, fmt, args...);
	dst[N - 1] = '\0';
	return n >= 0 && static_cast<std::size_t>(n) < N;
}

// strcpy into a fixed array; truncates and terminates. Returns true when nothing was cut.
template <std::size_t N>
inline bool copyTruncated(char (&dst)[N], std::string_view src)
{
	const std::size_t n = src.size() < N - 1 ? src.size() : N - 1;
	if (n) std::memcpy(dst, src.data(), n);
	dst[n] = '\0';
	return src.size() == n;
}

}

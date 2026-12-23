#pragma once
#include <cstdint>

// The legacy error codes are 32-bit patterns with the top bit set, returned as `long` and tested with `< 0` or `<= 0`. As an unsigned constant
// such a code becomes a POSITIVE long where long has 64 bits (macOS, Linux), so a failed write passed as a good one. As an int it is negative on
// every platform and keeps its bits. A pattern without the top bit does not compile: it could never be told from a byte count.
consteval int errorCode(std::uint32_t bits)
{
	if (bits < 0x80000000u) throw "an error code must have the top bit set";
	return static_cast<int>(bits);
}

static_assert(static_cast<std::int64_t>(errorCode(0xBADF000Au)) == static_cast<std::int64_t>(0xBADF000Au) - 0x100000000LL);

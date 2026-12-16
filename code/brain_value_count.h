#pragma once
#include <cstddef>

// A brain FIT array count comes from file data and sizes a fixed stack array; reject anything outside [0, cap].
inline bool brainValueCountOk(long n, std::size_t cap) {
	return n >= 0 && static_cast<unsigned long long>(n) <= cap;
}

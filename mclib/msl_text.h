// Pure text helpers for the ASE fallback parser (msl.cpp), header-only so unit tests can reach them.
#pragma once

#include <cstddef>
#include <cstring>

namespace mc2::msl
{
// Callers hand GetNextLine a 1024-byte line buffer.
inline constexpr std::size_t kLineBufferSize = 1024;

// Copies the line that follows the first '\n' of rawData into result (NUL terminated, at most resultSize-1 chars).
// rawData must be NUL terminated. Missing newlines yield an empty result instead of scanning past the terminator;
// an over-long line is truncated to fit result.
inline void nextLineAfterFirstNewline(const char* rawData, char* result, std::size_t resultSize = kLineBufferSize)
{
    result[0] = 0;
    const char* nl = std::strchr(rawData, '\n');
    if (!nl)
        return;
    const char* start = nl + 1;
    const char* end = std::strchr(start, '\n');
    std::size_t len = end ? static_cast<std::size_t>(end - start) : std::strlen(start);
    if (len > resultSize - 1)
        len = resultSize - 1;
    std::memcpy(result, start, len);
    result[len] = 0;
}

// Animation track index for a frame number: valid frames pass through, out-of-range ones clamp to the track ends.
inline long clampFrameIndex(long frame, unsigned long numFrames)
{
    if (numFrames == 0)
        return 0;
    if (frame < 0)
        return 0;
    if (static_cast<unsigned long>(frame) >= numFrames)
        return static_cast<long>(numFrames) - 1;
    return frame;
}
} // namespace mc2::msl

// Pure text helpers for the ASE fallback parser (msl.cpp), header-only so unit tests can reach them.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>

namespace mc2::msl
{
// Callers hand GetNextLine a 1024-byte line buffer.
inline constexpr std::size_t kLineBufferSize = 1024;

// Copies the line that follows the first '\n' of rawData into result (NUL terminated, at most resultSize-1 chars).
// rawData ends at its length (a NUL-terminated string converts). Missing newlines yield an empty result instead of scanning past the terminator;
// an over-long line is truncated to fit result.
inline void nextLineAfterFirstNewline(std::string_view rawData, char* result, std::size_t resultSize = kLineBufferSize)
{
    result[0] = 0;
    const std::size_t nl = rawData.find('\n');
    if (nl == std::string_view::npos)
        return;
    const std::string_view rest = rawData.substr(nl + 1);
    const std::size_t len = std::min(rest.substr(0, rest.find('\n')).size(), resultSize - 1);
    std::memcpy(result, rest.data(), len);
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

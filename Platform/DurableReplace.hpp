#pragma once
// Durable replace for staged saves: the finished scratch file is flushed to disk BEFORE it is moved over the previous save, so a power
// cut cannot leave the new name pointing at unwritten data with the old save already gone. The move is retried a few times on the
// transient sharing errors antivirus, indexers and sync clients cause. Ops are passed in so the sequence is testable offline.
#include <string>
#include <string_view>

namespace mc2 {

constexpr unsigned kErrorAccessDenied = 5;      // ERROR_ACCESS_DENIED
constexpr unsigned kErrorSharingViolation = 32; // ERROR_SHARING_VIOLATION
constexpr int kReplaceAttempts = 5;
constexpr unsigned kReplaceRetryMs = 50;

// flush(scratch) -> true when the scratch data reached the disk; move(scratch, final, errorOut) -> true on success, else sets the OS
// error; sleep() waits kReplaceRetryMs. Returns true when the target now holds the scratch contents. On false the old target is
// untouched; removing the scratch is the caller's job (saveStaged does it, and logs the failure).
template <class Flush, class Move, class Sleep>
bool durableReplace(std::string_view scratch, std::string_view finalPath, Flush&& flush, Move&& move, Sleep&& sleep)
{
    if (!flush(scratch))
        return false;
    for (int attempt = 0; attempt < kReplaceAttempts; ++attempt)
    {
        unsigned error = 0;
        if (move(scratch, finalPath, error))
            return true;
        if ((error != kErrorSharingViolation && error != kErrorAccessDenied) || attempt + 1 == kReplaceAttempts)
            return false;
        sleep();
    }
    return false;
}

} // namespace mc2

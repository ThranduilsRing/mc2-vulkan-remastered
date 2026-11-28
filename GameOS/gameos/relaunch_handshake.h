#pragma once
#include <cstdint>
#include <string>

// WHAT: the parent/child handshake of a front-end relaunch (campaign or save in other mod layers). The parent keeps a black cover window
// up from before its own window closes until the child has presented its first frame, then exits.
// WHY: the owner saw the desktop between the two processes; a blank screen must stay up the whole time.
namespace mc2::relaunch {
// Named event the parent creates for a suspended child before resuming it; the child sets it at its first presented frame.
inline std::string presentedEventName(unsigned long childPid) { return "Local\\mc2-relaunch-presented-" + std::to_string(childPid); }
// Upper bound on how long the cover waits for the child's first frame (startup to the first loading frame).
inline constexpr std::uint32_t kCoverWaitMs = 90000;
enum class CoverEnd { Presented, ChildExited, TimedOut };
// WaitForMultipleObjects({event, child process}) result -> why the cover came down.
constexpr CoverEnd coverEnd(std::uint32_t waitResult, std::uint32_t waitObject0) {
    return waitResult == waitObject0 ? CoverEnd::Presented : waitResult == waitObject0 + 1 ? CoverEnd::ChildExited : CoverEnd::TimedOut;
}
constexpr const char* coverEndName(CoverEnd e) {
    return e == CoverEnd::Presented ? "child_presented" : e == CoverEnd::ChildExited ? "child_exited" : "timeout";
}
// Gap the player could see: >0 ms when the parent's window closed before the cover was up, or the cover came down before the child's
// first frame. A correct handoff reports 0 for both.
constexpr std::int64_t uncoveredMs(std::uint64_t coverUp, std::uint64_t windowClosed, std::uint64_t childPresented, std::uint64_t coverDown) {
    const std::int64_t before = coverUp > windowClosed ? static_cast<std::int64_t>(coverUp - windowClosed) : 0;
    const std::int64_t after = childPresented > coverDown ? static_cast<std::int64_t>(childPresented - coverDown) : 0;
    return before + after;
}
}

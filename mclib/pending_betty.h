#pragma once

// A Betty line that may not be dropped (objective complete / cannot complete) waits for the pilot, support and voice-over channels; what to do with it this frame.
enum class PendingBetty { Wait, Play, Drop };
inline constexpr float kPendingBettyMaxSeconds = 15.0f;
constexpr PendingBetty pendingBettyAction(float queuedAt, float now, bool voicesFree) {
	if (now < queuedAt || now - queuedAt > kPendingBettyMaxSeconds)	// the mission clock went back (a load) or the line is stale
		return PendingBetty::Drop;
	return voicesFree ? PendingBetty::Play : PendingBetty::Wait;
}

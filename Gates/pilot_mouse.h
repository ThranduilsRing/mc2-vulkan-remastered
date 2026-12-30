// Pilot-mode mouse gains: the shipped constants times the player's sensitivity, pitch sign flipped by Invert Y.
//
// WHAT: the two per-tick gains pilot_drive.cpp applies to the accumulated mouse motion. WHY: header-only so the unit test proves sensitivity 1
// with Invert Y off gives exactly the shipped constants (an options.cfg without the keys behaves as before) and that Invert Y flips only the sign.
#pragma once
#include <cmath>

namespace mc2::pilot::mouse {

inline constexpr float kTwistGainBase = 60.0f;   // full torso-twist rate for ~1.7% of the window travelled in one tick
inline constexpr float kPitchGainBase = 2.0f;    // a half-window sweep moves the aim pitch across its whole range

inline constexpr float twistGain(float sens) { return kTwistGainBase * sens; }
// Signed: the aim pitch moves by `-accY * pitchGain` (Invert Y off: mouse up looks up).
inline constexpr float pitchGain(float sens, bool invertY) { return (invertY ? -kPitchGainBase : kPitchGainBase) * sens; }

// One owner for the pointer baseline. Not active (not a pilot view, window unfocused, menu or pause page up): the baseline means nothing, so it is dropped.
struct Tracker {
	float x = 0.0f, y = 0.0f;
	bool valid = false;
	bool recentred = false;   // a recentring was asked for; the next sample says whether the pointer really moved
	struct Delta { float dx, dy; };
	Delta step(bool active, float sx, float sy) {
		if (!active) { valid = recentred = false; return {0.0f, 0.0f}; }
		if (!valid) { x = sx; y = sy; valid = true; recentred = false; return {0.0f, 0.0f}; }
		if (recentred) {
			recentred = false;
			if (std::fabs(sx - 0.5f) < 0.02f && std::fabs(sy - 0.5f) < 0.02f) { x = sx; y = sy; return {0.0f, 0.0f}; }   // the warp landed
		}
		Delta d{0.0f, 0.0f};
		if (std::fabs(sx - x) < 0.2f && std::fabs(sy - y) < 0.2f) d = {sx - x, sy - y};   // main's cutoff: a jump is not a drag
		x = sx; y = sy;
		return d;
	}
	void askedRecentre() { recentred = true; }   // the baseline stays the last sample until the next one shows where the pointer is
};

}  // namespace mc2::pilot::mouse

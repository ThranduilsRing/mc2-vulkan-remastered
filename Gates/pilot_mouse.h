// Pilot-mode mouse gains: the shipped constants times the player's sensitivity, pitch sign flipped by Invert Y.
//
// WHAT: the two per-tick gains pilot_drive.cpp applies to the accumulated mouse motion. WHY: header-only so the unit test proves sensitivity 1
// with Invert Y off gives exactly the shipped constants (an options.cfg without the keys behaves as before) and that Invert Y flips only the sign.
#pragma once

namespace mc2::pilot::mouse {

inline constexpr float kTwistGainBase = 60.0f;   // full torso-twist rate for ~1.7% of the window travelled in one tick
inline constexpr float kPitchGainBase = 2.0f;    // a half-window sweep moves the aim pitch across its whole range

inline constexpr float twistGain(float sens) { return kTwistGainBase * sens; }
// Signed: the aim pitch moves by `-accY * pitchGain` (Invert Y off: mouse up looks up).
inline constexpr float pitchGain(float sens, bool invertY) { return (invertY ? -kPitchGainBase : kPitchGainBase) * sens; }

}  // namespace mc2::pilot::mouse

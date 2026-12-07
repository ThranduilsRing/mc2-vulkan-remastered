// code/order_feedback.h -- the pure value mapping behind two HUD additions from the player wishlist. Header-only so the
// unit tests (tests/unit/test_order_feedback.cpp) check the numbers without the engine.
#pragma once
#include <algorithm>

namespace mc2::feedback {

// A Warrior dies at 6 wounds (Warrior::alive), so the pilot bar runs full at 0 wounds and empty at 6.
inline constexpr float kPilotLethalWounds = 6.0f;
inline float pilotBar(float wounds) { return 1.0f - std::clamp(wounds, 0.0f, kPilotLethalWounds) / kPilotLethalWounds; }

// Enhanced move marker timeline, in seconds since the order. It holds at least kMinHold, then until the ordered units stop
// moving or kMaxHold, whichever comes first, and fades out over kFade instead of popping off.
// kMinHold is the stock spinner's whole lifetime: units that arrive at once must not lose the marker sooner than in Classic.
inline constexpr float kMoveMarkerMinHold = 2.0f;
inline constexpr float kMoveMarkerMaxHold = 5.0f;
inline constexpr float kMoveMarkerFade = 0.6f;

// fadeAt is the age the fade began, negative while the marker still holds. The start is latched: a unit that resumes
// moving does not bring a fading marker back.
inline float moveMarkerFadeStart(float age, bool moving, float fadeAt) {
    if (fadeAt >= 0.0f || age < 0.0f) return fadeAt;
    if (age >= kMoveMarkerMaxHold) return kMoveMarkerMaxHold;
    return (!moving && age >= kMoveMarkerMinHold) ? age : -1.0f;
}

// 1 while held, 1 -> 0 across the fade, 0 once it is gone (and with no order at all).
inline float moveMarkerAlpha(float age, float fadeAt) {
    if (age < 0.0f) return 0.0f;
    if (fadeAt < 0.0f) return 1.0f;
    return std::clamp(1.0f - (age - fadeAt) / kMoveMarkerFade, 0.0f, 1.0f);
}

}  // namespace mc2::feedback

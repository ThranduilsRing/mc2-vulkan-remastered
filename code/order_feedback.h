// code/order_feedback.h -- the pure value mapping behind two HUD additions from the player wishlist. Header-only so the
// unit tests (tests/unit/test_order_feedback.cpp) check the numbers without the engine.
#pragma once
#include "RenderCore/CursorImage.h"
#include <algorithm>

namespace mc2::feedback {

// A Warrior dies at 6 wounds (Warrior::alive), so the pilot bar runs full at 0 wounds and empty at 6.
inline constexpr float kPilotLethalWounds = 6.0f;
inline float pilotBar(float wounds) { return 1.0f - std::clamp(wounds, 0.0f, kPilotLethalWounds) / kPilotLethalWounds; }

// The move marker is the stock spinning waypoint art, drawn at stock size x the player's CursorSize scale (1x = stock).
inline float moveMarkerScale(int cursorSize) { return mc2::cursorScaleFactor(cursorSize); }

}  // namespace mc2::feedback

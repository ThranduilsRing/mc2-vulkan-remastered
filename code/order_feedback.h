// code/order_feedback.h -- the pure value mapping behind two HUD additions from the player wishlist. Header-only so the
// unit tests (tests/unit/test_order_feedback.cpp) check the numbers without the engine.
#pragma once
#include "RenderCore/CursorImage.h"
#include <algorithm>
#include <cstdint>

namespace mc2::feedback {

// A Warrior dies at 6 wounds (Warrior::alive), so a pilot has 6 health points.
inline constexpr float kPilotLethalWounds = 6.0f;
inline constexpr int kPilotPips = 6;

// Pilot health pips on the roster card (owner: "put green rectangles above pilot portrait, when they get to 4/6 they turn
// yellow, 2/6 red"): one pip per health point; a half-lost point counts as lost.
inline int pilotPipsLit( float wounds )
{
	return kPilotPips - static_cast<int>( std::clamp( wounds, 0.0f, kPilotLethalWounds ) + 0.5f );
}

// ARGB of the lit pips for a number of lit pips: green at 5 or 6, yellow at 3 or 4, red at 1 or 2, none at 0.
inline constexpr std::uint32_t kPipGreen = 0xff22b14c;
inline constexpr std::uint32_t kPipYellow = 0xffffd400;
inline constexpr std::uint32_t kPipRed = 0xffe5261f;
inline constexpr std::uint32_t kPipEmpty = 0x80606060;   // faint outline of a lost pip
inline std::uint32_t pilotPipColour( int lit )
{
	if ( lit >= 5 )
		return kPipGreen;
	if ( lit >= 3 )
		return kPipYellow;
	if ( lit >= 1 )
		return kPipRed;
	return 0;
}

// Move-order markers: the walk arrow is stock size. The run and jump markers (the arrow with a bar on top) are stock size x
// the player's CursorSize scale (1x = stock), like the mouse cursors.
inline float waypointMarkerScale( bool barArt, int cursorSize )
{
	return barArt ? mc2::cursorScaleFactor( cursorSize ) : 1.0f;
}

}  // namespace mc2::feedback

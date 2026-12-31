// code/order_feedback.h -- the pure value mapping behind two HUD additions from the player wishlist. Header-only so the
// unit tests (tests/unit/test_order_feedback.cpp) check the numbers without the engine.
#pragma once
#include "RenderCore/CursorImage.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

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
// Pip look, one constant to pick (the `pipvariant N` dev verb overrides it at runtime for the captures):
//   0 the old row laid out in authored units (uneven at most scales), 1 pips edge to edge on the portrait, no backing,
//   2 as 1 inside a 1 px dark backing so the gaps read as separators, 3 as 2 but taller (a segmented bar).
// 1-3 are laid out in whole device pixels by the HUD flush (gos_SetHudSegmentBar).
inline constexpr int kPilotPipVariant = 2;
inline constexpr std::uint32_t kPipBacking = 0xff0a0e12;
inline constexpr std::uint32_t kPipEmptySolid = 0xff3a4046;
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

// The move-order arrow is sized from the HUD canvas (800x600, scaled to the display): 28 px high at 1080p and 56 px at 4K, times the
// square root of the cursor size step (60 px times the full step was massive).
inline float moveArrowHeight( float logicalScreenHeight )
{
	return 28.0f * logicalScreenHeight / 1080.0f;
}

// Half the width of a mark's stroke; never under 0.75 HUD units, so small marks stay readable.
inline float markStrokeHalfWidth( float radius )
{
	return std::max( 0.75f, radius / 7.0f );
}

// Option MoveMarkers: 0 none, 1 only the arrow at the click, 2 the unit marks until five seconds after the order (the arrow takes the
// first two), 3 until the units arrive.
inline bool moveGoalMarksShown( int option, float now, float arrowUntil )
{
	return option == 3 || ( option == 2 && now < arrowUntil + 3.0f );
}

// Persistent goal mark: a small diamond, half-diagonal 7 px at 1080p and 14 px at 4K.
inline float moveGoalMarkSize( float logicalScreenHeight )
{
	return 7.0f * logicalScreenHeight / 1080.0f;
}

// Several selected units ordered to the same point share one goal mark (within one world unit).
inline bool sameMoveGoal( float ax, float ay, float bx, float by )
{
	const float dx = ax - bx, dy = ay - by;
	return dx * dx + dy * dy <= 1.0f;
}

// Goal marks that would overlap ON SCREEN are drawn as one (far away, every unit's own mark lies on the same spot). `units` is the
// bit set of bar slots (bit n = slot n+1). The digits of a joined mark are its units in order; they must fit the five characters the
// mark has room for ("1 2 3", "10 11"), else the joined mark shows none. Marks come apart again as the camera comes near.
struct ScreenMark { float x, y; unsigned units; bool run; int count; };
inline constexpr int kMarkDigitChars = 5;
inline int markDigitLength( unsigned units )
{
	int len = 0;
	for ( unsigned bit = 0; bit < 32; ++bit )
		if ( units & ( 1u << bit ) )
			len += ( len ? 1 : 0 ) + ( bit + 1 >= 10 ? 2 : 1 );
	return len;
}
// The box is 4 radii wide and 5 high, measured from the first mark of a joined group (no chaining: a long row stays several marks).
inline std::vector<ScreenMark> joinOverlappingMarks( const std::vector<ScreenMark>& marks, float radius )
{
	std::vector<ScreenMark> out;
	for ( const auto& m : marks )
	{
		ScreenMark* into = nullptr;
		for ( auto& g : out )
			if ( std::fabs( g.x - m.x ) <= 4.0f * radius && std::fabs( g.y - m.y ) <= 5.0f * radius ) { into = &g; break; }
		if ( !into ) { out.push_back( m ); out.back().count = 1; continue; }
		into->units |= m.units;
		into->run = into->run || m.run;
		++into->count;
	}
	for ( auto& g : out )
		if ( g.count > 1 && markDigitLength( g.units ) > kMarkDigitChars )
			g.units = 0;
	return out;
}

// A ground point is on view when it lies inside the far clip and no ground between the eye and it rises above the line of sight
// (sampled along it): a mark is drawn over the scene without a depth test, so a hidden point would float in the sky or the water.
template <class HeightAt>
inline bool groundPointSeen( float ex, float ey, float ez, float gx, float gy, float gz, float farDistance, float margin, HeightAt heightAt )
{
	const float dx = gx - ex, dy = gy - ey;
	const float dist = std::sqrt( dx * dx + dy * dy );
	if ( dist > farDistance ) return false;
	const int steps = std::clamp( static_cast<int>( dist / 16.0f ), 4, 256 );
	for ( int i = 1; i < steps; ++i ) {
		const float t = static_cast<float>( i ) / static_cast<float>( steps );
		if ( t > 0.97f ) break;   // the last stretch is the goal's own ground
		if ( heightAt( ex + dx * t, ey + dy * t ) > ez + ( gz - ez ) * t + margin ) return false;
	}
	return true;
}

}  // namespace mc2::feedback

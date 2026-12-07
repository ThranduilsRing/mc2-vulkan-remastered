// Pilot HUD layout rectangles: the one place every panel's size and position is defined, so the layout can be tuned here.
// WHAT: pure screen-space rectangles (pixels) for a window of w x h. Everything is authored at 1080p and scales with the window height
// (u = h / 1080), so the HUD is the same size relative to the screen at 1920x1080 and 3840x2160.
// WHY: panels used to carry their own magic offsets inside the draw code; tuning a panel meant hunting through the drawing.
#pragma once

namespace mc2::pilot {

struct HudRect { float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; };

struct HudLayout {
	float u = 1.0f;          // pixels per authored unit
	HudRect targetInfo;      // top right: name/variant, range, front + rear damage doll
	HudRect ownDoll;         // bottom left: own mech, front + rear doll
	HudRect compass;         // top centre: heading strip
	HudRect roster;          // top left: lance roster
	HudRect radar;           // bottom centre: square radar
	HudRect weaponTable;     // bottom right
	HudRect hints;           // left middle
};

inline HudLayout makeHudLayout(float w, float h) {
	HudLayout l;
	const float u = h / 1080.0f, m = 30.0f * u;
	// Side inset: a window can reach past what the player sees (frame, display edge), so the left / right panels keep a title-safe 2.5% of the width clear.
	const float ms = m > 0.025f * w ? m : 0.025f * w;
	l.u = u;
	l.targetInfo = {w - ms - 330.0f * u, 24.0f * u, 330.0f * u, 215.0f * u};
	l.ownDoll = {ms, h - m - 215.0f * u, 330.0f * u, 215.0f * u};
	l.compass = {w * 0.5f - 320.0f * u, 18.0f * u, 640.0f * u, 38.0f * u};
	l.roster = {ms, 24.0f * u, 340.0f * u, 130.0f * u};
	l.radar = {w * 0.5f - 95.0f * u, h - m - 190.0f * u, 190.0f * u, 190.0f * u};
	l.weaponTable = {w - ms - 408.0f * u, h - 40.0f * u, 408.0f * u, 0.0f};   // bottom-anchored: the height follows the weapon count
	l.hints = {(40.0f * u > ms ? 40.0f * u : ms), h * 0.4f, 0.0f, 0.0f};
	return l;
}

// Compass strip: x position (0..1 of the strip width) of a bearing, the strip showing +-spanDeg around the heading; false when outside.
inline bool compassX(float bearingDeg, float spanDeg, float& frac) {
	if (bearingDeg < -spanDeg || bearingDeg > spanDeg) return false;
	frac = 0.5f + 0.5f * bearingDeg / spanDeg;
	return true;
}

}  // namespace mc2::pilot

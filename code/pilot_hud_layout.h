// Pilot HUD layout rectangles: the one place every panel's size and position is defined, so the layout can be tuned here.
// WHAT: pure screen-space rectangles (pixels) for a window of w x h. Everything is authored at 1080p and scales with the window height
// (u = h / 1080), so the HUD is the same size relative to the screen at 1920x1080 and 3840x2160.
// WHY: panels used to carry their own magic offsets inside the draw code; tuning a panel meant hunting through the drawing.
#pragma once

#include <algorithm>
#include <string_view>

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

// Option "Pilot display" (RenderOptions::pilotDisplay): 0 Automatic, 1 Standard, 2 MechWarrior 4.
enum class HudStyle { Standard, Mw4 };
inline constexpr std::string_view kMw4CampaignGroup = "MechWarrior 4";
// Automatic picks the MW4 display in missions of a mod whose campaign_group is "MechWarrior 4", ours everywhere else; unknown values act as Automatic.
inline HudStyle resolveHudStyle(int option, std::string_view campaignGroup) {
	if (option == 1) return HudStyle::Standard;
	if (option == 2) return HudStyle::Mw4;
	return campaignGroup == kMw4CampaignGroup ? HudStyle::Mw4 : HudStyle::Standard;
}

// The MechWarrior 4 display: the eleven parts of the original's screen, each in its own rectangle (same 1080p authoring and side inset as makeHudLayout).
// The panels are sized so 4:3, 16:9 and 21:9 windows lay them out without overlap (tests/unit/test_pilot_drive_core.cpp).
struct Mw4HudLayout {
	float u = 1.0f;
	HudRect heading;      // top centre: heading strip, own heading boxed
	HudRect objective;    // under the strip: arrow, name and distance of the current objective marker
	HudRect lance;        // top left: lance names and mechs
	HudRect weapons;      // top right: group table, ready light, weapon, ammunition
	HudRect reticle;      // centre: reticle, torso twist and tilt marks, range above
	HudRect radar;        // bottom centre: round radar (square rect, the circle inside)
	HudRect heat;         // left of the radar: heat number in a box over the jump fuel bar
	HudRect jump;
	HudRect throttle;     // right of the radar: throttle bar, speed in km/h
	HudRect target;       // bottom left: target box
	HudRect ownMech;      // bottom right: own mech by parts, front and rear armour bars
};

inline Mw4HudLayout makeMw4HudLayout(float w, float h) {
	Mw4HudLayout l;
	const float u = h / 1080.0f, m = 30.0f * u;
	const float ms = std::max(m, 0.025f * w);   // the same title-safe side inset as makeHudLayout
	const float cx = w * 0.5f;
	l.u = u;
	l.heading = {cx - 280.0f * u, 18.0f * u, 560.0f * u, 50.0f * u};
	l.objective = {cx - 180.0f * u, 74.0f * u, 360.0f * u, 30.0f * u};
	l.lance = {ms, 24.0f * u, 300.0f * u, 150.0f * u};
	l.weapons = {w - ms - 330.0f * u, 24.0f * u, 330.0f * u, 240.0f * u};
	l.reticle = {cx - 110.0f * u, h * 0.5f - 110.0f * u, 220.0f * u, 220.0f * u};
	l.radar = {cx - 120.0f * u, h - m - 240.0f * u, 240.0f * u, 240.0f * u};
	l.heat = {l.radar.x - 12.0f * u - 70.0f * u, h - m - 220.0f * u, 70.0f * u, 60.0f * u};
	l.jump = {l.heat.x, l.heat.y + 70.0f * u, 70.0f * u, 150.0f * u};
	l.throttle = {l.radar.x + l.radar.w + 12.0f * u, h - m - 220.0f * u, 70.0f * u, 220.0f * u};
	l.target = {ms, h - m - 250.0f * u, 300.0f * u, 250.0f * u};
	l.ownMech = {w - ms - 300.0f * u, h - m - 250.0f * u, 300.0f * u, 250.0f * u};
	return l;
}

inline bool hudRectsOverlap(const HudRect& a, const HudRect& b) {
	return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

// Compass strip: x position (0..1 of the strip width) of a bearing, the strip showing +-spanDeg around the heading; false when outside.
inline bool compassX(float bearingDeg, float spanDeg, float& frac) {
	if (bearingDeg < -spanDeg || bearingDeg > spanDeg) return false;
	frac = 0.5f + 0.5f * bearingDeg / spanDeg;
	return true;
}

}  // namespace mc2::pilot

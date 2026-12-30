// Pilot HUD layout rectangles: the one place every panel's size and position is defined, so the layout can be tuned here.
// WHAT: pure screen-space rectangles (pixels) for a window of w x h. Everything is authored at 1080p and scales with the window height
// (u = h / 1080), so the HUD is the same size relative to the screen at 1920x1080 and 3840x2160.
// WHY: panels used to carry their own magic offsets inside the draw code; tuning a panel meant hunting through the drawing.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

struct ImDrawList;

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

// ---- MechWarrior 4 display (option "Pilot display"): the second layout, drawn by pilot_hud_mw4.cpp -------------------------------------------
// Same rules as above: authored at 1080p, scaled by the height, 2.5% side inset. The panels sit on a ring round the screen centre column so
// 16:9, 21:9 and 4:3 do not overlap (tests/unit/test_pilot_drive_core.cpp walks the pairs).
struct Mw4Layout {
	float u = 1.0f;
	HudRect heading;      // top centre: number strip, own heading box, objective arrow and its name
	HudRect lance;        // top left: the lance
	HudRect weapons;      // top right: Group / ready / weapon / ammo table (height follows the weapon count)
	HudRect radar;        // bottom centre: round radar frame
	HudRect heatBox, heatBar, jumpBar;      // left of the radar
	HudRect throttleBar, speedBox;          // right of the radar
	HudRect target;       // bottom left: target box
	HudRect own;          // bottom right: own mech by parts
};

inline Mw4Layout makeMw4Layout(float w, float h, int weaponRows) {
	Mw4Layout l;
	const float u = h / 1080.0f, m = 24.0f * u;
	const float ms = 30.0f * u > 0.025f * w ? 30.0f * u : 0.025f * w;
	const int rows = weaponRows < 1 ? 1 : weaponRows > 16 ? 16 : weaponRows;
	l.u = u;
	l.heading = {w * 0.5f - 240.0f * u, 12.0f * u, 480.0f * u, 112.0f * u};   // box, strip, arrow, name, distance
	l.lance = {ms, 12.0f * u, 340.0f * u, 290.0f * u};   // room for 8 mechs
	const float ww = 420.0f * u, wx = w - ms - ww, lim = l.heading.x + l.heading.w + 12.0f * u;
	l.weapons = {wx > lim ? wx : lim, 12.0f * u, wx > lim ? ww : w - ms - lim, (28.0f + 24.0f * rows) * u};
	const float rs = 220.0f * u, rx = w * 0.5f - rs * 0.5f, by = h - m;
	l.radar = {rx, by - rs, rs, rs};
	l.heatBar = {rx - 18.0f * u - 26.0f * u, by - 170.0f * u, 26.0f * u, 170.0f * u};
	l.jumpBar = {l.heatBar.x - 8.0f * u - 26.0f * u, by - 170.0f * u, 26.0f * u, 170.0f * u};
	l.heatBox = {l.jumpBar.x - 8.0f * u - 84.0f * u, by - 30.0f * u, 84.0f * u, 30.0f * u};
	l.throttleBar = {rx + rs + 18.0f * u, by - 170.0f * u, 26.0f * u, 170.0f * u};
	l.speedBox = {l.throttleBar.x + 26.0f * u + 8.0f * u, by - 30.0f * u, 96.0f * u, 30.0f * u};
	l.target = {ms, h - m - 250.0f * u, 330.0f * u, 250.0f * u};   // as big as in the original pictures
	l.own = {w - ms - 330.0f * u, h - m - 330.0f * u, 330.0f * u, 330.0f * u};
	return l;
}

// Centre of a text of half-width `half` kept inside [lo, hi] (the objective name stays inside the heading strip).
inline float mw4KeepInside(float centre, float half, float lo, float hi) { return centre < lo + half ? lo + half : centre > hi - half ? hi - half : centre; }
bool mw4SensorMission();

// A failed or absent sensor still has a map for objectives and shared contacts.
inline float radarRange(bool mw4, float metres, bool broken) {
	return mw4 && !broken && metres >= 10.0f && metres <= 100000.0f ? metres : 600.0f;
}

// A radar slot is only taken by a contact inside the range (metres): the 96 slots then go to what the radar can show.
inline bool mw4BlipInRange(float rightM, float fwdM, float rangeM) { return rightM * rightM + fwdM * fwdM <= rangeM * rangeM; }

// A converted name as the MW4 display shows it: "(MW4)" (and the blank it leaves) is left out of this display only.
inline std::string mw4DisplayText(std::string_view src) {
	std::string out;
	out.reserve(src.size());
	for (std::size_t i = 0; i < src.size();) {
		if (i + 5 <= src.size() && src.substr(i, 5) == "(MW4)") {
			i += 5;
			const bool hadSpace = !out.empty() && out.back() == ' ';
			bool afterSpace = false;
			while (i < src.size() && src[i] == ' ') { ++i; afterSpace = true; }
			if (hadSpace && !afterSpace) out.pop_back();   // trailing token: drop the blank before it; between words keep one
			continue;
		}
		out.push_back(src[i++]);
	}
	return out;
}

inline void mw4DisplayName(char* dst, std::size_t cap, std::string_view src) {
	if (!dst || cap == 0) return;
	const std::string s = mw4DisplayText(src);
	const std::size_t room = cap - 1;
	if (s.size() <= room) {
		for (std::size_t i = 0; i < s.size(); ++i) dst[i] = s[i];
		dst[s.size()] = '\0';
		return;
	}
	if (room <= 3) {
		for (std::size_t i = 0; i < room; ++i) dst[i] = s[i];
		dst[room] = '\0';
		return;
	}
	std::size_t keep = room - 3;
	while (keep > 0 && s[keep - 1] == ' ') --keep;
	for (std::size_t i = 0; i < keep; ++i) dst[i] = s[i];
	dst[keep] = '.'; dst[keep + 1] = '.'; dst[keep + 2] = '.'; dst[keep + 3] = '\0';
}

// What the MW4 display shows, read by pilot_drive.cpp from the sim and handed to the drawing as plain numbers (no sim types in the drawing).
struct Mw4Weapon { char name[40] = {}, ammo[8] = {}; unsigned groupMask = 0; bool dead = false, empty = false; float fill = 1.0f; };   // fill: 1 ready, <1 recycling
struct Mw4Blip {
	float right = 0.0f, fwd = 0.0f;
	char kind = 'f';   // enemy, friend, objective or navigation point
	const char* label = nullptr;   // borrowed from the HUD snapshot for this draw
};
struct Mw4Roster { char name[32] = {}, mech[32] = {}; bool me = false, dead = false; };
struct Mw4Doll { unsigned long long tex = 0; float u0 = 0, v0 = 0, u1 = 1, v1 = 1; };
struct Mw4Frame {
	float headingDeg = 0.0f;
	bool hasObjective = false; float objRelDeg = 0.0f, objMeters = 0.0f; char objName[40] = {};
	Mw4Blip blips[96]; int nBlips = 0; float radarRangeM = 600.0f, coneHalfDeg = 35.0f;
	float heatFrac = 0.0f; int heatPct = 0; bool shutdown = false;
	bool hasJets = false, inFlight = false;
	float throttle = 0.0f; bool reverse = false; float kph = 0.0f;
	Mw4Weapon weapons[16]; int nWeapons = 0, firingGroup = -1, numGroups = 4;
	Mw4Roster lance[8]; int nLance = 0;
	bool hasTarget = false, targetLocked = false; char targetName[40] = {}; float targetMeters = 0.0f; Mw4Doll targetDoll;
	Mw4Weapon targetWeapons[8]; int nTargetWeapons = 0;
	char ownName[40] = {}; Mw4Doll ownFront, ownRear; float armorFront[8] = {}, armorRear[8] = {};   // HD CT LT RT LA RA LL RL, 0..1
	float retX = 0.0f, retY = 0.0f, torsoDeg = 0.0f, torsoLimitDeg = 0.0f, pitchNorm = 0.0f, aimMeters = 0.0f; bool aimValid = false;
	const char* fireWarning = nullptr;
	bool locked = false; float lockX0 = 0, lockY0 = 0, lockX1 = 0, lockY1 = 0;   // the locked target's screen box, when on screen
	bool missileLock = false, noLock = false, blocked = false;
};
// Draws the display into the window part starting at (orgX, orgY) of size w x h (the part the player sees). Defined in pilot_hud_mw4.cpp.
void drawMw4Hud(ImDrawList* dl, float orgX, float orgY, float w, float h, const Mw4Frame& f);

}  // namespace mc2::pilot

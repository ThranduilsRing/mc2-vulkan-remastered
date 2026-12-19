// Pilot input journal: the per-sim-tick pilot input as one text token string, for the command-replay file.
// WHAT: everything the pilot sim path consumes in one tick (held keys, the pointer travel since the last tick, the possess/release
// and view requests), encoded bit-exact. Pure, no engine types, so it is unit-tested offline.
// WHY: pilot input is sampled per render frame but acted on per sim tick; a replay must feed the sim the same per-tick values
// without the keyboard, so the recording stores them (replay row "P <tick> <payload>").
#pragma once

#include "pilot_drive_core.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace mc2::pilot {

struct TickInput {
	Input held;                       // keys; mouseX/mouseY are unused (the pointer travel below is the mouse)
	float mouseAccX = 0.0f, mouseAccY = 0.0f;
	bool toggle = false, view = false;   // possess/release and view-cycle requests taken this tick
	int sw = 0;                          // Tab (+1) / Shift+Tab (-1): switch to the next / previous own mech
	std::uint32_t wops = 0;              // weapon-group edit ops of this tick (pilot_weapon_groups.h)
	int assist = 0;                      // 0 = no change this tick, else aim-assist mode + 1 (set when the mode changes, and at the start of a recording)
	int steer = 0;                       // 0 = no change this tick, else steering mode + 1 (0 Mouse, 1 Keys), journaled like the aim-assist mode
	bool mouseSet = false;               // the pilot mouse settings below are journaled this tick (set when they change, and at the start of a recording)
	float mouseSens = 1.0f;              // pilot mouse sensitivity in force (options PilotMouseSens)
	bool invertY = false;                // pilot invert-Y in force
};

inline bool isIdle(const TickInput& t) {
	const Input& h = t.held;
	return h.throttleKey == 0.0f && !h.fullStop && !h.fullThrottle && h.turn == 0.0f && h.twistKey == 0.0f && h.fireGroups == 0 &&
		!h.alpha && !h.jump && t.mouseAccX == 0.0f && t.mouseAccY == 0.0f && !t.toggle && !t.view && t.sw == 0 && t.wops == 0 && t.assist == 0 && t.steer == 0 && !t.mouseSet;
}

// Flag bit 12: the row carries the pilot mouse settings as two more tokens (sensitivity float bits, invert-Y). Rows recorded before it
// lack the bit and the tokens; a replay of one keeps the live options for the mouse (Astra HIGH 12-19 #140).
inline constexpr unsigned kTickMouseSettings = 0x1000u;

inline std::string encodeTick(const TickInput& t) {
	auto bits = [](float f) { std::uint32_t u; std::memcpy(&u, &f, 4); return u; };
	const Input& h = t.held;
	const unsigned flags = (h.fullStop ? 1u : 0u) | (h.fullThrottle ? 2u : 0u) | (h.alpha ? 4u : 0u) | (h.jump ? 8u : 0u) | (t.toggle ? 16u : 0u) | (t.view ? 32u : 0u) | (static_cast<unsigned>(t.assist & 3) << 6) | (t.sw > 0 ? 256u : 0u) | (t.sw < 0 ? 512u : 0u) | (static_cast<unsigned>(t.steer & 3) << 10) | (t.mouseSet ? kTickMouseSettings : 0u);
	char buf[144];
	int n = std::snprintf(buf, sizeof buf, "%x %x %x %x %x %x %x %x", flags, static_cast<unsigned>(h.fireGroups), bits(h.throttleKey), bits(h.turn),
		bits(h.twistKey), bits(t.mouseAccX), bits(t.mouseAccY), t.wops);
	if (t.mouseSet) n += std::snprintf(buf + n, sizeof buf - static_cast<std::size_t>(n), " %x %x", bits(t.mouseSens), t.invertY ? 1u : 0u);
	return buf;
}

inline std::optional<TickInput> decodeTick(std::string_view text) {
	unsigned v[10] = {};   // the 8th token (weapon ops) is absent in rows recorded before weapon groups: it reads as 0
	const std::string s(text);
	const int got = std::sscanf(s.c_str(), "%x %x %x %x %x %x %x %x %x %x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9]);
	const bool mouse = (v[0] & kTickMouseSettings) != 0;
	if (mouse ? got != 10 || v[9] > 1u : got != 7 && got != 8) return std::nullopt;
	auto flt = [](unsigned u) { float f; std::memcpy(&f, &u, 4); return f; };
	TickInput t;
	t.held.fullStop = v[0] & 1u; t.held.fullThrottle = v[0] & 2u; t.held.alpha = v[0] & 4u; t.held.jump = v[0] & 8u;
	t.toggle = v[0] & 16u; t.view = v[0] & 32u; t.assist = static_cast<int>((v[0] >> 6) & 3u); t.sw = (v[0] & 256u) ? 1 : (v[0] & 512u) ? -1 : 0;
	t.steer = static_cast<int>((v[0] >> 10) & 3u);
	t.held.fireGroups = static_cast<std::uint8_t>(v[1]);
	t.held.throttleKey = flt(v[2]); t.held.turn = flt(v[3]); t.held.twistKey = flt(v[4]);
	t.mouseAccX = flt(v[5]); t.mouseAccY = flt(v[6]); t.wops = v[7];
	if (mouse) {
		t.mouseSet = true; t.mouseSens = flt(v[8]); t.invertY = v[9] != 0u;
		if (!(t.mouseSens >= 0.25f && t.mouseSens <= 4.0f)) return std::nullopt;   // the option range (Gates/render_options.h); rejects NaN
	}
	return t;
}

}  // namespace mc2::pilot

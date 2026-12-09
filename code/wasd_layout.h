// WASD tactical key layout: W/A/S/D pan the camera like the arrow keys, and the four stock commands that sat on those
// letters move to free keys.
// WHAT: pure key arithmetic (no engine types) so the stock table, the moved table and the pan aliases are unit-tested offline.
// WHY: the command table is saved in options.cfg by index (KeyboardVersion == MAX_COMMAND), so the layout is an overlay on the
// stored bindings, never new rows. A binding the user changed (anything but the exact stock key) always wins.
#pragma once

#include <cstddef>

namespace mc2::wasdkeys {

// Command-table indices (code/missiongui.cpp commands[]).
inline constexpr int kShortAttack = 0, kEnergyWeapons = 3, kDefaultAttack = 4, kConserveAmmo = 9;
inline constexpr int kScrollUp = 30, kScrollDown = 31, kScrollLeft = 32, kScrollRight = 33;

struct Remap { int cmd; long stock; long wasd; };   // a stock command that sat on a WASD letter, and the free key it moves to
inline constexpr Remap kRemaps[] = {
	{kShortAttack,   'S', 'Z'},
	{kEnergyWeapons, 'A', 'X'},
	{kDefaultAttack, 'D', 'R'},
	{kConserveAmmo,  'W', 'K'},
};
inline constexpr std::size_t kRemapCount = sizeof(kRemaps) / sizeof(kRemaps[0]);

struct PanAlias { int cmd; long key; };   // the scroll command a bare WASD letter drives
inline constexpr PanAlias kPanAliases[] = {
	{kScrollUp, 'W'}, {kScrollLeft, 'A'}, {kScrollDown, 'S'}, {kScrollRight, 'D'},
};
inline constexpr std::size_t kPanAliasCount = sizeof(kPanAliases) / sizeof(kPanAliases[0]);

// True when any command is bound to exactly this key (modifiers included).
inline bool keyTaken(const long* keys, int n, long key) {
	for (int i = 0; i < n; ++i) if (keys[i] == key) return true;
	return false;
}

// Moves the stock WASD commands (layout on) or puts back only the ones this layout moved (layout off). `moved` remembers what
// the layout moved, so a binding the user chose to be Z/X/R/K themselves is never rewritten.
inline void sync(long* keys, bool* moved, int n, bool on) {
	for (const Remap& r : kRemaps) {
		if (r.cmd >= n) continue;
		if (on) {
			if (keys[r.cmd] == r.stock && !keyTaken(keys, n, r.wasd)) { keys[r.cmd] = r.wasd; moved[r.cmd] = true; }
		} else if (moved[r.cmd]) {
			if (keys[r.cmd] == r.wasd) keys[r.cmd] = r.stock;
			moved[r.cmd] = false;
		}
	}
}

// The key to write to options.cfg: the layout's own moves are never persisted, so the file always holds the user's bindings.
inline long persistedKey(long key, bool moved, int cmd) {
	if (moved) for (const Remap& r : kRemaps) if (r.cmd == cmd && key == r.wasd) return r.stock;
	return key;
}

// A bare WASD letter pans only while no command (stock or user-bound) owns that exact key.
inline bool panAliasActive(const long* keys, int n, const PanAlias& a) { return !keyTaken(keys, n, a.key); }

}  // namespace mc2::wasdkeys

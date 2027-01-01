// WASD tactical key layout: W/A/S/D pan the camera like the arrow keys, and the four stock commands that sat on those
// letters move to free keys.
// WHAT: pure key arithmetic (no engine types) so the stock table, the moved table and the pan aliases are unit-tested offline.
// WHY: the command table is saved in options.cfg by index (KeyboardVersion == MAX_COMMAND), so the layout is an overlay on the
// stored bindings, never new rows. A binding the user changed (anything but the exact stock key) always wins.
#pragma once

#include <cstddef>
#include <span>
#include <string>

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
inline bool keyTaken(std::span<const long> keys, long key) {
	for (long k : keys) if (k == key) return true;
	return false;
}

// Moves the stock WASD commands (layout on) or puts back only the ones this layout moved (layout off). `moved` remembers what
// the layout moved, so a binding the user chose to be Z/X/R/K themselves is never rewritten.
inline void sync(std::span<long> keys, std::span<bool> moved, bool on) {
	const int n = static_cast<int>(keys.size());
	for (const Remap& r : kRemaps) {
		if (r.cmd >= n || static_cast<std::size_t>(r.cmd) >= moved.size()) continue;
		if (on) {
			if (keys[r.cmd] == r.stock && !keyTaken(keys, r.wasd)) { keys[r.cmd] = r.wasd; moved[r.cmd] = true; }
		} else if (moved[r.cmd]) {
			if (keys[r.cmd] == r.wasd && !keyTaken(keys, r.stock)) keys[r.cmd] = r.stock;
			moved[r.cmd] = false;
		}
	}
}

// A shown key list (by command) follows a layout change made after it was built: only a key that is exactly the stock key (layout on) or
// exactly the moved key (layout off) changes, and only onto a free key, so a binding the player set stays as it is.
inline void follow(std::span<long> keys, bool on) {
	const int n = static_cast<int>(keys.size());
	for (const Remap& r : kRemaps) {
		if (r.cmd >= n) continue;
		if (on && keys[r.cmd] == r.stock && !keyTaken(keys, r.wasd)) keys[r.cmd] = r.wasd;
		else if (!on && keys[r.cmd] == r.wasd && !keyTaken(keys, r.stock)) keys[r.cmd] = r.stock;
	}
}

// Restore the stock key only if it is still free.
inline long persistedKey(std::span<const long> keys, bool moved, int cmd) {
	if (moved) for (const Remap& r : kRemaps)
		if (r.cmd == cmd && keys[cmd] == r.wasd && !keyTaken(keys, r.stock)) return r.stock;
	return keys[cmd];
}

// A bare WASD letter pans only while no command (stock or user-bound) owns that exact key.
inline bool panAliasActive(std::span<const long> keys, const PanAlias& a) { return !keyTaken(keys, a.key); }

// A key the hotkey page must ask about: a pan letter while the layout is on, or the key of a command that has no list row
// (hasRow[cmd] false), which the page cannot show or swap.
inline bool reserved(std::span<const long> keys, std::span<const bool> hasRow, bool on, long key) {
	if (on) for (const auto& a : kPanAliases) if (a.key == key) return true;
	for (std::size_t c = 0; c < keys.size() && c < hasRow.size(); ++c)
		if (!hasRow[c] && keys[c] == key) return true;
	return false;
}

inline std::string panLabel(std::span<const long> keys) {
	std::string label;
	for (const auto& a : kPanAliases) {
		if (!panAliasActive(keys, a)) continue;
		if (!label.empty()) label += " / ";
		label += static_cast<char>(a.key);
	}
	return label;
}

}  // namespace mc2::wasdkeys

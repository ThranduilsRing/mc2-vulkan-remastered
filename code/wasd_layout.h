// WASD tactical key layout: W/A/S/D pan the camera like the arrow keys, and the four stock commands that sat on those
// letters move to free keys.
// WHAT: pure key arithmetic (no engine types) so the stock table, the moved table and the pan aliases are unit-tested offline.
// WHY: the command table is saved in options.cfg by index (KeyboardVersion == MAX_COMMAND), so the layout is an overlay on the
// stored bindings, never new rows. A binding the user changed (anything but the exact stock key) always wins.
#pragma once

#include <algorithm>
#include <array>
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

// The hotkeys page edits a draft of the whole table with its own move history, so a layout change follows the dispatch rule (sync)
// on the draft, never the live table: a key the player set is never rewritten, a key the layout moved goes back.
struct Draft {
	static constexpr std::size_t kMax = 256;
	std::array<long, kMax> keys{};
	std::array<bool, kMax> moved{};
	std::size_t n = 0;

	void start(std::span<const long> liveKeys, std::span<const bool> liveMoved) {
		n = std::min(kMax, liveKeys.size());
		for (std::size_t i = 0; i < n; ++i) { keys[i] = liveKeys[i]; moved[i] = i < liveMoved.size() && liveMoved[i]; }
	}
	void layout(bool on) { sync(std::span<long>(keys.data(), n), std::span<bool>(moved.data(), n), on); }
	void edit(int cmd, long key) { if (cmd >= 0 && static_cast<std::size_t>(cmd) < n) { keys[cmd] = key; moved[cmd] = false; } }
	void defaults(std::span<const long> stockKeys, bool on) {
		n = std::min(kMax, stockKeys.size());
		for (std::size_t i = 0; i < n; ++i) { keys[i] = stockKeys[i]; moved[i] = false; }
		layout(on);
	}
};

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

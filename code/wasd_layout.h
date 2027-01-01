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

inline constexpr long kWaypointBit = 0x20000000;   // WAYPT in the command table: the row acts with the waypoint key held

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

// Restore the stock key only if it is still free.
inline long persistedKey(std::span<const long> keys, bool moved, int cmd) {
	if (moved) for (const Remap& r : kRemaps)
		if (r.cmd == cmd && keys[cmd] == r.wasd && !keyTaken(keys, r.stock)) return r.stock;
	return keys[cmd];
}

// A bare WASD letter pans only while no command (stock or user-bound) owns that exact key.
inline bool panAliasActive(std::span<const long> keys, const PanAlias& a) { return !keyTaken(keys, a.key); }

// Dispatch ignores the old extended-key bit. It stays in saved bindings.
// Rows of a saved [Keyboard] block that still mean the same command: commands are only ever added at the end, so an older block
// (fewer rows) keeps its rows and the new commands keep their defaults. A newer or unreadable block keeps none.
inline int storedKeyRows(long savedCount, int commandCount) { return savedCount > 0 && savedCount <= commandCount ? static_cast<int>(savedCount) : 0; }
inline bool sameKey(long a, long b) { return (a & ~0x100L) == (b & ~0x100L); }
// The key a command added after the stored block gets: its default, unless a stored row or the waypoint key already holds that chord
// (the player's binding wins, and two commands must never fire on one chord). Then the first of `key | modifiers[n]` that is free.
// "Taken" is the dispatch rule: the same key index, and either a waypoint row (it ignores Shift/Ctrl/Alt) or the same modifier bits.
// With every chord taken the command is left unbound (-1); dispatch skips it.
inline bool firesTogether(long a, long b) {
	constexpr long kMods = 0x11100000;   // CTRL | SHIFT | ALT
	return (a & 0xff) == (b & 0xff) && (((a | b) & kWaypointBit) != 0 || (a & kMods) == (b & kMods));
}
inline long defaultGivingWay(std::span<const long> stored, long waypointKey, long key, std::span<const long> modifiers) {
	const auto taken = [&](long k) {
		if (firesTogether(waypointKey, k)) return true;
		for (const long s : stored) if (firesTogether(s, k)) return true;
		return false;
	};
	if (!taken(key)) return key;
	for (const long m : modifiers) if (!taken(key | m)) return key | m;
	return -1;
}

// A key the hotkey page must ask about: a pan letter while the layout is on, or the key of a command that has no list row
// (hasRow[cmd] false), which the page cannot show or swap.
inline bool reserved(std::span<const long> keys, std::span<const bool> hasRow, bool on, long key) {
	if (on) for (const auto& a : kPanAliases) if (a.key == key) return true;
	for (std::size_t c = 0; c < keys.size() && c < hasRow.size(); ++c)
		if (!hasRow[c] && sameKey(keys[c], key)) return true;
	return false;
}

// The whole key table as one value: every command, hidden ones and waypoint companions included, the waypoint key, the move
// history and the layout flag. The mission's table and the hotkeys page's draft are both edited only through it, so they cannot
// follow different rules: start() reads the mission's table, store() replaces it.
struct KeyTable {
	static constexpr std::size_t kMax = 128;
	std::array<long, kMax + 1> keys{};   // keys[n] is the waypoint key: occupied like a command's key, never edited or stored
	std::array<bool, kMax + 1> moved{};
	std::array<bool, kMax + 1> hasRow{};
	std::array<std::size_t, kMax> action{};   // the first command with the same function: equal = the same action
	std::size_t n = 0;
	bool on = false;

	template <class Command>
	void start(std::span<const Command> commands, std::span<const bool> liveMoved, long waypointKey) {
		n = std::min(kMax, commands.size());
		for (std::size_t c = 0; c < n; ++c) {
			keys[c] = commands[c].key;
			moved[c] = liveMoved[c];
			hasRow[c] = commands[c].hotKeyDescriptionText != -1;
			action[c] = 0;
			while (commands[action[c]].function != commands[c].function) ++action[c];
		}
		keys[n] = waypointKey;
	}
	template <class Command>
	void store(std::span<Command> commands, std::span<bool> liveMoved) const {
		for (std::size_t c = 0; c < n; ++c) { commands[c].key = keys[c]; liveMoved[c] = moved[c]; }
	}

	void layout(bool wasd) {
		on = wasd;
		sync(std::span<long>(keys.data(), n + 1), std::span<bool>(moved.data(), n), on);
	}
	void defaults(std::span<const long> stock) {
		for (std::size_t c = 0; c < n; ++c) { keys[c] = stock[c]; moved[c] = false; }
		layout(on);
	}
	// Sets one command, and the same chord on its waypoint companion. The key is the player's from now on.
	void bind(int cmd, long key) {
		const auto isCompanion = [this](std::size_t c) { return keys[c] != -1 && (keys[c] & kWaypointBit); };
		if (isCompanion(cmd)) key |= kWaypointBit;
		else for (std::size_t c = 0; c < n; ++c)
			if (action[c] == action[cmd] && isCompanion(c)) keys[c] = key | kWaypointBit;
		keys[cmd] = key;
		moved[cmd] = false;
	}
	// A hidden shortcut for the same action on this key would fire it twice in one frame.
	bool doubles(int cmd, long key) const {
		for (std::size_t c = 0; c < n; ++c)
			if (static_cast<int>(c) != cmd && !hasRow[c] && action[c] == action[cmd] && sameKey(keys[c], key)) return true;
		return false;
	}
	// Another listed command on this key, after `from`; -1 = none.
	int rowOn(long key, int cmd, int from = -1) const {
		for (int c = from + 1; c < static_cast<int>(n); ++c) if (c != cmd && hasRow[c] && sameKey(keys[c], key)) return c;
		return -1;
	}
	bool asks(long key) const { return reserved(std::span(keys.data(), n + 1), std::span(hasRow.data(), n + 1), on, key); }
	// Where a swap sends the other command: its stock key if that is free in this table, else the key the edited command gives up.
	long partnerKey(int partner, int cmd, std::span<const long> stock) const {
		return rowOn(stock[partner], -1) < 0 && !asks(stock[partner]) ? stock[partner] : keys[cmd];
	}
	// The player's choice on the page: every other listed command on the key makes room, then the key is bound. The layout runs
	// again as it does every mission frame, so the page shows at once what a freed key changes.
	void rebind(int cmd, long key, std::span<const long> stock) {
		for (int c = rowOn(key, cmd); c >= 0; c = rowOn(key, cmd, c)) bind(c, partnerKey(c, cmd, stock));
		bind(cmd, key);
		layout(on);
	}
};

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

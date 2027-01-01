// The [Keyboard] block of options.cfg as pure text functions, so an old file's load and save is testable without the game.
// WHAT: Key0..Key<n-1> by row number, KeyboardVersion, WayPointKey, UseLeftRightMouseProfile. The pad and joystick strings are separate.
// WHY: the input work must never change what an old file does. A block whose KeyboardVersion is not the row count gives the defaults.
#pragma once

#include "Gates/render_options_cfg.h"
#include "../mclib/inifile.h"
#include "wasd_layout.h"

#include <string>
#include <string_view>

namespace mc2::keyblock {

struct KeyBlock {
	int status = -1;   // 0 = read; -1 = no block, or a stale one (different row count): the table is then the defaults
	wasdkeys::KeyTable table;   // keys[n] is the waypoint key; `moved` is always clear after a read: the file holds the player's bindings
	bool leftRight = false;
};

// Read with the engine's own FitIniFile, so an old file means exactly what it always did (hex, duplicates, comments, missing rows).
inline KeyBlock parseKeyBlock(std::string_view text, const wasdkeys::KeyTable& defaults, bool leftRightDefault = false) {
	KeyBlock out;
	out.table = defaults;
	out.leftRight = leftRightDefault;
	std::string copy(text);
	FitIniFile file;
	if (copy.empty() || file.open(copy.data(), static_cast<int>(copy.size())) != NO_ERR) return out;
	long version = -1;
	if (file.seekBlock("Keyboard") == NO_ERR) file.readIdLong("KeyboardVersion", version);
	if (version != static_cast<long>(defaults.n)) { file.close(); return out; }   // no block, or a stale one: the defaults
	for (std::size_t c = 0; c < defaults.n; ++c) {
		file.readIdLong("Key" + std::to_string(c), out.table.keys[c]);
		out.table.moved[c] = false;   // the file holds the player's bindings
	}
	file.readIdLong("WayPointKey", out.table.keys[defaults.n]);
	file.readIdBoolean("UseLeftRightMouseProfile", out.leftRight);
	file.close();
	out.status = 0;
	return out;
}

inline std::string writeKeyBlock(std::string text, const KeyBlock& block) {
	namespace cfg = mc2::options::cfg;
	const auto& t = block.table;
	const auto set = [&](const std::string& key, char type, const std::string& value) { text = cfg::setRaw(std::move(text), "Keyboard", key, type, value); };
	set("KeyboardVersion", 'l', std::to_string(t.n));
	for (std::size_t i = 0; i < t.n; ++i)
		set("Key" + std::to_string(i), 'l', std::to_string(wasdkeys::persistedKey(std::span<const long>(t.keys.data(), t.n + 1), t.moved[i], static_cast<int>(i))));
	set("WayPointKey", 'l', std::to_string(t.keys[t.n]));
	set("UseLeftRightMouseProfile", 'b', block.leftRight ? "TRUE" : "FALSE");
	return text;
}

}  // namespace mc2::keyblock

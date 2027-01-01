// The [Keyboard] block of options.cfg as pure text functions, so an old file's load and save is testable without the game.
// WHAT: Key0..Key<n-1> by row number, KeyboardVersion, WayPointKey, UseLeftRightMouseProfile. The pad and joystick strings are separate.
// WHY: the input work must never change what an old file does. A block whose KeyboardVersion is not the row count gives the defaults.
#pragma once

#include "Gates/render_options_cfg.h"
#include "wasd_layout.h"

#include <charconv>
#include <string>
#include <string_view>

namespace mc2::keyblock {

struct KeyBlock {
	int status = -1;   // 0 = read; -1 = no block, or a stale one (different row count): the table is then the defaults
	wasdkeys::KeyTable table;   // keys[n] is the waypoint key; `moved` is always clear after a read: the file holds the player's bindings
	bool leftRight = false;
};

inline KeyBlock parseKeyBlock(std::string_view text, const wasdkeys::KeyTable& defaults, bool leftRightDefault = false) {
	namespace cfg = mc2::options::cfg;
	KeyBlock out;
	out.table = defaults;
	out.leftRight = leftRightDefault;
	bool inBlock = false, sawBlock = false;
	long version = -1;
	for (std::size_t pos = 0; pos < text.size();) {
		const auto l = cfg::detail::lineAt(text, pos);
		pos = l.next;
		const auto line = mc2::options::detail::trim(text.substr(l.begin, l.end - l.begin));
		if (mc2::options::detail::equalsNoCase(line, "FITend")) { inBlock = false; continue; }
		if (!line.empty() && line[0] == '[') {
			inBlock = mc2::options::detail::equalsNoCase(line, "[Keyboard]");
			if (inBlock) sawBlock = true;
			continue;
		}
		char type = 0;
		std::string_view key, value;
		if (!inBlock || !cfg::detail::parseLine(line, type, key, value)) continue;
		long v = 0;
		const bool number = std::from_chars(value.data(), value.data() + value.size(), v).ec == std::errc{};
		if (mc2::options::detail::equalsNoCase(key, "UseLeftRightMouseProfile")) {
			out.leftRight = mc2::options::detail::equalsNoCase(value, "TRUE") || mc2::options::detail::equalsNoCase(value, "1");
		} else if (!number) {
			continue;
		} else if (mc2::options::detail::equalsNoCase(key, "KeyboardVersion")) {
			version = v;
		} else if (mc2::options::detail::equalsNoCase(key, "WayPointKey")) {
			out.table.keys[defaults.n] = v;
		} else if (key.size() > 3 && mc2::options::detail::equalsNoCase(key.substr(0, 3), "Key")) {
			std::size_t row = 0;
			const auto digits = key.substr(3);
			if (std::from_chars(digits.data(), digits.data() + digits.size(), row).ec == std::errc{} && row < defaults.n) out.table.keys[row] = v;
		}
	}
	if (!sawBlock || version != static_cast<long>(defaults.n)) {
		out.table = defaults;
		out.leftRight = leftRightDefault;
		return out;
	}
	for (std::size_t c = 0; c < defaults.n; ++c) out.table.moved[c] = false;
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

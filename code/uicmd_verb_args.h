// Pure argument parsing for the scenario verbs in missiongui_uicmd_verbs.cpp (no engine types; unit-tested in tests/unit/test_command_verbs.cpp).
#pragma once
#include <charconv>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace uicmd_verb {

inline std::optional<long> parseId(std::string_view s) {
	long id = 0;
	const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), id);
	if (s.empty() || ec != std::errc{} || end != s.data() + s.size()) return std::nullopt;
	return id;
}

struct WalkArgs { std::string unit; float x = 0.0f, y = 0.0f; };

// "<unit partId|name> <x,y>" (or "<x> <y>"), the text after "walk-unit-offscreen ".
inline std::optional<WalkArgs> parseWalkArgs(std::string_view view) {
	const std::string buf(view);   // sscanf needs a NUL-terminated string
	const char* text = buf.c_str();
	char unit[64] = {0};
	float x = 0, y = 0;
	if (sscanf(text, "%63s %f,%f", unit, &x, &y) != 3 && sscanf(text, "%63s %f %f", unit, &x, &y) != 3) return std::nullopt;
	return WalkArgs{unit, x, y};
}

}   // namespace uicmd_verb

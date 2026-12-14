#pragma once
// The save a Delete press targets: the typed name resolved afresh against the listed saves.
// The prompt text and the removal path both use the returned stored name (its on-disk case).
#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::save_delete {

inline bool sameName(std::string_view a, std::string_view b) {
	return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
		return std::tolower(x) == std::tolower(y);
	});
}

inline std::optional<std::string> resolve(std::string_view typed, const std::vector<std::string>& listed) {
	if (typed.empty())
		return std::nullopt;
	for (const std::string& name : listed)
		if (sameName(typed, name))
			return name;
	return std::nullopt;
}

} // namespace mc2::save_delete

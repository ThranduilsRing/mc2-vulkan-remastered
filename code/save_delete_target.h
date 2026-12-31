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
	for (const std::string& name : listed)	// Linux and Mac can list "Day1" and "day1": the exact one is the one picked
		if (name == typed)
			return name;
	for (const std::string& name : listed)
		if (sameName(typed, name))
			return name;
	return std::nullopt;
}

// A confirm deletes only the save the question was asked about, never one picked since.
inline bool confirmed(std::string_view asked, std::string_view current) {
	return !asked.empty() && asked == current;
}

// The file the removal deletes: the stored name keeps its case (a Linux or Mac save "Day1" is not "day1.fit").
inline std::string removalPath(std::string_view dir, std::string_view stored) {
	std::string path(dir);
	path += stored;
	if (path.size() < 4 || !sameName(std::string_view(path).substr(path.size() - 4), ".fit"))
		path += ".fit";
	return path;
}

} // namespace mc2::save_delete

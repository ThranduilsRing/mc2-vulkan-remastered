#pragma once
// The one owner of "does this text name anything" and of the order a display name is chosen in:
// resource ID -> free-text name -> variant name -> chassis name. Mod data points chassis, weapon and
// vehicle name cells at stock string-table slots the stock table never filled ("undefined"), so a
// lookup that trusts the slot alone puts that word on screen.
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::names {

// The text without the blanks around it.
inline std::string_view trimmed(std::string_view text) {
	const auto blank = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
	while (!text.empty() && blank(text.front())) text.remove_prefix(1);
	while (!text.empty() && blank(text.back())) text.remove_suffix(1);
	return text;
}

// The NameID cell of the master list holds an mc2res.dll slot or free text, the chassis' display name.
// CSVFile::readLong always reports success (text that is not a number reads as 0), so the cell is read as
// text first. It is the slot only when the whole cell, trimmed, is one integer: a name may start with a
// digit or a sign ("3D Custom", "+Uziel") and is the name all the same.
template <class Csv>
inline void readNameCell(Csv& csv, long row, long col, long& id, char* text, size_t textSize) {
	std::string cell(256, '\0');
	if (csv.readString(row, col, cell.data(), static_cast<unsigned long>(cell.size()), true) != 0) return; // NO_ERR
	auto whole = trimmed({cell.data(), cell.find('\0')});
	if (whole.size() >= 2 && whole.front() == '"' && whole.back() == '"') {
		whole.remove_prefix(1);
		whole.remove_suffix(1);
	}
	const size_t sign = !whole.empty() && (whole.front() == '-' || whole.front() == '+');
	if (whole.size() > sign && whole.find_first_not_of("0123456789", sign) == std::string_view::npos) {
		id = std::strtol(whole.data(), nullptr, 10);
		return;
	}
	if (textSize == 0) return;
	const size_t length = std::min(whole.size(), textSize - 1);
	std::copy_n(whole.begin(), static_cast<std::ptrdiff_t>(length), text);
	text[length] = '\0';
}

inline bool iequals(std::string_view a, std::string_view b) {
	return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
		[](char l, char r) { return std::tolower(static_cast<unsigned char>(l)) == std::tolower(static_cast<unsigned char>(r)); });
}

// Blank, the spreadsheet placeholder or the catalog's own missing text carries no name.
inline bool usable(std::string_view text) {
	text = trimmed(text);
	if (text.empty()) return false;
	for (const std::string_view marker : {"undefined", "<missing-string", "NULL for ID"})
		if (text.size() >= marker.size() && iequals(text.substr(0, marker.size()), marker)) return false;
	return true;
}

// Which names a list shows: usable, and once per resolved display name (ASCII case-insensitive).
// Mod vehicles can share an unresolved NameID (often 0) while resolving to distinct authored or fallback names.
inline bool firstDisplayName(std::vector<std::string>& seen, std::string_view name) {
	if (!usable(name)) return false;
	for (const auto& prior : seen)
		if (iequals(prior, name)) return false;
	seen.emplace_back(name);
	return true;
}

// Names are short. Two mods can point one string slot at different text (MC2X "Monster" and a stock
// ammunition description share slot 34212); a paragraph in a name slot is the other mod's text.
inline bool nameLike(std::string_view text) { return trimmed(text).size() <= 60; }

// Authored one-word names run a suffix into the chassis ("MarauderIIC"): a run of two or more capitals after a
// lowercase letter starts its own word.
inline std::string spaced(std::string_view text) {
	std::string out;
	const auto upper = [](char c) { return std::isupper(static_cast<unsigned char>(c)) != 0; };
	for (size_t i = 0; i < text.size(); ++i) {
		if (i > 0 && i + 1 < text.size() && upper(text[i]) && upper(text[i + 1]) && std::islower(static_cast<unsigned char>(text[i - 1])))
			out += ' ';
		out += text[i];
	}
	return out;
}

inline std::string resolve(std::string_view resource, std::string_view freeText, std::string_view variant, std::string_view chassis) {
	for (const std::string_view candidate : {resource, freeText, variant, chassis})
		if (usable(candidate) && nameLike(candidate)) return spaced(candidate);
	for (const std::string_view candidate : {resource, freeText, variant, chassis})
		if (usable(candidate)) return spaced(candidate);
	return {};
}

// Logistics and the mission pilot must use the same callsign for carry-over.
inline std::string pilotCallsign(std::string_view resource, std::string_view authored, std::string_view profileStem) {
	if (usable(resource)) return std::string(resource);
	return std::string(usable(authored) ? authored : profileStem);
}

// The string table's text for `id`, blank when the slot carries no name.
std::string resource(long id);

} // namespace mc2::names

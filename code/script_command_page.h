// The script command page (docs/modding/abl-script-functions.md): the table between two marker comments is written by the game.
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace mc2 {

// The page with what lies between its two marker comments replaced by `table` (LF lines). The page keeps its own line endings:
// a CRLF page gets a CRLF table. Empty when a marker is missing, the page is then left alone.
inline std::optional<std::string> spliceCommandTable (std::string page, std::string_view table) {
	constexpr std::string_view begin = "<!-- script-commands:begin -->", end = "<!-- script-commands:end -->";
	const size_t b = page.find(begin);
	if (b == std::string::npos)
		return std::nullopt;
	size_t from = b + begin.size();
	const size_t to = page.find(end, from);
	if (to == std::string::npos)
		return std::nullopt;
	const bool crlf = page.compare(from, 2, "\r\n") == 0;
	if (from < to && page[from] == '\r') ++from;
	if (from < to && page[from] == '\n') ++from;
	std::string rows;
	for (char c : table) {
		if (c == '\n' && crlf) rows += '\r';
		rows += c;
	}
	page.replace(from, to - from, rows);
	return page;
}

}

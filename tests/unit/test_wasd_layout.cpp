// Trigger paths: code/wasd_layout.h, code/missiongui.cpp (the commands[] table), GameOS/include/gameos.hpp (KEY_ values).
// The stock key column is read from the real table source, so a row added or moved there is seen here.
#include "wasd_layout.h"
#include "doctest.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {
constexpr long kShift = 0x01000000, kCtrl = 0x10000000, kAlt = 0x00100000, kWayPt = 0x20000000;

std::string slurp(const std::filesystem::path& p) {
	std::ifstream in(p, std::ios::binary);
	std::stringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

struct Table {
	std::vector<long> keys;
	std::vector<std::string> rows;
};

Table stockTable() {
	const std::filesystem::path root(MC2_REPO_ROOT);
	std::map<std::string, long> names = {{"SHIFT", kShift}, {"CTRL", kCtrl}, {"ALT", kAlt}, {"WAYPT", kWayPt}};
	const std::string hpp = slurp(root / "GameOS/include/gameos.hpp");
	const std::regex keyDef(R"(\b(KEY_\w+)\s*=\s*('.'|0x[0-9A-Fa-f]+|\d+)\s*,)");
	for (std::sregex_iterator it(hpp.begin(), hpp.end(), keyDef), end; it != end; ++it) {
		const std::string v = (*it)[2];
		names[(*it)[1]] = v[0] == '\'' ? static_cast<long>(v[1]) : std::stol(v, nullptr, 0);
	}
	const std::string src = slurp(root / "code/missiongui.cpp");
	const auto begin = src.find("commands[MAX_COMMAND] = {");
	const auto stop = src.find("};", begin);
	REQUIRE(begin != std::string::npos);
	REQUIRE(stop != std::string::npos);
	Table t;
	std::istringstream lines(src.substr(begin, stop - begin));
	std::string line;
	std::getline(lines, line);
	while (std::getline(lines, line)) {
		const auto first = line.find_first_not_of(" \t\r");
		if (first == std::string::npos || line.compare(first, 2, "//") == 0) continue;
		const auto comma = line.find(',', first);
		REQUIRE(comma != std::string::npos);
		long key = 0;
		std::istringstream expr(line.substr(first, comma - first));
		std::string tok;
		while (std::getline(expr, tok, '|')) {
			tok.erase(0, tok.find_first_not_of(" \t"));
			tok.erase(tok.find_last_not_of(" \t") + 1);
			const auto n = names.find(tok);
			INFO("unresolved key token '" << tok << "' in: " << line);
			if (n != names.end()) key |= n->second;
			else { REQUIRE(tok.size() > 2); key |= std::stol(tok, nullptr, 0); }
		}
		t.keys.push_back(key);
		t.rows.push_back(line);
	}
	return t;
}

int dupCount(const std::vector<long>& keys) {
	int d = 0;
	for (size_t i = 0; i < keys.size(); ++i)
		for (size_t j = i + 1; j < keys.size(); ++j) if (keys[i] == keys[j]) ++d;
	return d;
}

bool contains(const std::vector<long>& keys, long k) { for (long x : keys) if (x == k) return true; return false; }

std::vector<long> layout(std::vector<long> keys, std::vector<char>& moved, bool on) {
	std::vector<char> m(moved);
	bool flags[256] = {};
	for (size_t i = 0; i < m.size(); ++i) flags[i] = m[i] != 0;
	mc2::wasdkeys::sync(keys, flags, on);
	for (size_t i = 0; i < m.size(); ++i) moved[i] = flags[i];
	return keys;
}
}  // namespace

TEST_CASE("wasd layout indices point at the stock commands they move and the scroll commands they alias") {
	const Table t = stockTable();
	REQUIRE(t.keys.size() == 107);   // MAX_COMMAND is 108; the last slot is a reserved zero entry
	using namespace mc2::wasdkeys;
	for (const Remap& r : kRemaps) CHECK(t.keys[r.cmd] == r.stock);
	CHECK(t.rows[kShortAttack].find("attackShort") != std::string::npos);
	CHECK(t.rows[kEnergyWeapons].find("energyWeapons") != std::string::npos);
	CHECK(t.rows[kDefaultAttack].find("defaultAttack") != std::string::npos);
	CHECK(t.rows[kConserveAmmo].find("conserveAmmo") != std::string::npos);
	CHECK(t.rows[kScrollUp].find("scrollUp") != std::string::npos);
	CHECK(t.rows[kScrollDown].find("scrollDown") != std::string::npos);
	CHECK(t.rows[kScrollLeft].find("scrollLeft") != std::string::npos);
	CHECK(t.rows[kScrollRight].find("scrollRight") != std::string::npos);
}

TEST_CASE("wasd layout on: no duplicate bindings, every command still bound, WASD letters free for panning") {
	const Table t = stockTable();
	std::vector<char> moved(t.keys.size(), 0);
	const auto on = layout(t.keys, moved, true);
	for (size_t i = 0; i < t.keys.size(); ++i)   // the stock table may already share a key between two commands; list them
		for (size_t j = i + 1; j < t.keys.size(); ++j) if (t.keys[i] == t.keys[j]) MESSAGE("stock duplicate: rows " << i << " and " << j << ": " << t.rows[i] << " | " << t.rows[j]);
	CHECK(dupCount(on) == dupCount(t.keys));   // the layout adds no duplicate
	for (size_t i = 0; i < on.size(); ++i) CHECK((on[i] == t.keys[i] || moved[i] != 0));
	int changed = 0;
	for (size_t i = 0; i < on.size(); ++i) if (on[i] != t.keys[i]) ++changed;
	CHECK(changed == 4);
	for (const auto& r : mc2::wasdkeys::kRemaps) { CHECK(on[r.cmd] == r.wasd); CHECK(!contains(t.keys, r.wasd)); }
	for (const auto& a : mc2::wasdkeys::kPanAliases) CHECK(mc2::wasdkeys::panAliasActive(on, a));
	CHECK(mc2::wasdkeys::panLabel(on) == "W / A / S / D");
	CHECK(mc2::wasdkeys::panLabel(t.keys).empty());
	// Stock: the letters belong to commands, so a pan alias would be inactive without the move.
	for (const auto& a : mc2::wasdkeys::kPanAliases) CHECK_FALSE(mc2::wasdkeys::panAliasActive(t.keys, a));
}

TEST_CASE("wasd layout off is the byte-identical stock table, also after being on") {
	const Table t = stockTable();
	std::vector<char> moved(t.keys.size(), 0);
	CHECK(layout(t.keys, moved, false) == t.keys);
	auto on = layout(t.keys, moved, true);
	CHECK(on != t.keys);
	CHECK(layout(on, moved, false) == t.keys);
}

TEST_CASE("wasd layout: explicit user bindings win") {
	const Table t = stockTable();
	using namespace mc2::wasdkeys;
	{   // short attack rebound by the user stays put, on or off
		auto keys = t.keys; keys[kShortAttack] = 'T';
		std::vector<char> moved(keys.size(), 0);
		auto on = layout(keys, moved, true);  CHECK(on[kShortAttack] == 'T');
		CHECK(layout(on, moved, false)[kShortAttack] == 'T');
	}
	{   // the user already put another command on Z: short attack stays on S, so S is not stolen for panning
		auto keys = t.keys; keys[1] = 'Z';
		std::vector<char> moved(keys.size(), 0);
		auto on = layout(keys, moved, true);
		CHECK(on[kShortAttack] == 'S');
		CHECK_FALSE(panAliasActive(on, kPanAliases[2]));
		CHECK(panLabel(on) == "W / A / D");
		CHECK(dupCount(on) == dupCount(t.keys));
	}
	{   // a user who bound short attack to Z themselves keeps it when the layout is turned off
		auto keys = t.keys; keys[kShortAttack] = 'Z';
		std::vector<char> moved(keys.size(), 0);
		auto on = layout(keys, moved, true);
		CHECK(layout(on, moved, false)[kShortAttack] == 'Z');
	}
	{   // the file holds the pre-layout key for a layout move
		auto keys = t.keys;
		std::vector<char> moved(keys.size(), 0);
		auto on = layout(keys, moved, true);
		CHECK(persistedKey(on, moved[kConserveAmmo] != 0, kConserveAmmo) == 'W');
		on[8] = 'S';
		CHECK(persistedKey(on, moved[kShortAttack] != 0, kShortAttack) == 'Z');
		CHECK(layout(on, moved, false)[kShortAttack] == 'Z');
	}
	{
		long keys[] = {'S', 'Z'};
		bool moved[] = {false};
		sync(keys, moved, true);
		CHECK(keys[0] == 'S');
		keys[1] = 'W';
		CHECK_FALSE(panAliasActive(keys, kPanAliases[0]));
	}
}

TEST_CASE("wasd layout: the hotkeys draft follows a layout toggle by its own history") {
	const Table t = stockTable();
	using namespace mc2::wasdkeys;
	const auto start = [&](const std::vector<long>& keys, const std::vector<char>& m) {
		Draft d;
		bool flags[256] = {};
		for (size_t i = 0; i < m.size(); ++i) flags[i] = m[i] != 0;
		d.start(keys, std::span<const bool>(flags, keys.size()));
		return d;
	};
	const auto stockDraft = [&] { return start(t.keys, std::vector<char>(t.keys.size(), 0)); };
	const auto table = [](const Draft& d) { return std::vector<long>(d.keys.begin(), d.keys.begin() + d.n); };
	const auto accepted = [&](const Draft& d, bool on) {   // what ACCEPT stores: one more sync changes nothing
		Draft again = d;
		again.layout(on);
		CHECK(again.keys == d.keys);
		CHECK(again.moved == d.moved);
	};
	{   // a. a key chosen while the layout is off stays through on and off
		Draft d = stockDraft();
		d.edit(kShortAttack, 'Z');
		d.layout(true);  CHECK(d.keys[kShortAttack] == 'Z');  accepted(d, true);
		d.layout(false); CHECK(d.keys[kShortAttack] == 'Z');  accepted(d, false);
	}
	{   // b. DEFAULT drops an edit and follows the layout both ways
		Draft d = stockDraft();
		d.edit(kShortAttack, 'T');
		d.defaults(t.keys, false);
		d.layout(true);  CHECK(d.keys[kShortAttack] == 'Z');  accepted(d, true);
		d.layout(false); CHECK(d.keys[kShortAttack] == 'S');  accepted(d, false);
	}
	{   // c. Z taken by an edit: short attack stays on S, nothing is doubled
		Draft d = stockDraft();
		d.edit(kEnergyWeapons, 'Z');
		const int dupsBefore = dupCount(table(d));
		d.layout(true);
		CHECK(d.keys[kShortAttack] == 'S');
		CHECK(dupCount(table(d)) == dupsBefore);
		accepted(d, true);
	}
	{   // d. live table moved S to Z: off puts S back, on moves it again, and the file gets S
		std::vector<char> m(t.keys.size(), 0);
		Draft d = start(layout(t.keys, m, true), m);
		CHECK(d.keys[kShortAttack] == 'Z');
		d.layout(false); CHECK(d.keys[kShortAttack] == 'S');  accepted(d, false);
		d.layout(true);  CHECK(d.keys[kShortAttack] == 'Z');
		CHECK(persistedKey(table(d), d.moved[kShortAttack], kShortAttack) == 'S');
		d.layout(false); CHECK(d.keys[kShortAttack] == 'S');  accepted(d, false);
	}
	{   // e. Z chosen by the player with the layout on and S free: off keeps Z
		auto keys = t.keys; keys[kShortAttack] = 'Z';
		Draft d = start(keys, std::vector<char>(keys.size(), 0));
		d.layout(true);  CHECK(d.keys[kShortAttack] == 'Z');
		d.layout(false); CHECK(d.keys[kShortAttack] == 'Z');  accepted(d, false);
	}
	{   // f. an edit and its swap partner, then two toggles: no key twice more than the stock table
		Draft d = stockDraft();
		d.edit(kShortAttack, 'A');
		d.edit(kEnergyWeapons, 'S');
		d.layout(true);  d.layout(false);
		CHECK(dupCount(table(d)) == dupCount(t.keys));
		CHECK(d.keys[kShortAttack] == 'A');
		CHECK(d.keys[kEnergyWeapons] == 'S');
		accepted(d, false);
	}
}

TEST_CASE("wasd layout: a key the page cannot show or swap is reserved") {
	const Table t = stockTable();
	using namespace mc2::wasdkeys;
	std::vector<char> moved(t.keys.size(), 0);
	const auto on = layout(t.keys, moved, true);
	std::vector<char> rowFlags(on.size(), 1);
	rowFlags[kDefaultAttack] = rowFlags[kConserveAmmo] = 0;
	bool hasRow[256] = {};
	for (size_t i = 0; i < rowFlags.size(); ++i) hasRow[i] = rowFlags[i] != 0;
	const std::span<const bool> rows(hasRow, on.size());
	for (const auto& a : kPanAliases) { CHECK(reserved(on, rows, true, a.key)); }
	CHECK(reserved(on, rows, true, 'R'));    // default attack moved here
	CHECK(reserved(on, rows, true, 'K'));    // conserve ammo moved here
	CHECK_FALSE(reserved(on, rows, true, 'Z'));
	CHECK_FALSE(reserved(t.keys, rows, false, 'S'));   // layout off: S belongs to a row, the swap question covers it
	CHECK(reserved(t.keys, rows, false, 'D'));         // default attack holds D, and no row shows it
}

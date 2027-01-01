// Trigger paths: code/key_block.h, code/missiongui_debugkeys.cpp (loadHotKeys / saveHotKeys), Gates/gamepad_bindings.h.
#include "doctest.h"
#include "key_block.h"
#include "Gates/gamepad_bindings.h"

#include <string>

namespace {
using namespace mc2::keyblock;
namespace wk = mc2::wasdkeys;
constexpr long kShift = 0x01000000, kCtrl = 0x10000000, kAlt = 0x00100000;
constexpr std::size_t kRows = wk::kScrollRight + 3, kPause = 5;   // a table long enough for the WASD rows and the pan rows
constexpr long kEscape = 27, kF10 = 68, kOther = 1000;

wk::KeyTable stock() {
	wk::KeyTable t;
	t.n = kRows;
	for (std::size_t c = 0; c < kRows; ++c) { t.keys[c] = kOther + static_cast<long>(c); t.hasRow[c] = true; t.action[c] = c; }
	for (const auto& r : wk::kRemaps) t.keys[r.cmd] = r.stock;
	t.keys[kPause] = kEscape;
	t.keys[kRows] = kOther + 500;   // the waypoint key
	return t;
}

std::string crlf(std::string s) { for (std::size_t i = 0; (i = s.find('\n', i)) != std::string::npos; i += 2) s.insert(i, "\r"); return "FITini\r\n" + s; }
std::string keyboard(const wk::KeyTable& t, std::string version, std::string waypoint, std::string lr) {
	std::string s = "[Keyboard]\nl KeyboardVersion = " + version + "\n";
	for (std::size_t c = 0; c < t.n; ++c) s += "l Key" + std::to_string(c) + " = " + std::to_string(t.keys[c]) + "\n";
	return s + "l WayPointKey = " + waypoint + "\nb UseLeftRightMouseProfile = " + lr + "\n";
}
std::string keyboard(const wk::KeyTable& t) { return keyboard(t, std::to_string(t.n), std::to_string(t.keys[t.n]), "FALSE"); }
std::string file(const std::string& block) { return crlf("[MechCommander2]\nl Width = 800\n" + block + "FITend\n"); }
std::string save(const std::string& text, const wk::KeyTable& d, bool wasd = false) {
	auto b = parseKeyBlock(text, d); b.table.layout(wasd);
	return writeKeyBlock(text, b); }
bool has(const wk::KeyTable& t, long key) { for (std::size_t c = 0; c < t.n; ++c) if (t.keys[c] == key) return true; return false; }
}  // namespace

TEST_CASE("key block: no block gives the defaults, and a saved block loads back to the same table") {
	const auto d = stock();
	const auto b = parseKeyBlock(crlf("[MechCommander2]\nl Width = 800\nFITend\n"), d);
	CHECK((b.status == -1 && b.table.keys == d.keys));
	const auto again = parseKeyBlock(writeKeyBlock(crlf("[MechCommander2]\nl Width = 800\nFITend\n"), b), d);
	CHECK((again.status == 0 && again.table.keys == d.keys));
}

TEST_CASE("key block: a stock block, a moved pause and modifier rows survive load and save byte for byte") {
	const auto d = stock();
	CHECK(save(file(keyboard(d)), d) == file(keyboard(d)));
	auto t = d;
	t.keys[kPause] = kF10;
	const auto c = parseKeyBlock(file(keyboard(t)), d);
	CHECK((c.table.keys[kPause] == kF10 && !has(c.table, kEscape)));
	CHECK(save(file(keyboard(t)), d) == file(keyboard(t)));
	t = d;
	t.keys[6] |= kShift; t.keys[7] |= kCtrl; t.keys[8] |= kAlt; t.keys[10] |= wk::kWaypointBit;
	CHECK(save(file(keyboard(t)), d) == file(keyboard(t)));
}

TEST_CASE("key block: WASD camera keys on write the player's rows back, off puts back only the moved rows") {
	const auto d = stock(); auto t = d;
	t.keys[wk::kEnergyWeapons] = 'Q';   // the player's own key on a row the layout would move
	const std::string in = file(keyboard(t));
	auto b = parseKeyBlock(in, d);
	b.table.layout(true);
	CHECK(b.table.keys[wk::kShortAttack] == 'Z');   // moved rows: the keys dispatched are the keys the list shows
	CHECK(writeKeyBlock(in, b) == in);   // persistedKey puts the stock key back in the file
	b.table.layout(false);
	CHECK((b.table.keys[wk::kShortAttack] == 'S' && b.table.keys[wk::kEnergyWeapons] == 'Q'));
	CHECK(save(in, d, true) == in);
}

TEST_CASE("key block: another row count is stale and gives the defaults; the waypoint key and mouse profile are kept") {
	const auto d = stock();
	const auto stale = parseKeyBlock(file(keyboard(d, std::to_string(d.n - 1), "9", "TRUE")), d);
	CHECK((stale.status == -1 && stale.table.keys == d.keys));   // known fault (review 12 LOW 8): a version other than the row count drops the block
	const std::string in = file(keyboard(d, std::to_string(d.n), "9", "TRUE"));
	const auto b = parseKeyBlock(in, d);
	CHECK((b.table.keys[d.n] == 9 && b.leftRight));
	CHECK(writeKeyBlock(in, b) == in);
}

TEST_CASE("key block: a save leaves other blocks and comments untouched") {
	const auto d = stock();
	auto t = d;
	t.keys[3] = 'Q';
	const std::string rest = "[Other]\nl X = 2\n// tail comment\n";
	const std::string in = crlf("// head comment\n[MechCommander2]\nl Width = 800\n" + keyboard(d) + rest + "FITend\n");
	auto b = parseKeyBlock(in, d);
	b.table.keys[3] = 'Q';
	CHECK(writeKeyBlock(in, b) == crlf("// head comment\n[MechCommander2]\nl Width = 800\n" + keyboard(t) + rest + "FITend\n"));
}

TEST_CASE("pad string: a saved string formats back the same, an unknown action or button is skipped") {
	using namespace gos::gamepad;
	CHECK(formatBindings(parseBindings("FIRE1=X;VIEW=B")) == "FIRE1=X;VIEW=B");
	CHECK(formatBindings(parseBindings("FIRE1=X;BOGUS=A;VIEW=NOPE;ROTL=LT")) == "FIRE1=X;ROTL=LT");
}

TEST_CASE("key block: an odd old file reads as FitIniFile reads it (duplicate row, hex, missing rows)") {
	const auto d = stock();
	std::string in = crlf("[Keyboard]\nl KeyboardVersion = " + std::to_string(d.n) + "\nl Key3 = 7\nl Key3 = 8\nl Key4 = 0x41\nFITend\n");
	FitIniFile f;
	REQUIRE((f.open(in.data(), static_cast<int>(in.size())) == NO_ERR && f.seekBlock("Keyboard") == NO_ERR));
	auto legacy = d.keys;   // the old loader read the version, then every row in order
	long version = -1; f.readIdLong("KeyboardVersion", version);
	for (std::size_t c = 0; c < d.n; ++c) f.readIdLong("Key" + std::to_string(c), legacy[c]);
	f.readIdLong("WayPointKey", legacy[d.n]);
	const auto b = parseKeyBlock(in, d);
	CHECK(b.table.keys == legacy);
}

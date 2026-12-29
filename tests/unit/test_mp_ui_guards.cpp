#include "doctest.h"
#include "../../code/mp_ui_guards.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

using namespace mc2::mpui;

namespace
{
std::string source(const char* path)
{
	std::ifstream file(std::filesystem::path(MC2_REPO_ROOT) / path);
	REQUIRE(file.good());
	return std::string((std::istreambuf_iterator<char>(file)), {});
}
bool has(const std::string& text, const char* needle) { return text.find(needle) != std::string::npos; }
}

TEST_CASE("mp ui #20 chat capacity is capped at the backing array")
{
	CHECK(clampChatCapacity(5, 4) == 4);
	CHECK(clampChatCapacity(3, 4) == 3);
	CHECK(clampChatCapacity(0, 4) == 1);
	CHECK(clampChatCapacity(-7, 4) == 1);
	const auto cpp = source("code/chatwindow.cpp");
	CHECK_MESSAGE(has(cpp, "clampChatCapacity("), "chatwindow.cpp maxItems must use clampChatCapacity");
}

TEST_CASE("mp ui #19 chat snapshot starts empty")
{
	ChatSnapshot<16> snap;
	CHECK(snap.count == 0);
	CHECK(snap.texts[15] == nullptr);
	CHECK(snap.playerIDs[15] == 0);
	snap.count = 99;
	CHECK(snap.usableCount() == 0); // a stub left the text pointers null
	char text[] = "hi";
	for (auto& t : snap.texts)
		t = text;
	CHECK(snap.usableCount() == 16);
	snap.texts[3] = nullptr;
	CHECK(snap.usableCount() == 3);
	snap.texts[3] = text;
	snap.count = -3;
	CHECK(snap.usableCount() == 0);
	const auto cpp = source("code/chatwindow.cpp");
	CHECK_MESSAGE(has(cpp, "ChatSnapshot<"), "ChatWindow::update must use a zero-initialised ChatSnapshot");
	CHECK_MESSAGE(!has(cpp, "long count = MAX_STORED_CHATS;"), "count must not start at MAX_STORED_CHATS");
}

TEST_CASE("mp ui #119 session count is zero without a session list")
{
	long one = 1;
	CHECK(usableSessionCount(nullptr, 5) == 0);
	CHECK(usableSessionCount(&one, 0) == 0);
	CHECK(usableSessionCount(&one, -2) == 0);
	CHECK(usableSessionCount(&one, 2) == 2);
	const auto cpp = source("code/mpconnectiontype.cpp");
	CHECK_MESSAGE(!has(cpp, "long sessionCount;"), "sessionCount must be initialised");
	CHECK_MESSAGE(has(cpp, "usableSessionCount("), "session lists must go through usableSessionCount");
}

TEST_CASE("mp ui #120 campaign FileName read is checked")
{
	char good[8] = "a.fit";
	char empty[8] = {};
	char unterminated[4] = {'a', 'b', 'c', 'd'};
	CHECK(fitStringUsable(0, std::string_view(good, sizeof(good))));
	CHECK_FALSE(fitStringUsable(1, std::string_view(good, sizeof(good))));
	CHECK_FALSE(fitStringUsable(0, std::string_view(empty, sizeof(empty))));
	CHECK_FALSE(fitStringUsable(0, std::string_view(unterminated, sizeof(unterminated))));
	const auto cpp = source("code/mploadmap.cpp");
	CHECK_MESSAGE(has(cpp, "fitStringUsable("), "mploadmap.cpp must check the FileName read");
}

TEST_CASE("mp ui #121 drop weight conversion rejects out-of-range values")
{
	long out = 7;
	CHECK_FALSE(dropWeightToLong(1e30f, out));
	CHECK_FALSE(dropWeightToLong(-1.f, out));
	CHECK_FALSE(dropWeightToLong(std::numeric_limits<float>::quiet_NaN(), out));
	CHECK_FALSE(dropWeightToLong(std::numeric_limits<float>::infinity(), out));
	CHECK(out == 7);
	CHECK(dropWeightToLong(250.f, out));
	CHECK(out == 250);
	const auto cpp = source("code/mpparameterscreen.cpp");
	CHECK_MESSAGE(has(cpp, "dropWeightToLong("), "DropWeightLimit must be range checked");
}

TEST_CASE("mp ui #124 insignia restore needs a whole-name match")
{
	CHECK(insigniaNamesEqual("wolf.tga", "wolf.tga"));
	CHECK(insigniaNamesEqual("Wolf.TGA", "wolf.tga"));
	CHECK_FALSE(insigniaNamesEqual("wolf.tga", "direwolf.tga"));
	CHECK_FALSE(insigniaNamesEqual("direwolf.tga", "wolf.tga"));
	CHECK_FALSE(insigniaNamesEqual("", "wolf.tga"));
	const auto cpp = source("code/mpprefs.cpp");
	CHECK_MESSAGE(!has(cpp, "strstr( leaf, prefs.insigniaFile )"), "substring insignia match");
}

TEST_CASE("mp ui #123 cancel restores the colors seen on entry")
{
	ColorSnapshot snap;
	snap.capture(2, 5);
	char base = 9, stripe = 9;
	snap.restore(base, stripe);
	CHECK(base == 2);
	CHECK(stripe == 5);
	const auto cpp = source("code/mpprefs.cpp");
	const auto cancel = cpp.find("void MPPrefs::cancelSettings()");
	REQUIRE(cancel != std::string::npos);
	const auto body = cpp.substr(cancel, cpp.find("void MPPrefs::initColors()", cancel) - cancel);
	CHECK_MESSAGE(has(body, "restore("), "cancelSettings must restore the color snapshot");
}

TEST_CASE("mp ui #122 truncated TGA header read is rejected")
{
	CHECK(tgaHeaderReadComplete(18, 18));
	CHECK_FALSE(tgaHeaderReadComplete(0, 18));
	CHECK_FALSE(tgaHeaderReadComplete(17, 18));
	CHECK_FALSE(tgaHeaderReadComplete(-1, 18));
	const auto cpp = source("code/mpprefs.cpp");
	CHECK_MESSAGE(has(cpp, "tgaHeaderReadComplete("), "aBmpListItem::setBmp must check the header read");
}

TEST_CASE("mp ui #125 stats screen never casts the insignia flag to a pointer")
{
	const auto cpp = source("code/mpstats.cpp");
	CHECK_MESSAGE(!has(cpp, "reinterpret_cast<TGAFileHeader*>(MPlayer->insigniaList"), "bool flag used as a pointer");
}

TEST_CASE("mp start #228 a network game loads the smoke mission it was asked for")
{
	const auto cpp = source("code/mechcmd2_cmdline.cpp");
	const auto net = cpp.find("mc2::net::active() && !SmokeMode::state().mission.empty()");
	REQUIRE_MESSAGE(net != std::string::npos, "network game must take the SmokeMode mission");
	CHECK(cpp.find("SmokeMode::state().mission.c_str()", net) < net + 600);
	CHECK(has(cpp, "strcpy(missionName, \"mc2_01\")")); // no smoke mission: still mc2_01
	const auto session = source("code/net/session.cpp");
	CHECK(has(session, "remote.mission != local.mission) return \"mission mismatch\"")); // different missions are refused
}

TEST_CASE("rewritten address validation preserves empty middle octets")
{
    for (const char* value : {"1.2.3.4", "0.0.0.0", "255.255.255.255", "10.0.0.001", "1..2.3"})
        CHECK(validAddress(value));
    for (const char* value : {"", "256.1.1.1", "1.1.1.256", "1.2.3.999", "1.2.3", "1234",
        "1.2.3.", "1.2.3.4.", "1...", ".1.2.3", "...1", "1.2.3.4.5"})
        CHECK_FALSE(validAddress(value));
}
TEST_CASE("session insertion is stable and compares ASCII text")
{
    CHECK_FALSE(insertSessionBefore("alpha", "ALPHA", true));
    CHECK_FALSE(insertSessionBefore("alpha", "ALPHA", false));
    CHECK(insertSessionBefore("2/8", "10/8", true));
    CHECK(insertSessionBefore("10/8", "2/8", false));
}
TEST_CASE("map stem keeps extension matching quirks")
{
    const char* input[] = {"mc2_01", "mc2_01.fit", "MC2_01.FIT", "mc2_01.Fit", "a.fit.fit", "a.fitted", "A.FIT.fit", ".fit"};
    const char* output[] = {"mc2_01", "mc2_01", "MC2_01", "mc2_01.Fit", "a", "a", "A.FIT", ""};
    for (int i = 0; i < 8; ++i) CHECK(mapStem(input[i]) == output[i]);
}
TEST_CASE("multiplayer directories include their trailing separator")
{
    CHECK(multiplayerFolder("transcripts", "/") == "data/multiplayer/transcripts/");
    CHECK(multiplayerFolder("insignia", "\\") == "data\\multiplayer\\insignia\\");
}
TEST_CASE("solo mission page drops multiplayer wording")
{
    const auto cpp = source("code/mploadmap.cpp");
    CHECK(has(cpp, "setDefsElementText( kMpMainHeaderKey, \"SOLO MISSION\" );"));
    CHECK(has(cpp, "setDefsElementVisible( kMpMaxPlayersKey, !bIsSingle );"));
    CHECK(has(cpp, "mc2::str::iequals( b, trim( title ) )"));
}
TEST_CASE("solo mission list closes its background seams and labels have no space before the colon")
{
    const auto cpp = source("code/mploadmap.cpp");
    CHECK(has(cpp, "static std::string colonLabel( std::string s )"));
    CHECK(has(cpp, "colonLabel( mc2msg::message<IDS_MP_LM_MAP_LIST_MAP_NAME>( title ) )"));
    CHECK(has(cpp, "colonLabel( mc2msg::message<IDS_MP_LM_MAP_LIST_TYPE>"));
    const char* lists[] = {
        "data/defs/ui/game/legacy_imgui/mcl_mp_loadmap_list0.fit",
        "data/defs/ui/packages/legacy_imgui/game/mcl_mp_loadmap_list0.fit",
        "data/defs/ui/packages/default/game/mcl_mp_loadmap_list0.fit",
    };
    for (const char* rel : lists)
    {
        const auto fit = source(rel);
        CHECK_FALSE(has(fit, "125,133,231,327"));
        CHECK(has(fit, "125,133,232,328"));
    }
    const char* pages[] = {
        "data/defs/ui/game/legacy_imgui/mcl_mp_loadmap.fit",
        "data/defs/ui/packages/legacy_imgui/game/mcl_mp_loadmap.fit",
        "data/defs/ui/packages/default/game/mcl_mp_loadmap.fit",
    };
    for (const char* rel : pages)
    {
        const auto fit = source(rel);
        CHECK_FALSE(has(fit, "125,461,232,11"));
        CHECK_FALSE(has(fit, "357,133,327,339"));
        CHECK(has(fit, "125,460,232,12"));
        CHECK(has(fit, "356,133,328,339"));
        CHECK_FALSE(has(fit, "MAP NAME : %s"));
        CHECK_FALSE(has(fit, "MISSION TYPE : %s"));
        CHECK(has(fit, "MAP NAME: %s"));
        CHECK(has(fit, "MISSION TYPE: %s"));
    }
}

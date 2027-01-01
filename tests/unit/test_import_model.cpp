#include "doctest.h"
#include "../../GuiRuntime/ImportModel.h"
#include "../../Platform/Process.hpp"
#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <fstream>
#include <iterator>

// Trigger: GuiRuntime/ImportModel.h and the Mods window's import page.
using namespace PlayerFrontEnd::importmodel;

TEST_CASE("import progress lines") {
    auto l = parseLine("42% the 43 missions");
    CHECK(l.percent == 42);
    CHECK(l.text == "the 43 missions");
    l = parseLine("DONE x");
    CHECK(l.done);
    CHECK(l.percent == 100);
    CHECK(parseLine("ERROR bad folder").error);
    CHECK(parseLine("hello").percent == -1);
    l = parseLine("7%");
    CHECK(l.percent == 7);
    CHECK(l.text.empty());
    CHECK(lastLine("a\nb\n") == "b");
}

TEST_CASE("import command keeps each folder as one argument") {
    using V = std::vector<std::string>;
    CHECK(command({"py", "-3"}, "f.py", "mw4", "D:/old", "G:/game", false) == V{"py", "-3", "f.py", "mw4", "--from", "D:/old", "--install", "G:/game"});
    CHECK(command({"py", "-3"}, "f.py", "mw4", "", "", true) == V{"py", "-3", "f.py", "mw4", "--find"});
    const auto spaced = command({"py"}, "f.py", "mc1", "D:/Old Games/Mech's \xC3\xA4", "G:/my game", false);
    CHECK(spaced[3] == "--from");
    CHECK(spaced[4] == "D:/Old Games/Mech's \xC3\xA4");
    CHECK(spaced[6] == "G:/my game");
}

TEST_CASE("import ModDeps toggle") {
    CHECK(depsToggled("a,b", "c", true) == "a,b,c");
    CHECK(depsToggled("a,c,b", "c", false) == "a,b");
    CHECK(depsToggled("a,c", "c", true) == "a,c");
    CHECK(depsToggled("tex;mw4_mechs", "mw4_mechs", false) == "tex");
    CHECK(depsToggled("tex;mw4_mechs", "mw4_mechs", true) == "tex,mw4_mechs");
}

namespace {
namespace fs = std::filesystem;
fs::path scratch(const char* name) {
    const auto dir = fs::temp_directory_path() / (std::string("mc2_import_test_") + name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "mods");
    return dir / "mods";
}
void put(const fs::path& p, const char* text = "x") {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}
}

TEST_CASE("import sweep removes only a marked work folder of its own key") {
    const auto mods = scratch("sweep");
    put(mods / "_converting_mw4" / "made-by-convert_game.txt");
    put(mods / "_converting_mw4" / "mw4_mechs" / "a.bin");
    put(mods / "_converting_mc1" / "other.txt");   // no mark: not ours
    put(mods / "mw4_mechs" / "mod.json");           // a finished mod
    CHECK(sweepWork(mods, "mw4") == Sweep::Gone);
    CHECK(!fs::exists(mods / "_converting_mw4"));
    CHECK(sweepWork(mods, "mc1") == Sweep::NotOurs);
    CHECK(fs::exists(mods / "_converting_mc1" / "other.txt"));
    CHECK(fs::exists(mods / "mw4_mechs" / "mod.json"));
    CHECK(sweepWork(mods, "mw5") == Sweep::Gone);   // nothing there
    std::error_code ec;
    fs::remove_all(mods.parent_path(), ec);
}

TEST_CASE("import sweep never follows a link") {
    const auto mods = scratch("link");
    put(mods.parent_path() / "precious" / "made-by-convert_game.txt");
    std::error_code ec;
    const auto link = mods / "_converting_mc1";
    fs::create_directory_symlink(mods.parent_path() / "precious", link, ec);
#ifdef _WIN32
    if (ec) {   // no symlink right: a junction needs none
        const std::string cmd = "cmd /c mklink /J \"" + link.string() + "\" \"" + (mods.parent_path() / "precious").string() + "\" >nul 2>&1";
        REQUIRE(std::system(cmd.c_str()) == 0);
    }
#else
    REQUIRE(!ec);
#endif
    REQUIRE(fs::exists(link));
    CHECK(sweepWork(mods, "mc1") == Sweep::NotOurs);
    CHECK(fs::exists(mods.parent_path() / "precious" / "made-by-convert_game.txt"));
    fs::remove(link, ec);
#ifdef _WIN32
    {   // a junction too, always: it needs no right and is what a player can make
        const auto junction = mods / "_converting_mw4";
        const std::string cmd = "cmd /c mklink /J \"" + junction.string() + "\" \"" + (mods.parent_path() / "precious").string() + "\" >nul 2>&1";
        REQUIRE(std::system(cmd.c_str()) == 0);
        CHECK(sweepWork(mods, "mw4") == Sweep::NotOurs);
        CHECK(fs::exists(mods.parent_path() / "precious" / "made-by-convert_game.txt"));
        fs::remove(junction, ec);
    }
#endif
    fs::remove_all(mods.parent_path(), ec);
}

#ifdef _WIN32
TEST_CASE("import sweep keeps the mark while a file is still held") {
    const auto mods = scratch("busy");
    put(mods / "_converting_mw4" / "made-by-convert_game.txt");
    put(mods / "_converting_mw4" / "a.bin");
    {
        std::ofstream held(mods / "_converting_mw4" / "z.bin", std::ios::binary);   // the dying importer's open file
        held << "x";
        CHECK(sweepWork(mods, "mw4") == Sweep::Busy);
        CHECK(fs::exists(mods / "_converting_mw4" / "made-by-convert_game.txt"));
        CHECK(sweepWork(mods, "mw4") == Sweep::Busy);   // the retry still sees it as ours
    }
    CHECK(sweepWork(mods, "mw4") == Sweep::Gone);
    std::error_code ec;
    fs::remove_all(mods.parent_path(), ec);
}
#endif

TEST_CASE("the packaged Python is chosen when present, else the fallback") {
    using V = std::vector<std::string>;
    const auto root = scratch("python").parent_path();
    CHECK(mc2::platform::PythonWords(root, {"py", "-3"}) == V{"py", "-3"});
    put(root / "modkit" / "python" / "python.exe");
    CHECK(mc2::platform::PythonWords(root, {"py", "-3"}) == V{(root / "modkit" / "python" / "python.exe").string()});
    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST_CASE("import: a folder chosen again is checked again; a partial run keeps its result") {
    std::string folder = "D:/old", checked = "D:/old";   // the check failed for this path earlier
    CHECK_FALSE(checkDue(folder, checked));
    chooseFolder(folder, checked, "D:/old");   // the player repaired it and chose it again
    CHECK(checkDue(folder, checked));
    CHECK_FALSE(checkDue("", ""));
    const auto partial = finishText(Game{"bt2018", "", "", "mechs", true}, 0, "3 of 5 'Mechs imported; not made: atlas, vulcan");
    CHECK(partial.find("not made: atlas, vulcan") != std::string::npos);
    CHECK(partial.find("Took 1 minutes") != std::string::npos);
    CHECK(partial.find("New Campaign") == std::string::npos);
    CHECK(finishText(Game{"mc1", "", "", "campaign", true}, 20, "the 43 missions").find("New Campaign") != std::string::npos);
}

namespace {
// The pinned tools commit's modkit/tools/games.json, its fields we read.
const char* const kitTable = R"json([
  {"key": "mc1", "title": "MechCommander Gold (both campaigns)", "script": "convert_game.py", "brings": "campaign", "converter": "mc1", "shown": true, "files": ["MISSION.FST"], "needs_gb": 8, "minutes": "20 to 60", "mods": ["mc1_campaign"]},
  {"key": "mw4", "title": "MechWarrior 4: Mercenaries", "script": "convert_game.py", "brings": "campaign", "converter": "mw4", "shown": true, "files": ["RESOURCE/core.mw4"], "needs_gb": 12, "minutes": "20 to 60", "mods": ["mw4_mechs", "mw4_objects", "mw4_vehicles", "mw4_campaign"]},
  {"key": "bt2018", "title": "BattleTech (2018)", "script": "import_mechs.py", "brings": "mechs", "flag": "--bt", "kind": "bt", "shown": true, "files": ["BattleTech_Data"], "needs_gb": 10, "minutes": "", "mods": ["bt2018_mechs"]},
  {"key": "mw5", "title": "MechWarrior 5: Mercenaries", "script": "import_mechs.py", "brings": "mechs", "flag": "--mw5", "kind": "mw5", "shown": true, "files": ["MW5Mercs/Content/Paks"], "needs_gb": 10, "minutes": "", "mods": ["mw5_mechs"]}
])json";
fs::path tableFile(const char* name, const std::string& text) {
    const auto file = scratch(name).parent_path() / "games.json";
    put(file, text.c_str());
    return file;
}
bool noRows() { return damaged() && games().empty(); }   // a damaged table publishes nothing, so no discovery starts
}

TEST_CASE("import: the kit's games table gives the rows the window had built in") {
    CHECK(games().empty());   // before any load
    CHECK_FALSE(damaged());
    loadGames(tableFile("kit", kitTable));
    CHECK_FALSE(damaged());
    const char* const keys[] = {"mc1", "mw4", "bt2018", "mw5"};
    const char* const brings[] = {"campaign", "campaign", "mechs", "mechs"};
    REQUIRE(games().size() == std::size(keys));
    for (size_t i = 0; i < std::size(keys); ++i) {
        const auto& got = games()[i];
        CHECK(got.key == keys[i]);
        CHECK(got.brings == brings[i]);
        CHECK(got.shown);
        const char* const titles[] = {"MechCommander Gold (both campaigns)", "MechWarrior 4: Mercenaries", "BattleTech (2018)", "MechWarrior 5: Mercenaries"};
        const char* const mods[] = {"mc1_campaign", "mw4_mechs,mw4_objects,mw4_vehicles,mw4_campaign", "bt2018_mechs", "mw5_mechs"};
        CHECK(got.title == titles[i]);
        CHECK(got.mods == mods[i]);
    }
    using V = std::vector<std::string>;
    for (const std::string key : keys) {
        CHECK(command({"py"}, "f.py", key, "D:/a", "G:/b", false) == V{"py", "f.py", key, "--from", "D:/a", "--install", "G:/b"});
        CHECK(command({"py"}, "f.py", key, "", "", true) == V{"py", "f.py", key, "--find"});
    }
}

TEST_CASE("import: one more row in the table is enough; a damaged table gives no rows") {
    const auto kit = nlohmann::json::parse(kitTable);
    const auto load = [&](const char* name, const nlohmann::json& table) { loadGames(tableFile(name, table.dump())); };
    auto fifth = kit[0];
    fifth["key"] = "x1";
    fifth["title"] = "Another Game";
    fifth["mods"] = {"x1_a", "x1_b"};
    auto five = kit;
    five.insert(five.begin(), fifth);
    load("five", five);
    CHECK_FALSE(damaged());
    REQUIRE(games().size() == 5);
    const auto& row = games().front();
    CHECK(row.title == "Another Game");
    CHECK(row.mods == "x1_a,x1_b");
    CHECK(finishText(row, 5, "").find("New Campaign") != std::string::npos);
    CHECK(finishText(Game{"x2", "", "", "mechs", true}, 5, "").find("New Campaign") == std::string::npos);

    loadGames(scratch("none") / "missing.json");
    CHECK(noRows());
    loadGames(tableFile("text", "not json"));
    CHECK(noRows());
    load("empty", nlohmann::json::array());
    CHECK(noRows());
    for (const size_t at : {0, 2}) {   // a campaign row and a mechs row: each has its own extra fields
        for (const auto& field : kit[at].items()) {
            auto table = kit;
            table[at].erase(field.key());
            load("missing", table);
            CHECK_MESSAGE(noRows(), "missing ", field.key());
            table = kit;
            table[at][field.key()] = field.value().is_string() ? nlohmann::json(1) : nlohmann::json("x");   // wrong type
            load("mistyped", table);
            CHECK_MESSAGE(noRows(), "mistyped ", field.key());
        }
    }
    for (const auto& [field, value] : {std::pair<const char*, nlohmann::json>{"key", ""}, {"key", "a/b"}, {"key", "--find"}, {"key", "MC1"}, {"key", std::string("mw4\0x", 5)},
                                       {"key", "mc1"}, {"brings", "both"}, {"shown", "no"}}) {   // a key names a log and a work folder; mc1 twice
        auto table = kit;
        table[1][field] = value;
        load("bad", table);
        CHECK_MESSAGE(noRows(), field, " ", value.dump());
    }
    loadGames(tableFile("bom", std::string("\xEF\xBB\xBF") + kitTable));   // the scripts read a byte order mark, so does the window
    CHECK_FALSE(damaged());
    CHECK(games().size() == 4);
}

#include "doctest.h"
#include "../../GuiRuntime/ImportModel.h"
#include "../../Platform/Process.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>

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
    const auto partial = finishText("bt2018", 0, "3 of 5 'Mechs imported; not made: atlas, vulcan");
    CHECK(partial.find("not made: atlas, vulcan") != std::string::npos);
    CHECK(partial.find("Took 1 minutes") != std::string::npos);
    CHECK(partial.find("New Campaign") == std::string::npos);
    CHECK(finishText("mc1", 20, "the 43 missions").find("New Campaign") != std::string::npos);
}

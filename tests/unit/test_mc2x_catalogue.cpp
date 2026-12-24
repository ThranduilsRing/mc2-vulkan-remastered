#include "doctest.h"
#include "../../mclib/mc2x_catalogue.h"
#include <filesystem>
#include <fstream>

// Trigger: mclib/mc2x_catalogue.h, data/defs/ui/mc2x_catalogue.json (tools/mc2x_import/mc2x_catalogue.py writes it).
namespace {
const char* kSample = R"({
 "schema": "mc2x-catalogue/1", "source": "https://mc2x.net/Gaming/Single-Missions/", "fetched": "2026-12-17",
 "requires": "mc2x-compat",
 "missions": [
  {"title": "1 Hour 2 Fame", "stem": "1 Hour 2 Fame", "mod_id": "1_Hour_2_Fame",
   "download": "http://www.wolfman-x.net/missions/1%20Hour%202%20Fame.exe",
   "readme": "http://www.wolfman-x.net/infos/1%20Hour%202%20Fame_readme.txt",
   "screenshot": "http://www.wolfman-x.net/screenshots/1h2fame_screenshot.jpg", "status": "adapted"},
  {"title": "Amber", "stem": "Amber", "mod_id": "Amber", "download": "http://www.wolfman-x.net/missions/Amber.exe",
   "readme": "file:///C:/Windows/system32/calc.exe", "screenshot": "", "status": "adapted"},
  {"title": "Elsewhere", "stem": "Elsewhere", "mod_id": "Elsewhere", "download": "http://example.com/Elsewhere.exe", "status": "adapted"},
  {"title": "", "mod_id": "NoTitle", "download": "http://www.wolfman-x.net/missions/NoTitle.exe"}
 ]})";
}

TEST_CASE("mc2x catalogue/rows keep their links and match installed mods case-insensitively") {
    using namespace mc2::mc2x_catalogue;
    const auto cat = parse(kSample, {"amber", "stock-extra"});
    REQUIRE(cat.error.empty());
    CHECK(cat.fetched == "2026-12-17");
    CHECK(cat.base == "mc2x-compat");
    REQUIRE(cat.missions.size() == 2);   // the foreign-host and the untitled rows are dropped
    CHECK(cat.missions[0].title == "1 Hour 2 Fame");
    CHECK(cat.missions[0].modId == "1_Hour_2_Fame");
    CHECK_FALSE(cat.missions[0].installed);
    CHECK(cat.missions[0].readme == "http://www.wolfman-x.net/infos/1%20Hour%202%20Fame_readme.txt");
    CHECK(cat.missions[1].installed);
    CHECK(cat.missions[1].readme.empty());   // a non-site link is never handed to the shell
    CHECK(cat.installedCount() == 1);
}

TEST_CASE("mc2x catalogue/unreadable or foreign json gives an error and no rows") {
    using namespace mc2::mc2x_catalogue;
    for (const char* text : {"", "not json", "{\"schema\":\"other/1\",\"missions\":[]}", "{\"schema\":\"mc2x-catalogue/1\"}"}) {
        const auto cat = parse(text, {});
        CHECK_FALSE(cat.error.empty());
        CHECK(cat.missions.empty());
    }
}

TEST_CASE("mc2x catalogue/only wolfman-x.net and mc2x.net links are openable") {
    using mc2::mc2x_catalogue::safeLink;
    CHECK(safeLink("http://www.wolfman-x.net/missions/Amber.exe"));
    CHECK(safeLink("https://mc2x.net/Gaming/Single-Missions/"));
    CHECK_FALSE(safeLink("https://mc2x.net.evil.example/x"));
    CHECK_FALSE(safeLink("http://www.wolfman-x.net/"));          // the bare site root is not a row link
    CHECK_FALSE(safeLink("http://www.wolfman-x.net/a b.exe"));
    CHECK_FALSE(safeLink("javascript:alert(1)"));
}

TEST_CASE("mc2x catalogue/installed ids come from the mods folder names, lower-cased") {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "mc2_mc2x_catalogue_fixture" / "mods";
    fs::remove_all(root.parent_path());
    fs::create_directories(root / "Amber" / "data");
    fs::create_directories(root / "1_Hour_2_Fame");
    std::ofstream(root / "loose.txt") << "not a mod";
    const auto ids = mc2::mc2x_catalogue::installedMods(root);
    CHECK(ids == std::set<std::string>{"1_hour_2_fame", "amber"});
    fs::remove_all(root.parent_path());
}

TEST_CASE("mc2x catalogue/browser row key carries only a vetted download page") {
    using namespace mc2::mc2x_catalogue;
    Entry e{"Amber", "Amber", "https://mc2x.net/missions/Amber.exe", "", "", "adapted"};
    CHECK(rowLink(rowKey(e)) == kListPage);   // the page, never the .exe
    CHECK(rowText(e) == "Amber [adapted, not installed, opens the web page]");
    CHECK(rowLink("catalogue:file:///c:/evil.exe").empty());
    CHECK(rowLink("Amber [Amber]").empty());
    CHECK(rowLink("mod::mission:amber").empty());
}

TEST_CASE("mc2x catalogue/every shipped row opens the https mc2x.net page, none an .exe") {
    using namespace mc2::mc2x_catalogue;
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / "data/defs/ui/mc2x_catalogue.json", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto cat = parse(text, {});
    REQUIRE(cat.error.empty());
    CHECK(cat.missions.size() == 61);
    for (const auto& e : cat.missions) {
        const auto link = rowLink(rowKey(e));
        CHECK(link.rfind("https://mc2x.net/", 0) == 0);
        CHECK(link.find(".exe") == std::string::npos);
    }
}

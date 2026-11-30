#include "../../tests/unit/doctest.h"
#include "../LauncherMissions.h"
#include <fstream>
#include <map>

// Trigger paths: editor/LauncherMissions.h and editor/newsinglemission.cpp.
TEST_CASE("launcher/campaign missions are listed and copied from the VFS file list, packed ones included")
{
    const auto root = std::filesystem::current_path() / "launcher-test-install";
    REQUIRE(!std::filesystem::exists(root));
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code error; std::filesystem::remove_all(path, error); }
    } cleanup{root};
    // Stands in for data/missions/ as the VFS serves it (no loose file exists on disk).
    std::map<std::string, std::string> vfs{{"mc2_01.pak", ".pak"}, {"mc2_01.fit", ".fit"}, {"mc2_01.abl", ".abl"},
        {"mc2_02.pak", "incomplete"}, {"mc2_m01.pak", "multiplayer"}, {"mc2_m01.fit", "multiplayer"}};
    const auto files = [&vfs] { std::vector<std::string> out; for (const auto& [leaf, bytes] : vfs) out.push_back(leaf); return out; };
    const editor::launcher::MissionReader read = [&vfs](const std::string& leaf) -> std::optional<std::string> {
        const auto it = vfs.find(leaf);
        return it == vfs.end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    const auto readDisk = [](const auto& path) {
        std::ifstream input(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    CHECK(editor::launcher::campaignMissions({}).empty());
    CHECK(editor::launcher::campaignMissions(files()) == std::vector<std::string>{"mc2_01"});
    vfs["mc2_03.pak"] = "later map";
    vfs["mc2_03.fit"] = "later metadata";
    CHECK(editor::launcher::campaignMissions(files()) == std::vector<std::string>{"mc2_01", "mc2_03"});
    std::error_code error;
    const auto first = editor::launcher::copyCampaign(root, "mc2_01", files(), read, error);
    REQUIRE_FALSE(error);
    REQUIRE(std::filesystem::exists(first));
    CHECK(readDisk(first) == ".pak");
    CHECK(readDisk(first.parent_path() / "mc2_01.fit") == ".fit");
    CHECK(readDisk(first.parent_path() / "mc2_01.abl") == ".abl");
    { std::ofstream(first, std::ios::binary) << "owner edits"; }
    const auto second = editor::launcher::copyCampaign(root, "mc2_01", files(), read, error);
    REQUIRE_FALSE(error);
    CHECK(first != second);
    CHECK(readDisk(first) == "owner edits");
    CHECK(readDisk(second) == ".pak");
    vfs.erase("mc2_01.abl");
    CHECK_FALSE(editor::launcher::copyCampaign(root, "mc2_01", files(), read, error).empty());
    CHECK_FALSE(error);
    CHECK(editor::launcher::copyCampaign(root, "../mc2_01", files(), read, error).empty());
    CHECK(error);
    error.clear();
    CHECK(editor::launcher::copyCampaign(root, "mc2_02", files(), read, error).empty());
    CHECK(error);
}

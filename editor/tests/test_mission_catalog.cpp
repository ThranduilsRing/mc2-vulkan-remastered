#include "../../tests/unit/doctest.h"
#include "../../mclib/mission_catalog.h"
#include <chrono>
#include <fstream>
#include <map>

using namespace mc2::missions;
namespace fs = std::filesystem;

namespace {
// The install as the game sees it: packs and loose files behind one index.
struct FakeInstall : Source {
    std::map<std::string, std::string> files;   // key -> text
    std::set<std::string> packedKeys, looseKeys;
    std::vector<std::string> list(std::string_view dir, std::string_view ext) const override {
        std::vector<std::string> out;
        const std::string prefix = std::string(dir) + "/";
        for (const auto& [key, text] : files)
            if (key.starts_with(prefix) && key.ends_with(ext)) out.push_back(key.substr(prefix.size()));
        return out;
    }
    std::optional<std::string> read(std::string_view key, size_t maxBytes = 0) const override {
        const auto it = files.find(std::string(key));
        if (it == files.end()) return std::nullopt;
        return maxBytes ? it->second.substr(0, maxBytes) : it->second;
    }
    bool packed(std::string_view key) const override { return packedKeys.count(std::string(key)) != 0; }
    bool loose(std::string_view key) const override { return looseKeys.count(std::string(key)) != 0; }
};

std::string missionFit(const std::string& name, bool resourceName = false) {
    return "FITini\n[Cameras]\nf ProjectionAngle = 26.5\n[Terrain]\nl X = 1\n[MissionSettings]\n" +
        std::string(resourceName ? "b MissionNameUseResourceString = TRUE\nul MissionNameResourceStringID = 57001\n"
                                 : "st MissionName = \"" + name + "\"\nb MissionNameUseResourceString = FALSE\n") + "[Script]\n";
}
std::string campaignFit(const std::string& title, std::initializer_list<const char*> missions, bool resourceName = false) {
    std::string text = "FITini\n[Campaign]\n";
    text += resourceName ? "b NameUseResourceString = TRUE\nl NameID = 57000\n" : "st CampaignName = \"" + title + "\"\n";
    text += "l GroupCount = " + std::to_string(missions.size()) + "\n";
    int g = 0;
    for (const char* m : missions) {
        text += "[Group" + std::to_string(g) + "]\nl MissionCount = 1\n[Group" + std::to_string(g) + "Mission0]\nst FileName = \"" + m + "\"\n";
        ++g;
    }
    return text;
}
void add(FakeInstall& i, const std::string& stem, const std::string& fit, bool packed) {
    i.files["data/missions/" + stem + ".fit"] = fit;
    i.files["data/missions/" + stem + ".pak"] = "PAK";
    if (packed) i.packedKeys.insert("data/missions/" + stem + ".fit");
}
void write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}
const Group* find(const std::vector<Group>& groups, const std::string& name) {
    for (const auto& g : groups) if (g.name == name) return &g;
    return nullptr;
}
}  // namespace

TEST_CASE("missions/the catalogue finds missions and campaigns by content and groups them") {
    const fs::path root = fs::temp_directory_path() / ("mc2_mission_catalog_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    FakeInstall install;
    add(install, "mc2_01", "[Terrain]\n[MissionSettings]\nst MissionName = raw\nb MissionNameUseResourceString = 1\nul MissionNameResourceStringID = 57001\n", true);
    add(install, "mc2_02", missionFit("Second Light"), true);
    add(install, "tut_01", missionFit("First Steps"), true);
    add(install, "zz_found_loose", missionFit("Lost In The Folder"), false);   // a name the game never heard of
    add(install, "subdir/deep", missionFit("Deep One"), false);
    install.files["data/missions/readme.fit"] = "FITini\n[Notes]\nst Text = \"not a mission\"\n";   // has no [Terrain]
    install.files["data/missions/readme.pak"] = "PAK";
    install.files["data/missions/warriors_only.fit"] = missionFit("No Pak Beside It");              // no .pak: not a mission
    install.files["data/campaign/campaign.fit"] = campaignFit("", {"mc2_01", "Mc2_02", "gone_01"}, true);
    install.packedKeys.insert("data/campaign/campaign.fit");
    install.files["data/campaign/tutorial.fit"] = campaignFit("Tutorial", {"tut_01"});
    install.packedKeys.insert("data/campaign/tutorial.fit");
    install.files["data/campaign/stock_campaign.fit"] = campaignFit("alias", {"mc2_01"});          // the vfs alias is skipped
    install.files["data/campaign/mc2career.fit"] = campaignFit("Career", {"mc2_01"});              // so is the career's home campaign
    install.files["data/campaign/notes.fit"] = "FITini\n[Campaign]\nst CampaignName = \"No GroupCount\"\n";
    install.looseKeys.insert("data/missions/mc2_02.fit");                                            // an edited copy of a packed mission

    DirSource mod(root / "mods" / "cool-mod");
    write(root / "mods/cool-mod/data/campaign/odd name.fit", campaignFit("Cool Campaign", {"cm1"}));
    write(root / "mods/cool-mod/data/missions/cm1.fit", missionFit("Cool One"));
    REQUIRE(mod.read("data/missions/../missions/cm1.fit").has_value());
    CHECK(mod.read("data/missions/../missions/cm1.fit") == mod.read("data/missions/cm1.fit"));
    write(root / "mods/cool-mod/data/missions/cm1.pak", "PAK");
    write(root / "mods/cool-mod/data/missions/mc2_01.fit", missionFit("Override"));
    write(root / "mods/cool-mod/data/missions/spare.fit", missionFit("Spare"));
    write(root / "mods/cool-mod/data/missions/spare.pak", "PAK");
    DirSource addon(root / "mods" / "just-art");
    write(root / "mods/just-art/data/tgl/x.tga", "not a mission");

    const NameResolver names = [](unsigned long id) { return id == 57000 ? std::string("Carver V") : id == 57001 ? std::string("Mission One") : std::string(); };
    const auto groups = catalogue({{"", &install}, {"cool-mod", &mod}, {"just-art", &addon}}, names);

    const Group* stock = find(groups, "[Stock] Carver V");
    REQUIRE(stock);
    REQUIRE(stock->missions.size() == 2);   // gone_01 names a mission nobody has
    CHECK(stock->missions[0].title == "Mission One");
    CHECK(stock->missions[0].shipped);
    CHECK_FALSE(stock->missions[0].overridden);
    CHECK(stock->missions[1].title == "Second Light");
    CHECK(stock->missions[1].overridden);   // packed + a loose copy: Revert to shipped applies
    install.packedKeys.insert("data/missions/mc2_01.pak");
    install.looseKeys.insert("data/missions/mc2_01.pak");
    CHECK(makeMission({"", &install}, "mc2_01").overridden);
    const Group* training = find(groups, "[Stock] Training/other");
    REQUIRE(training);
    CHECK(training->missions.size() == 1);
    const Group* other = find(groups, "[Install] Other missions");
    REQUIRE(other);
    std::set<std::string> otherNames;
    for (const auto& m : other->missions) otherNames.insert(m.name);
    CHECK(otherNames == std::set<std::string>{"subdir/deep", "zz_found_loose", "spare", "mc2_01"});
    const Group* modGroup = find(groups, "[Mod] Cool Campaign");
    REQUIRE(modGroup);
    REQUIRE(modGroup->missions.size() == 1);
    CHECK(modGroup->missions[0].modId == "cool-mod");
    CHECK(modGroup->missions[0].title == "Cool One");
    for (const auto& g : groups) for (const auto& m : g.missions) { CHECK(m.name != "readme"); CHECK(m.name != "warriors_only"); }
    CHECK(groups.front().name == "[Stock] Carver V");   // stock first, then training, mods, other
    CHECK(groups.back().name == "[Install] Other missions");

    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST_CASE("missions/a save never lands in a pack: install missions override under data/missions, mod missions stay in the mod") {
    Mission stock;
    stock.name = "mc2_01";
    Mission mod;
    mod.name = "cm1";
    mod.modId = "cool-mod";
    const fs::path install = "C:/game";
    CHECK(overridePath(install, stock, ".pak") == install / "data" / "missions" / "mc2_01.pak");
    CHECK(overridePath(install, stock, ".fit") == install / "data" / "missions" / "mc2_01.fit");
    CHECK(overridePath(install, mod, ".pak") == install / "mods" / "cool-mod" / "data" / "missions" / "cm1.pak");
}

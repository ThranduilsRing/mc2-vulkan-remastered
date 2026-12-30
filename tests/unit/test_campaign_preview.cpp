#include "doctest.h"
#include "../../code/campaign_preview.h"
#include "../../code/encyclopedia_lists.h"

namespace {
namespace fs = std::filesystem;
void put(const fs::path& path, const std::string& text = "x") {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}
void campaign(const fs::path& mod, const std::string& mission, const std::string& deps = "") {
    put(mod / "mod.json", deps.empty() ? "{}" : "{\"dependencies\":[\"" + deps + "\"]}");
    put(mod / "data/campaign/campaign.fit", "[Campaign]\nst CampaignName = \"C\"\n[Group0Mission0]\nst FileName = \"" + mission + "\"\n");
}
}

// Trigger: code/campaign_preview.h, code/missionbriefingscreen.cpp getMissionTGA, code/logisticsdialog.cpp campaign rows.
TEST_CASE("campaign preview/every mod campaign row resolves a preview source that exists") {
    const fs::path root = fs::temp_directory_path() / "mc2_campaign_preview_fixture" / "mods";
    fs::remove_all(root.parent_path());
    campaign(root / "pak", "m1");
    put(root / "pak/data/missions/m1.pak");
    put(root / "pak/data/missions/m1.fit", "[MissionSettings]\nst MissionName = \"One\"\n");
    campaign(root / "map", "m2");
    put(root / "map/data/art/missionmaps/m2.png");
    campaign(root / "gen", "m3");  // no authored art: the colour map the mission fit names
    put(root / "gen/data/missions/m3.pak");
    put(root / "gen/data/missions/m3.fit", "[ColorMap]\ns ColorMapName = \"m3.burnin\"\n");
    put(root / "gen/data/textures/m3.burnin.jpg");
    campaign(root / "dep", "m4", "base");  // mission and art come from the dependency
    put(root / "base/mod.json", "{}");
    put(root / "base/data/missions/m4.fit", "[MissionSettings]\n");
    put(root / "base/data/textures/m4.tga");

    for (const char* key : {"pak::campaign", "map::campaign", "gen::campaign", "dep::campaign"}) {
        const auto p = mc2::campaign_preview::plan(root, key);
        REQUIRE(p);
        CHECK(p->hasSource());
        for (const auto& source : {p->png, p->pak, p->colormap}) CHECK((source.empty() || fs::exists(source)));
    }
    CHECK(mc2::campaign_preview::plan(root, "pak::campaign")->missionFit.filename() == "m1.fit");
    CHECK(mc2::campaign_preview::plan(root, "map::campaign")->png.filename() == "m2.png");
    CHECK(mc2::campaign_preview::plan(root, "gen::campaign")->colormap.filename() == "m3.burnin.jpg");
    CHECK(mc2::campaign_preview::plan(root, "dep::campaign")->colormap.filename() == "m4.tga");
    CHECK_FALSE(mc2::campaign_preview::plan(root, "campaign"));
    CHECK_FALSE(mc2::campaign_preview::plan(root, "nomod::campaign"));
    put(root / "dep/data/missions/m4.fit", "[ColorMap]\nst ColorMapName = \"unique_terrain\"\n");
    put(root / "dep/data/textures/unique_terrain.tga");
    put(root / "base/data/art/missionmaps/m4.png");
    const auto own = mc2::campaign_preview::missionPlan(root, "dep", "m4");
    CHECK(own.png.empty());
    CHECK(own.colormap.filename() == "unique_terrain.tga");
    campaign(root / "map", "m2", "base");
    put(root / "base/data/missions/m2.fit", "[MissionSettings]\n");
    CHECK(mc2::campaign_preview::missionPlan(root, "map", "m2").missionFit == root / "base/data/missions/m2.fit");
    fs::remove_all(root.parent_path());
}

TEST_CASE("encyclopedia/a vehicle's purchase variant is not also listed as a helicopter") {
    CHECK(isListedHelicopter(5, true, true));
    CHECK_FALSE(isListedHelicopter(5, true, false)); // imported mech without Prime
    CHECK_FALSE(isListedHelicopter(32768 + 3, true, true)); // addVehicle's variant id range
    CHECK_FALSE(isListedHelicopter(5, false, true)); // player configuration
}

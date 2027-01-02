#include "doctest.h"
#include "../../GuiRuntime/PlayerFrontEnd.h"
#include "../../GuiRuntime/PlayerSettings.h"
#include "../../GuiRuntime/ModsModel.h"
#include "../../mclib/campaign_mod_catalogue.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <vector>

namespace {
namespace fs = std::filesystem;
void put(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}
void campaignMod(const fs::path& root, const std::string& id, const std::string& title, const std::string& type = "campaign") {
    put(root / id / "mod.json", "{\"id\":\"" + id + "\",\"type\":\"" + type + "\"}");
    put(root / id / "data" / "campaign" / "campaign.fit", "[Campaign]\nst CampaignName = \"" + title + "\"\n[Group0Mission0]\n");
}
}

// Trigger: GuiRuntime/PlayerSettings.h, GuiRuntime/PlayerFrontEnd.h, code/logisticsdialog.cpp campaign list, code/mainmenu_campaign.cpp layer switch.
TEST_CASE("campaign menu/lists stock and every installed mod campaign, standalone rows untagged") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_campaign_menu_fixture" / "mods";
    fs::remove_all(root.parent_path());
    campaignMod(root, "alpha", "Alpha Campaign");
    campaignMod(root, "beta", "Beta Campaign");
    campaignMod(root, "tools", "Not a campaign", "assets");
    put(root / "wrongid" / "mod.json", "{\"id\":\"other\",\"type\":\"campaign\"}");
    fs::create_directories(root / "wrongid" / "data" / "campaign");
    put(root / ".campaign-auto.json", "{}");

    const auto mods = scanModCampaigns(root);
    SUBCASE("stock mounted: both mods are offered, nothing else, as plain rows") {
        const auto entries = modCampaignEntries(mods, "");
        REQUIRE(entries.size() == 2);
        CHECK(entries[0].key == "alpha::campaign");
        CHECK(entries[0].text == "Alpha Campaign");
        CHECK(entries[0].group.empty());
        CHECK(entries[1].key == "beta::campaign");
        CHECK(entries[1].text == "Beta Campaign");
    }
    SUBCASE("a mounted mod's own campaigns are not repeated") {
        const auto entries = modCampaignEntries(mods, "alpha");
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].key == "beta::campaign");
    }
    SUBCASE("import sources are hidden") {
        const auto entries = modCampaignEntries(mods, "", [](std::string_view id) { return id == "beta"; });
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].key == "alpha::campaign");
    }
    SUBCASE("keys round trip and stock with no mod layer is the empty-mod key") {
        std::string mod, fit;
        REQUIRE(splitCampaignKey("alpha::campaign", mod, fit));
        CHECK((mod == "alpha" && fit == "campaign"));
        REQUIRE(splitCampaignKey(std::string(kStockNoModKey), mod, fit));
        CHECK((mod.empty() && fit == "campaign"));
        CHECK_FALSE(splitCampaignKey("campaign", mod, fit));
        CHECK(isCrossModKey("beta::campaign"));
        CHECK_FALSE(isCrossModKey("campaign"));
    }
    fs::remove_all(root.parent_path());
}

TEST_CASE("campaign menu/a campaign whose declared pack folder is gone names it (1737)") {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "mc2_1737_needs";
    fs::remove_all(root);
    fs::create_directories(root / "camp");
    fs::create_directories(root / "mw4_mechs" / "data");
    std::ofstream(root / "mw4_mechs" / "data" / "a.txt") << "x";
    std::ofstream(root / "camp" / "mod.json") << R"({"dependencies":["mw4_mechs","mw4_objects"]})";
    CHECK(mc2::mods::missingNeed(root, "camp") == "mw4_objects");
    fs::create_directories(root / "mw4_objects" / "data");
    CHECK(mc2::mods::missingNeed(root, "camp") == "mw4_objects");   // a bare data/ folder with no file is not content
    std::ofstream(root / "mw4_objects" / "data" / "b.txt") << "x";
    CHECK(mc2::mods::missingNeed(root, "camp").empty());
    CHECK(mc2::mods::missingNeed(root, "").empty());
    // A release marker counts only while the archive it names is on disk, whatever data/ holds.
    std::ofstream(root / "mw4_objects" / ".release-packs") << "mod.mc2pak\npaks/shared-1.mc2pak\n";
    CHECK(mc2::mods::missingNeed(root, "camp") == "mw4_objects");
    std::ofstream(root / "mw4_objects" / "Mod.MC2PAK") << "x";
    const auto paks = root / "paks";
    CHECK(mc2::mods::missingNeed(root, "camp", paks) == "mw4_objects");   // the shared archive it names is still gone
    fs::create_directories(paks);
    std::ofstream(paks / "shared-1.mc2pak") << "x";
    CHECK(mc2::mods::missingNeed(root, "camp", paks).empty());
    std::ofstream(root / "mw4_objects" / ".release-packs") << "mod.mc2pak\npaks/shared-1.mc2pak\npaks/sound.mc2pak\n";
    CHECK(mc2::mods::missingNeed(root, "camp", paks) == "mw4_objects");   // its declared sound archive is gone
    std::ofstream(paks / "sound.mc2pak") << "x";
    CHECK(mc2::mods::missingNeed(root, "camp", paks).empty());
    fs::remove_all(root);
}

TEST_CASE("campaign menu/Game List rows: untagged stock, tagged Keid-V, collapsible MechCommander Omnitech and MC2X") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_campaign_group_fixture";
    fs::remove_all(root);
    campaignMod(root, "keid-v", "Old FIT title");
    put(root / "keid-v/mod.json", R"({"id":"keid-v","name":"Keid V","description":"Keid V - Young Clan Rebellion campaign for MechCommander 2. By: SirRunOn"})");
    campaignMod(root, "other-mod", "Other Campaign");
    campaignMod(root, "MC2X-DEE", "Dead End");
    put(root / "MC2X-DEE/mod.json", R"json({"id":"MC2X-DEE","name":"Dead End (MC2X DEE)","author":"Wolfman"})json");
    put(root / "MC2X-DEE/data/campaign/tutorial.fit", "[Campaign]\nst CampaignName = \"Metropolitan\"\n");
    campaignMod(root, "exodus-original", "");
    put(root / "exodus-original/data/campaign/tutorial.fit", "[Campaign]\n");
    put(root / "exodus-original/data/campaign/exodus.fit", "[Campaign]\nst CampaignName = \"Exodus\"\n");
    campaignMod(root, "exodus-mco", "Exodus");
    put(root / "exodus-mco/mod.json", R"({"id":"exodus-mco","name":"Exodus / MechWarrior2Mercs","dependencies":["mco-compat"]})");
    campaignMod(root, "magic-expansion", "");
    put(root / "magic-expansion/data/campaign/tutorial.fit", "[Campaign]\n");
    put(root / "magic-expansion/mod.json", R"({"id":"magic-expansion","name":"Magic Expansion","dependencies":["mco-compat"]})");
    campaignMod(root, "clan-wars", "Clan Wars");
    put(root / "clan-wars/mod.json", R"({"id":"clan-wars","name":"Clan Wars","author":"nicosuave","dependencies":["mco-compat"]})");
    campaignMod(root, "laskos", "Lasko\\'s Legion");
    put(root / "laskos/mod.json", R"json({"id":"laskos","name":"Lasko's Legion","author":"Mechlab","dependencies":["mco-compat"]})json");
    SUBCASE("the owner's installed manifest: no tag, generic credits, the stock campaign/tutorial layout") {
        put(root / "exodus-original/mod.json", R"json({"id":"exodus-original","name":"Exodus","author":"Original campaign authors (see the supplied campaign credits)","dependencies":["mco-compat"]})json");
    }
    SUBCASE("an older imported manifest: tag Magic, no group") {
        put(root / "exodus-original/mod.json", R"json({"id":"exodus-original","name":"Exodus","author":"Original campaign authors (see the supplied campaign credits)","campaign_group":"","tag":"Magic","dependencies":["mco-compat"]})json");
    }
    const auto entries = modCampaignEntries(scanModCampaigns(root), "");
    REQUIRE(entries.size() == 9);
    for (const auto& entry : entries) {
        CHECK_FALSE(entry.author.empty());
        CHECK(entry.text.find("((") == std::string::npos);
        CHECK(entry.text.find("[Magic]") == std::string::npos);
        if (entry.key == "keid-v::campaign") { CHECK(entry.text == "[Keid-V] Young Clan Rebellion"); CHECK(entry.author == "SirRunOn"); CHECK(entry.group.empty()); }   // standalone (owner 12-03)
        if (entry.key == "other-mod::campaign") { CHECK(entry.text == "Other Campaign"); CHECK(entry.group.empty()); }
        if (entry.key == "MC2X-DEE::tutorial") { CHECK(entry.group == "MC2X"); CHECK(entry.text == "Metropolitan - Dead End"); CHECK(entry.author == "Wolfman"); }
        if (entry.key == "exodus-original::exodus") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Exodus (0 missions)"); CHECK(entry.author == "Magic"); }
        if (entry.key == "exodus-mco::campaign") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Exodus (1 mission)"); }
        if (entry.key == "clan-wars::campaign") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Clan Wars"); CHECK(entry.author == "nicosuave"); }
        if (entry.key == "laskos::campaign") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Lasko's Legion"); CHECK(entry.author == "Mechlab"); }
        if (entry.key == "magic-expansion::campaign") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Magic Expansion"); CHECK(entry.author == "Magic"); }
    }
    const std::vector<std::string> none, all{"MC2X", "MechCommander Omnitech"};
    // Campaigns of no family (Keid V, other-mod) are top-level rows right after the stock ones, then the family folders.
    const auto standalone = [](const auto& rows) {
        return std::set<std::pair<std::string, std::string>>{{rows[2].key, rows[2].text}, {rows[3].key, rows[3].text}};
    };
    const std::set<std::pair<std::string, std::string>> expectedStandalone{
        {"keid-v::campaign", "[Keid-V] Young Clan Rebellion"}, {"other-mod::campaign", "Other Campaign"}};
    const auto closed = campaignListRows(entries, none);
    REQUIRE(closed.size() == 6);
    CHECK((closed[0].key == kStockNoModKey && closed[0].text == "Carver V"));
    CHECK((closed[1].key == "::tutorial" && closed[1].text == "Training Sims"));
    CHECK(standalone(closed) == expectedStandalone);
    CHECK((closed[4].key == "group:MC2X" && closed[4].text == "+ MC2X (2)"));
    CHECK((closed[5].key == "group:MechCommander Omnitech" && closed[5].text == "+ MechCommander Omnitech (5)"));
    const auto open = campaignListRows(entries, all);
    REQUIRE(open.size() == 13);
    CHECK(standalone(open) == expectedStandalone);
    CHECK((open[4].text == "- MC2X (2)" && open[6].key == "MC2X-DEE::tutorial" && open[6].text == "    Metropolitan - Dead End"));
    CHECK((open[7].text == "- MechCommander Omnitech (5)" && open[8].key == "clan-wars::campaign" && open[11].key == "laskos::campaign"));
    CHECK((open[12].key == "magic-expansion::campaign" && open[12].text == "    Magic Expansion"));
    CHECK((open[9].key == "exodus-original::exodus" && open[9].text == "    Exodus (0 missions)"));
    CHECK((open[10].key == "exodus-mco::campaign" && open[10].text == "    Exodus (1 mission)"));
    fs::remove_all(root);
}

TEST_CASE("campaign menu/owner legacy manifests group MC2X packs and retain authors") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_campaign_owner_fixture";
    fs::remove_all(root);
    for (const auto& [id, fit, name, credit, deps, author] : {
             std::tuple{"DarkRain", "dark rain_campaign", "Dark Rain", "", R"(["cveg","mc2x-compat"])", "Wolfman"},
             std::tuple{"TangoMaster", "tangomaster_campaign", "Tango Master", "", R"(["cveg","mc2x-compat"])", "Wolfman"},
             std::tuple{"keid-v", "ycr", "Young Clan Rebellion", "Keid V - Young Clan Rebellion campaign for MechCommander 2. By: SirRunOn", "[]", "SirRunOn"}}) {
        put(root / id / "mod.json", nlohmann::json{{"id", id}, {"type", "campaign"}, {"description", credit},
            {"dependencies", nlohmann::json::parse(deps)}}.dump());
        put(root / id / "data/campaign" / (std::string(fit) + ".fit"),
            std::string("[Campaign]\nst CampaignName = \"") + name + "\"\n");
        const auto entries = modCampaignEntries(scanModCampaigns(root), "");
        const auto entry = std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.key == campaignKey(id, fit); });
        REQUIRE(entry != entries.end());
        CHECK(entry->group == (std::string_view(id) == "keid-v" ? "" : "MC2X"));   // Keid V is standalone (owner 12-03)
        CHECK(entry->author == author);
    }
    const auto rows = campaignListRows(modCampaignEntries(scanModCampaigns(root), ""), {});
    REQUIRE(rows.size() == 4);
    CHECK(rows[2].key == campaignKey("keid-v", "ycr"));
    CHECK(rows.back().text == "+ MC2X (2)");
    fs::remove_all(root);
}

TEST_CASE("campaign menu/bundled campaign retains its edition and version") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_campaign_release_fixture";
    fs::remove_all(root);
    const std::string title = "Driftwood (MC2X, R03)";
    put(root / "driftwood/mod.json", R"({"id":"driftwood","name":"Driftwood","type":"campaign",
        "bundled":true,"campaign_group":"MC2X"})");
    put(root / "driftwood/data/campaign/main_campaign.fit", "[Campaign]\nst CampaignName = \"" + title + "\"\n");
    const auto entries = modCampaignEntries(scanModCampaigns(root), "");
    REQUIRE(entries.size() == 1);
    CHECK(entries.front().text == title);
    fs::remove_all(root);
}

// Trigger: GuiRuntime/PlayerSettings.h modCampaignEntries, code/mainmenu_campaign.cpp mountCampaign.
// The seven installed campaign mods as their manifests and campaign FIT headers read: each Game List row loads exactly the file it names.
// The gate's raw Omnitech folder (no manifest) is Magic's and sits in the Omnitech family; installed twice from identical files (raw
// folder and its import) a campaign is one row, the import's. Two builds of one campaign that differ (29 and 30 missions) both stay, named.
TEST_CASE("campaign menu/each Game List row loads exactly the campaign file it names: the seven installed campaign mods") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_campaign_rows_fixture";
    fs::remove_all(root);
    const auto fit = [](const fs::path& file, const char* name, const char* cbills, int missions = 1) {
        std::string text = std::string("[Campaign]\nb NameUseResourceString = FALSE\nst CampaignName = \"") + name + "\"\nl CBills = " + cbills + "\n";
        for (int i = 0; i < missions; ++i) text += "[Group" + std::to_string(i) + "Mission0]\n";
        put(file, text);
    };
    const auto campaign = [&](const char* mod, const char* stem) { return root / mod / "data" / "campaign" / (std::string(stem) + ".fit"); };
    fit(campaign("MechCommanderOmnitech", "campaign"), "Exodus", "155000", 29);   // the gate's raw folder: no manifest
    fit(campaign("MechCommanderOmnitech", "mw2mercs"), "MechWarriror2Mercs", "60000");
    fit(campaign("exodus-dca4afc8", "campaign"), "Exodus", "155000", 29);         // its import: the same files
    fit(campaign("exodus-dca4afc8", "mw2mercs"), "MechWarriror2Mercs", "60000");
    put(root / "exodus-dca4afc8/mod.json", R"json({"id":"exodus-dca4afc8","name":"Exodus / MechWarriror2Mercs","author":"Original campaign authors (see the supplied campaign credits)","type":"campaign","dependencies":["mco-compat"]})json");
    put(campaign("exodus-fdb13205", "campaign"), "[Campaign]\nl CBills = 80000\nl NameID = 60021\n");   // Magic's original: the stock layout beside its own
    put(campaign("exodus-fdb13205", "tutorial"), "[Campaign]\nl NameID = 60022\n");
    fit(campaign("exodus-fdb13205", "exodus"), "Exodus", "50000", 30);            // its 2002 build: one mission more than the Omnitech's
    put(root / "exodus-fdb13205/mod.json", R"json({"id":"exodus-fdb13205","name":"Exodus","type":"campaign","dependencies":["mco-compat"]})json");
    fit(campaign("MC2X-DWE", "campaign"), "Driftwood", "300000");
    put(root / "MC2X-DWE/mod.json", R"json({"id":"MC2X-DWE","name":"Driftwood (MC2X DWE)","type":"campaign","dependencies":["mc2x-compat"]})json");
    fit(campaign("clan-wars-9e856f02", "clan wars"), "Clan Wars", "150000");
    put(root / "clan-wars-9e856f02/mod.json", R"json({"id":"clan-wars-9e856f02","name":"Clan Wars","author":"nicosuave","type":"campaign","dependencies":["mco-compat"]})json");
    fit(campaign("keid-v", "ycr"), "Young Clan Rebellion", "185000");
    put(root / "keid-v/mod.json", R"json({"id":"keid-v","name":"Keid V","type":"campaign","description":"Keid V - Young Clan Rebellion campaign for MechCommander 2. By: SirRunOn"})json");
    put(campaign("magic-expansion-ea22d07b", "campaign"), "[Campaign]\nl CBills = 80000\n");   // the stock pair alone: the mod is the campaign
    put(campaign("magic-expansion-ea22d07b", "tutorial"), "[Campaign]\n");
    put(root / "magic-expansion-ea22d07b/mod.json", R"json({"id":"magic-expansion-ea22d07b","name":"Magic Expansion","type":"campaign","dependencies":["mco-compat"]})json");
    const auto entries = modCampaignEntries(scanModCampaigns(root), "");
    struct Row { const char* key, *text, *author; };
    const Row expected[] = {{"clan-wars-9e856f02::clan wars", "Clan Wars", "nicosuave"}, {"MC2X-DWE::campaign", "Driftwood", "Unknown (credits not supplied)"},
        {"exodus-dca4afc8::campaign", "Exodus (29 missions)", "Magic"}, {"exodus-fdb13205::exodus", "Exodus (30 missions)", "Magic"},
        {"magic-expansion-ea22d07b::campaign", "Magic Expansion", "Magic"}, {"exodus-dca4afc8::mw2mercs", "MechWarrior 2 Mercenaries", "Magic"},
        {"keid-v::ycr", "[Keid-V] Young Clan Rebellion", "SirRunOn"}};
    REQUIRE(entries.size() == std::size(expected));   // the raw folder's two rows are its import's; rows read by title
    for (std::size_t i = 0; i < entries.size(); ++i) {
        INFO(entries[i].key << " -> " << entries[i].text);
        std::string mod, stem;
        REQUIRE(splitCampaignKey(entries[i].key, mod, stem));
        std::ifstream file(campaign(mod.c_str(), stem.c_str()));
        const auto source = std::string(std::istreambuf_iterator<char>(file), {});
        REQUIRE(!source.empty());   // the key names an installed campaign file
        CHECK((entries[i].key == expected[i].key && entries[i].text == expected[i].text && entries[i].author == expected[i].author));
        CHECK(entries[i].group == (i == 1 ? "MC2X" : i == 6 ? "" : "MechCommander Omnitech"));   // Keid V is standalone
        const auto named = campaignSpelling(campaignInfo(source).title);   // the Omnitech FIT's misspelling is written out
        const auto untagged = entries[i].text.substr(entries[i].text.starts_with("[") ? entries[i].text.find("] ") + 2 : 0);
        CHECK((named.empty() ? entries[i].key == expected[4].key : untagged.starts_with(named)));   // the row names that file's campaign
        if (i == 2 || i == 5) CHECK(source.find(i == 2 ? "l CBills = 155000" : "l CBills = 60000") != std::string::npos);
    }
    const auto closed = campaignListRows(entries, {});
    REQUIRE(closed.size() == 5);   // stock pair, Keid V, Driftwood (a family of one is a plain row), the Omnitech folder
    CHECK(closed[2].key == "keid-v::ycr");
    CHECK(closed[3].key == "MC2X-DWE::campaign");
    CHECK((closed[4].key == "group:MechCommander Omnitech" && closed[4].text == "+ MechCommander Omnitech (5)"));
    const auto open = campaignListRows(entries, {"MechCommander Omnitech"});
    CHECK((open[5].key == "clan-wars-9e856f02::clan wars" && open[6].key == "exodus-dca4afc8::campaign" && open[6].text == "    Exodus (29 missions)"));
    fs::remove_all(root);
}

TEST_CASE("campaign menu/a mixed-case campaign FIT, mission FIT and declared pack are found") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_case_fixture" / "mods";
    fs::remove_all(root.parent_path());
    put(root / "mixed" / "mod.json", "{\"id\":\"mixed\",\"type\":\"campaign\"}");
    put(root / "mixed" / "data" / "campaign" / "Main.Fit", "[Campaign]\nst CampaignName = \"Mixed\"\n");
    put(root / "mixed" / "data" / "missions" / "m1.Fit", "[MissionSettings]\n");
    put(root / "mixed" / ".release-packs", "mod.mc2pak\n");
    put(root / "mixed" / "Mod.MC2PAK", "x");
    const auto mods = scanModCampaigns(root, true);
    REQUIRE(mods.size() == 1);
    CHECK(mods[0].campaigns.contains("Main"));
    CHECK(mods[0].missions.size() == 1);
    CHECK(mods[0].unavailable.empty());   // the declared pack is present under its physical spelling
    fs::remove(root / "mixed" / "Mod.MC2PAK");
    CHECK_FALSE(scanModCampaigns(root)[0].unavailable.empty());   // a genuinely absent pack still blocks the campaign
    fs::remove_all(root.parent_path());
}

// Trigger: code/mploadmap.cpp Solo Missions list, code/mainmenu_campaign.cpp in-session pack mount.
TEST_CASE("campaign menu/Solo Missions offers each playable mission of every installed mission pack") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_mission_menu_fixture" / "mods";
    fs::remove_all(root.parent_path());
    put(root / "keid" / "mod.json", "{\"id\":\"keid\",\"type\":\"campaign\"}");
    put(root / "keid" / "data" / "missions" / "urbie.fit", "[MissionSettings]\n");
    put(root / "keid" / "data" / "missions" / "notes.fit", "[Other]\n");
    campaignMod(root, "alpha", "Alpha Campaign");
    put(root / "alpha" / "data" / "missions" / "m1.fit", "[MissionSettings]\n");
    const auto entries = modMissionEntries(scanModCampaigns(root));
    REQUIRE(entries.size() == 1);   // alpha has a campaign FIT, notes.fit is not a mission
    CHECK(entries[0].key == "keid::mission:urbie");
    CHECK(entries[0].text == "urbie [keid]");
    CHECK(isCrossModKey(entries[0].key));
    std::string pack, stem;
    REQUIRE(splitPackMission(entries[0].key, pack, stem));
    CHECK((pack == "keid" && stem == "urbie"));
    CHECK_FALSE(splitPackMission("mc2_01", pack, stem));   // a stock row
    CHECK((pack.empty() && stem.empty()));
    CHECK_FALSE(splitPackMission("keid::campaign", pack, stem));
    CHECK(modMissionEntries(scanModCampaigns(root), [](std::string_view id) { return id == "keid"; }).empty());
    put(root / "keid" / ".release-packs", "paks/shared-7.mc2pak\n");
    CHECK(modMissionEntries(scanModCampaigns(root)).empty());
    // A hand-made pack keeps its place whatever its folder is called; only add-ons need a plain name.
    put(root / "My Missions (1)" / "data" / "missions" / "m2.fit", "[MissionSettings]\n");
    campaignMod(root, "My Campaign", "Mine");
    put(root / "my tweaks" / "mod.json", "{\"id\":\"my tweaks\",\"type\":\"assets\"}");
    put(root / "my tweaks" / "data" / "x.csv", "x\n");
    const auto packs = scanModCampaigns(root);
    REQUIRE(modMissionEntries(packs).size() == 1);
    CHECK(modMissionEntries(packs)[0].key == "My Missions (1)::mission:m2");
    const auto campaigns = modCampaignEntries(packs, "");
    CHECK(std::any_of(campaigns.begin(), campaigns.end(), [](const auto& row) { return row.key.starts_with("My Campaign::"); }));
    for (const auto& pack : packs) if (pack.id == "my tweaks") CHECK_FALSE(pack.problem.empty());
    fs::remove_all(root.parent_path());
}

TEST_CASE("campaign menu/Solo groups, call-in gate and art share the campaign identity") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_mission_group_fixture" / "mods";
    fs::remove_all(root.parent_path());
    campaignMod(root, "MC2X-Test", "Wolfman Campaign");
    put(root / "MC2X-Test/data/missions/shared.fit", "[MissionSettings]\n");
    campaignMod(root, "MCO-Test", "MCO Campaign");
    put(root / "MCO-Test/data/missions/shared.fit", "[MissionSettings]\n");
    const auto packs = scanModCampaigns(root, true);
    const auto maps = modMissionEntries(packs);
    REQUIRE(maps.size() == 2);
    CHECK(maps[0].group == "MC2X: Wolfman Campaign");   // one Solo entry per campaign (owner 12-03)
    CHECK(maps[1].group == "MechCommander Omnitech: MCO Campaign");
    CHECK(maps[0].key != maps[1].key);
    CHECK(isMc2xCampaign(packs, "MC2X-Test"));
    CHECK_FALSE(isMc2xCampaign(packs, ""));
    CHECK_FALSE(isMc2xCampaign(packs, "MCO-Test"));
    CHECK(loadingLogoPath(isMc2xCampaign(packs, "MC2X-Test"), true, "") == "data/art/mc2x_loadlogo.tga");
    CHECK(loadingLogoPath(isMc2xCampaign(packs, ""), true, "").empty());
    CHECK(loadingLogoPath(false, true, "other.tga") == "other.tga");
    fs::remove_all(root.parent_path());
}

TEST_CASE("campaign menu/a failed campaign import is told in words") {
    using namespace PlayerFrontEnd;
    CHECK(importLaunchNotice(0).text.empty());
    CHECK(std::string_view(importInstallHelp("py")).contains("py -3 -m pip"));
    CHECK(std::string_view(importInstallHelp("python3")).contains("python3 -m pip"));
    CHECK(importLaunchNotice(2).text.find("Python was not found") != std::string::npos);
    CHECK(importLaunchNotice(5).text.find("could not be started") != std::string::npos);
    CHECK(importLaunchNotice(5).text.find("cannot be written") != std::string::npos);
    const auto old = importRunNotice(1, "x\nImport failed: Python 3.14 or newer is required (this is 3.11)\r\n");
    CHECK(old.python);
    CHECK(old.text.find("this is 3.11") != std::string::npos);
    CHECK(importRunNotice(1, "").text.find("campaign-auto.log") != std::string::npos);
}

TEST_CASE("campaign menu/a loose mission mod needs no conversion, so no Python notice") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_import_source_fixture" / "mods";
    fs::remove_all(root.parent_path());
    put(root / "loose" / "data" / "missions" / "solo.fit", "[MissionSettings]\n");
    CHECK_FALSE(importSourceCandidate(root / "loose"));
    CHECK_FALSE(importSourcesPresent(root));
    put(root / "Carver Missions" / "data" / "missions" / "solo.fit", "[MissionSettings]\n");
    CHECK_FALSE(importSourceCandidate(root / "Carver Missions"));   // a known name with missions is a playable loose mod
    put(root / "raw" / "data" / "campaign" / "campaign.fit", "[Campaign]\n");
    CHECK(importSourceCandidate(root / "raw"));
    CHECK(importSourcesPresent(root));
    put(root / "_converting_mw4" / "stock" / "data" / "campaign" / "x.fit", "[Campaign]\n");
    CHECK_FALSE(importSourceCandidate(root / "_converting_mw4"));   // another importer's work folder is no source
    fs::remove_all(root / "raw");
    CHECK_FALSE(importSourcesPresent(root));
    put(root / "packed" / "Data" / "campaign" / "campaign.fit", "[Campaign]\n");
    CHECK(importSourcesPresent(root));
    fs::remove_all(root.parent_path());
}

TEST_CASE("campaign menu/a save reloads under the mod it was made under") {
    using namespace PlayerFrontEnd;
    // The record survives the FIT text round trip ("-" stands for none) ...
    for (const char* value : {"", "alpha", "mco-compat,mc2-vehicle-kit"})
        CHECK(loadModField(saveModField(value)) == value);
    CHECK(saveModField("") == "-");
}

TEST_CASE("campaign menu/a layer switch applies the mounted layers' mod.json settings, the campaign mod last") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_layer_env_fixture" / "mods";
    fs::remove_all(root.parent_path());
    put(root / "addon" / "mod.json", "{\"env\":{\"MC2_UNIT_PROFILE_DATA\":\"addon\",\"MC2_EQUIPMENT_ADD\":\"addon\",\"OTHER\":\"x\",\"MC2_N\":1}}");
    put(root / "camp" / "mod.json", "{\"env\":{\"MC2_EQUIPMENT_ADD\":\"camp\"}}");
    put(root / "plain" / "mod.json", "{\"id\":\"plain\"}");
    using Env = std::vector<std::pair<std::string, std::string>>;
    const std::string a = "MC2_UNIT_PROFILE_DATA", b = "MC2_EQUIPMENT_ADD";
    CHECK(layerEnv(root, "camp", "addon;plain,addon") == Env{{a, "addon"}, {b, "camp"}});   // non-MC2_ and non-string skipped
    CHECK(layerEnv(root, "", "addon") == Env{{b, "addon"}, {a, "addon"}});   // the json object reads in key order
    CHECK(layerEnv(root, "missing", "").empty());   // a layer with no manifest sets nothing
    put(root / "wild" / "mod.json", "{\"env\":{\"MC2_COMMAND_REPLAY_RECORD\":\"x.txt\",\"MC2_VK_PRESENT_DUMP_PPM\":\"y.ppm\","
                                    "\"MC2_ACTIVE_MOD\":\"z\",\"MC2_MOD_DEPS\":\"z\",\"MC2_INVENTED\":\"1\",\"MC2_UNIT_PROFILE_DATA\":\"1\","
                                    "\"MC2_EQUIPMENT_ADD\":\"1\",\"MC2_EQUIPMENT_DEFINITION_SOURCE\":\"generated\","
                                    "\"MC2_UNIT_DEFINITION_SOURCE\":\"generated\"}}");
    std::vector<std::string> refused;
    const auto wild = layerEnv(root, "wild", "wild", &refused);   // named once although two layers ask
    CHECK(wild.size() == 4);
    for (const auto& [key, value] : wild) CHECK(modMaySet(key));
    CHECK(refused.size() == 5);
    CHECK(!modMaySet("MC2_COMMAND_REPLAY_RECORD"));
    CHECK(!modMaySet("MC2_VK_PRESENT_DUMP_PPM"));
    for (const auto& row : modsmodel::listPacks(root, ""))   // the MODS window names each refused key of a mod
        if (row.id == "wild") CHECK(row.note.find("MC2_VK_PRESENT_DUMP_PPM") != std::string::npos);
        else if (row.id == "addon") CHECK(row.note.find("MC2_N") == std::string::npos);   // a non-string value is no request
    CHECK(layerEnv(root, "", "").empty());          // stock
    fs::remove_all(root.parent_path());
}

TEST_CASE("campaign menu/a pre-layer-key save loads under its migrated packs") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_save_relaunch_fixture" / "mods";
    fs::remove_all(root.parent_path());
    put(root / "magic-gamesys-tweaks" / "mod.json", "{\"id\":\"magic-gamesys-tweaks\",\"type\":\"assets\"}");
    put(root / "magic-gamesys-tweaks" / "data" / "defs" / "equipment" / "weapons.csv", "x");
    const auto addons = mc2::mods::catalogue(root);
    REQUIRE(addons.size() == 1);
    // No ActiveMod/ModDeps and no rules block: it ran under the mounted mod with the legacy pack selection.
    mc2::rules::GameRules rules;
    mc2::rules::migrateLegacyMods(rules, "magic-gamesys-tweaks");
    const auto layers = mc2::mods::dependencies(loadModField(""), rules.mods, addons);
    CHECK(layers == "magic-gamesys-tweaks");
    const auto mod = saveLoadMod(false, "", "alpha");
    CHECK(mod == "alpha");
    // A recorded save names its own mod ("-" = none).
    CHECK(saveLoadMod(true, "-", "alpha").empty());
    CHECK(saveLoadMod(true, "beta", "alpha") == "beta");
    fs::remove_all(root.parent_path());
}

TEST_CASE("new campaign rules: a row of the session's campaign starts from the session layers, not a solo pack mounted since") {
    using namespace PlayerFrontEnd;
    const ModLayers session{"", "hd-textures"}, soloPack{"sniper-pack", "hd-textures"}, crossMod{"MechCommanderOmnitech", "mco-compat"};
    CHECK(rulesStart(false, soloPack, session) == session);
    CHECK(rulesStart(true, crossMod, session) == crossMod);
}

// Trigger: GuiRuntime/PlayerSettings.h missingDeclaredPacks, GuiRuntime/PlayerFrontEnd.cpp campaignLayers.
TEST_CASE("campaign menu/a campaign whose declared packs are missing is listed as unavailable with the reason") {
    using namespace PlayerFrontEnd;
    const fs::path root = fs::temp_directory_path() / "mc2_campaign_packs_fixture" / "install" / "mods";
    fs::remove_all(root.parent_path().parent_path());
    campaignMod(root, "whole", "Whole Campaign");
    put(root / "whole" / ".release-packs", "mod.mc2pak\npaks/shared-1.mc2pak\n");
    put(root / "whole" / "mod.mc2pak", "x");
    put(root.parent_path() / "paks" / "shared-1.mc2pak", "x");
    campaignMod(root, "partial", "Partial Campaign");
    put(root / "partial" / ".release-packs", "mod.mc2pak\npaks/shared-7.mc2pak\n");
    put(root / "partial" / "mod.mc2pak", "x");
    campaignMod(root, "loose", "Loose Campaign");   // no .release-packs: a plain folder install is always complete

    const auto entries = modCampaignEntries(scanModCampaigns(root), "");
    REQUIRE(entries.size() == 3);
    for (const auto& entry : entries) {
        if (entry.key == "partial::campaign") {
            CHECK(entry.unavailable.find("paks/shared-7.mc2pak") != std::string::npos);
            CHECK(entry.text == "Partial Campaign (unavailable: missing content pack paks/shared-7.mc2pak)");
        } else {
            CHECK(entry.unavailable.empty());
            CHECK(entry.text.find("unavailable") == std::string::npos);
        }
    }
    fs::remove_all(root.parent_path().parent_path());
}

// Trigger: code/mainmenu_campaign.cpp startCareerCompany. Item 1060: a session without a mod starts Carver V from New Campaign, then a career.
TEST_CASE("campaign menu/a campaign career stays on the layers of the campaign the player started, never on a solo pack's") {
    using namespace PlayerFrontEnd;
    const ModLayers session{"", "hd-textures"}, mounted{"carver-v", "mco-compat"};
    CHECK(careerStart(true, mounted, session) == mounted);
    CHECK(careerStart(false, mounted, session) == session);
}

// Trigger: code/mainmenu_campaign.cpp mountCampaign/beginCampaignRules, GuiRuntime/PlayerFrontEnd.h StagedCampaign. HUNT-028 C01.
namespace {
struct FakeMenu {   // mirrors the menu: the mounted layers and a roster that every layer switch rebuilds (reloadForModLayers)
    PlayerFrontEnd::ModLayers mounted{"", "hd-textures"};
    std::vector<std::string> roster{"Ace", "Bolt", "Cinder"};
    PlayerFrontEnd::StagedCampaign staged;
    void switchLayers(const PlayerFrontEnd::ModLayers& l) { if (l == mounted) return; mounted = l; roster = {"StockPilot"}; }
    void pickCrossMod() { staged.stage({"MechCommanderOmnitech", "mco-compat"}); }   // mountCampaign
};
}
TEST_CASE("campaign menu/cancelling the Game Rules of a cross-mod campaign keeps the roster and the mounted layers") {
    FakeMenu menu;
    const auto before = menu;
    menu.pickCrossMod();
    CHECK(menu.mounted == before.mounted);   // staged: nothing mounted while the dialog is open
    CHECK(menu.roster == before.roster);
    menu.staged.cancel();                    // dialog cancelled
    CHECK(menu.mounted == before.mounted);
    CHECK(menu.roster == before.roster);
    CHECK_FALSE(menu.staged.layers);
    CHECK_FALSE(menu.staged.commit([&](const auto& l) { menu.switchLayers(l); }));   // nothing left to mount
    CHECK(menu.roster == before.roster);
}
TEST_CASE("campaign menu/accepting or skipping the Game Rules of a cross-mod campaign mounts its layers once") {
    FakeMenu menu;
    menu.pickCrossMod();
    int switches = 0;
    CHECK(menu.staged.commit([&](const auto& l) { ++switches; menu.switchLayers(l); }));   // ACCEPT, or no dialog (multiplayer)
    CHECK(switches == 1);
    CHECK(menu.mounted == PlayerFrontEnd::ModLayers{"MechCommanderOmnitech", "mco-compat"});
    CHECK(menu.roster == std::vector<std::string>{"StockPilot"});   // the new campaign starts with its own roster
    CHECK_FALSE(menu.staged.layers);
}

// 2281: a second campaign starts like the first. The real StagedCampaign driven through the menu's mirror: whatever campaign A staged (accepted
// or cancelled), campaign B ends on the same mounted layers and roster as B alone, and B's commit has nothing of A left to mount.
// Not covered here (needs the game): the rules dialog's values and Purchase All (LogisticsData::startNewCampaign, campaign_shell.cpp).
namespace {
const PlayerFrontEnd::ModLayers kCrossA{"MechCommanderOmnitech", "mco-compat"}, kCrossB{"sniper-pack", "hd-textures"};

struct Started {
    PlayerFrontEnd::ModLayers mounted;
    std::vector<std::string> roster;
    bool leftStaged;
    bool operator==(const Started&) const = default;
};

// Campaign `first` (nullptr = none) is picked and accepted or cancelled, then campaign B is picked and accepted.
Started startedAfter(const PlayerFrontEnd::ModLayers* first, bool acceptFirst) {
    FakeMenu menu;
    if (first) {
        menu.staged.stage(*first);
        if (acceptFirst) menu.staged.commit([&](const auto& l) { menu.switchLayers(l); });
        else menu.staged.cancel();
    }
    menu.roster = {"Ace"};   // the same roster at B's pick, so only a remount by A's leftovers could change it
    menu.mounted = {"", "hd-textures"};
    menu.staged.stage(kCrossB);
    menu.staged.commit([&](const auto& l) { menu.switchLayers(l); });
    return {menu.mounted, menu.roster, menu.staged.layers.has_value()};
}
}

TEST_CASE("campaign menu/second campaign (2281): a campaign picked after an accepted or cancelled one starts as it does alone") {
    const Started alone = startedAfter(nullptr, false);
    CHECK(startedAfter(&kCrossA, true) == alone);
    CHECK(startedAfter(&kCrossA, false) == alone);
    CHECK(startedAfter(&kCrossB, true) == alone);
    CHECK(alone.mounted == kCrossB);
    CHECK(alone.roster == std::vector<std::string>{"StockPilot"});
    CHECK_FALSE(alone.leftStaged);
}

TEST_CASE("campaign menu/second campaign (2281): nothing of an accepted or cancelled campaign stays staged for the next pick") {
    for (const bool accept : {true, false}) {
        FakeMenu menu;
        menu.staged.stage(kCrossA);
        if (accept) menu.staged.commit([&](const auto& l) { menu.switchLayers(l); });
        else menu.staged.cancel();
        CHECK_FALSE(menu.staged.layers.has_value());
        int switches = 0;
        CHECK_FALSE(menu.staged.commit([&](const auto&) { ++switches; }));   // the next campaign's commit mounts nothing of the last
        CHECK(switches == 0);
    }
}

TEST_CASE("campaign menu/mission titles from mod.json") {
    using namespace PlayerFrontEnd;
    // A directory this run creates itself (create_directory fails on an existing one), so cleanup never touches anyone else's files.
    fs::path owned;
    for (auto tick = std::chrono::steady_clock::now().time_since_epoch().count();; ++tick) {
        owned = fs::temp_directory_path() / ("mc2_mission_title_" + std::to_string(tick));
        if (fs::create_directory(owned)) break;
    }
    const fs::path root = owned / "mods";
    const auto texts = [&](const std::string& titles, const std::vector<std::string>& stems = {"a01", "a02"}) {
        fs::remove_all(root);
        put(root / "mod" / "mod.json", "{\"id\":\"mod\",\"type\":\"campaign\"" + (titles.empty() ? std::string() : ",\"mission_titles\":" + titles) + "}");
        put(root / "mod" / "data" / "campaign" / "Main.fit", "[Campaign]\nst CampaignName = \"M\"\n");
        for (const auto& stem : stems) put(root / "mod" / "data" / "missions" / (stem + ".fit"), "[MissionSettings]\n");
        return modMissionEntries(scanModCampaigns(root, true));
    };
    const auto plain = texts("");
    REQUIRE(plain.size() == 2);
    auto rows = texts("{\"a01\":\"First Field\"}");
    REQUIRE(rows.size() == plain.size());
    CHECK(rows[0].text == "First Field [mod]");
    CHECK(rows[1].text == plain[1].text);
    for (size_t i = 0; i < rows.size(); ++i) CHECK(rows[i].key == plain[i].key);   // keys stay built from the stem
    CHECK(texts("{\"A01\":\"First Field\"}")[0].text == "First Field [mod]");
    CHECK(texts("{\"a01\":\"" + std::string(65, 'x') + "\"}")[0].text == plain[0].text);
    CHECK(texts("{\"a01\":\"" + std::string(64, 'x') + "\"}")[0].text != plain[0].text);
    CHECK(texts("{\"a01\":\"two\\nlines\"}")[0].text == plain[0].text);
    CHECK(texts("{\"a01\":\"\"}")[0].text == plain[0].text);
    CHECK(texts("{\"zz\":\"Nobody\"}")[0].text == plain[0].text);
    CHECK(texts("[\"a01\"]")[0].text == plain[0].text);
    CHECK(texts("{\"a01\":\"T\",\"A01\":\"U\"}")[0].text == plain[0].text);   // ambiguous after folding
    std::string many = "{\"a01\":\"First Field\"";
    for (int i = 0; i < 512; ++i) many += ",\"x" + std::to_string(i) + "\":\"t\"";
    CHECK(texts(many + "}")[0].text == plain[0].text);   // 513 entries: ignored whole
    CHECK(texts("{\"a01\":\"First Field\",\"a02\":5}")[0].text == plain[0].text);   // a non-text value ignores the object
    rows = texts("{\"a01\":\"Same\",\"a02\":\"Same\"}");
    CHECK(rows[0].text == "Same [a01] [mod]");
    CHECK(rows[1].text == "Same [a02] [mod]");
    rows = texts("{\"a01\":\"a02\"}");   // equals another mission's file-name label
    CHECK(rows[0].text != rows[1].text);
    // C1 controls, escaped or literal, and a repeated key the parser would collapse
    CHECK(texts("{\"a01\":\"First\\u0085Field\"}")[0].text == plain[0].text);
    CHECK(texts("{\"a01\":\"First\xC2\x9F" "Field\"}")[0].text == plain[0].text);
    CHECK(texts("{\"a01\":\"Fir\xC3\xA9 Field\"}")[0].text == "Fir\xC3\xA9 Field [mod]");
    CHECK(texts("{\"a01\":7,\"a01\":\"First Field\"}")[0].text == plain[0].text);
    CHECK(texts("{\"a01\":\"T\",\"a01\":\"U\"}")[0].text == plain[0].text);
    CHECK(texts("{\"a01\":\"T\",\"\\u0061" "01\":\"U\"}")[0].text == plain[0].text);
    CHECK(texts("{\"a01\":\"T\",\"a02\":{\"x\":1}}")[0].text == plain[0].text);
    // a stem-added line must not equal another line either
    CHECK(texts("{\"a01\":7},\"mission_titles\":{\"a01\":\"First Field\"}")[0].text == plain[0].text);   // a second field cannot hide the first
    CHECK(texts("{\"a01\":\"T\"},\"mission_titles\":{\"a01\":\"U\"}")[0].text == plain[0].text);
    rows = texts("{\"a01\":\"Same\",\"a02\":\"Same\",\"a03\":\"Same [a01]\"}", {"a01", "a02", "a03"});
    REQUIRE(rows.size() == 3);
    CHECK(rows[2].text == "Same [a01] [mod]");   // a title nobody else shows is kept as written
    for (size_t i = 0; i < rows.size(); ++i)
        for (size_t j = i + 1; j < rows.size(); ++j) CHECK(rows[i].text != rows[j].text);
    rows = texts("{\"a01\":\"Same\",\"a02\":\"Same\"}", {"a01", "a02", "Same [a01]"});
    for (size_t i = 0; i < rows.size(); ++i)
        for (size_t j = i + 1; j < rows.size(); ++j) CHECK(rows[i].text != rows[j].text);
    // two packs of one group whose ids and titles glue to the same text
    fs::remove_all(root);
    for (const char* id : {"a [b", "b"}) {
        put(root / id / "mod.json", std::string("{\"id\":\"") + id + "\",\"type\":\"campaign\",\"campaign_group\":\"G\",\"mission_titles\":{\"m\":\""
                                        + (std::string(id) == "b" ? "X [a" : "X") + "\"}}");
        put(root / id / "data" / "campaign" / "Main.fit", "[Campaign]\nst CampaignName = \"M\"\n");
        put(root / id / "data" / "missions" / "m.fit", "[MissionSettings]\n");
    }
    rows = modMissionEntries(scanModCampaigns(root, true));
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].text != rows[1].text);
    // the same glue with file names only
    fs::remove_all(root);
    for (const char* id : {"a [b", "b"}) {
        put(root / id / "mod.json", std::string("{\"id\":\"") + id + "\",\"type\":\"campaign\",\"campaign_group\":\"G\"}");
        put(root / id / "data" / "campaign" / "Main.fit", "[Campaign]\nst CampaignName = \"M\"\n");
        put(root / id / "data" / "missions" / (std::string(id) == "b" ? "X [a.fit" : "X.fit"), "[MissionSettings]\n");
    }
    rows = modMissionEntries(scanModCampaigns(root, true));
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].text != rows[1].text);
    fs::remove_all(owned);
}

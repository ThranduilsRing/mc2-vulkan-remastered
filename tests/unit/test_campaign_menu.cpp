#include "doctest.h"
#include "../../GuiRuntime/PlayerFrontEnd.h"
#include "../../GuiRuntime/PlayerSettings.h"
#include "../../mclib/campaign_mod_catalogue.h"
#include <filesystem>
#include <fstream>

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

// Trigger: GuiRuntime/PlayerSettings.h, GuiRuntime/PlayerFrontEnd.h, code/logisticsdialog.cpp campaign list, code/mainmenu.cpp layer switch.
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
        if (entry.key == "keid-v::campaign") { CHECK(entry.text == "[Keid-V] Young Clan Rebellion"); CHECK(entry.author == "SirRunOn"); CHECK(entry.group.empty()); }
        if (entry.key == "other-mod::campaign") { CHECK(entry.text == "Other Campaign"); CHECK(entry.group.empty()); }
        if (entry.key == "MC2X-DEE::tutorial") { CHECK(entry.group == "MC2X"); CHECK(entry.text == "Metropolitan - Dead End"); CHECK(entry.author == "Wolfman"); }
        if (entry.key == "exodus-original::exodus") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Exodus"); CHECK(entry.author == "Magic"); }
        if (entry.key == "exodus-mco::campaign") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Exodus (Exodus / MechWarrior2Mercs)"); }
        if (entry.key == "clan-wars::campaign") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Clan Wars"); CHECK(entry.author == "nicosuave"); }
        if (entry.key == "laskos::campaign") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Lasko's Legion"); CHECK(entry.author == "Mechlab"); }
        if (entry.key == "magic-expansion::campaign") { CHECK(entry.group == "MechCommander Omnitech"); CHECK(entry.text == "Magic Expansion"); CHECK(entry.author == "Magic"); }
    }
    const std::vector<std::string> none, both{"MC2X", "MechCommander Omnitech"};
    const auto closed = campaignListRows(entries, none);
    REQUIRE(closed.size() == 6);
    CHECK((closed[0].key == kStockNoModKey && closed[0].text == "Carver V"));
    CHECK((closed[1].key == "::tutorial" && closed[1].text == "Training Sims"));
    CHECK((closed[2].key == "keid-v::campaign" && closed[2].text == "[Keid-V] Young Clan Rebellion"));
    CHECK((closed[3].key == "other-mod::campaign" && closed[3].text == "Other Campaign"));
    CHECK((closed[4].key == "group:MC2X" && closed[4].text == "+ MC2X (2)"));
    CHECK((closed[5].key == "group:MechCommander Omnitech" && closed[5].text == "+ MechCommander Omnitech (5)"));
    const auto open = campaignListRows(entries, both);
    REQUIRE(open.size() == 13);
    CHECK((open[4].text == "- MC2X (2)" && open[6].key == "MC2X-DEE::tutorial" && open[6].text == "    Metropolitan - Dead End"));
    CHECK((open[7].text == "- MechCommander Omnitech (5)" && open[8].key == "clan-wars::campaign" && open[11].key == "laskos::campaign"));
    CHECK((open[12].key == "magic-expansion::campaign" && open[12].text == "    Magic Expansion"));
    CHECK((open[9].key == "exodus-mco::campaign" && open[9].text == "    Exodus (Exodus / MechWarrior2Mercs)"));
    CHECK((open[10].key == "exodus-original::exodus" && open[10].text == "    Exodus"));
    fs::remove_all(root);
}

// Trigger: code/mploadmap.cpp Solo Missions list, code/mainmenu.cpp in-session pack mount.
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
    put(root / "addon" / "mod.json", "{\"env\":{\"MC2_A\":\"addon\",\"MC2_B\":\"addon\",\"OTHER\":\"x\",\"MC2_N\":1}}");
    put(root / "camp" / "mod.json", "{\"env\":{\"MC2_B\":\"camp\"}}");
    put(root / "plain" / "mod.json", "{\"id\":\"plain\"}");
    using Env = std::vector<std::pair<std::string, std::string>>;
    const std::string a = std::string("MC2") + "_A", b = std::string("MC2") + "_B";
    CHECK(layerEnv(root, "camp", "addon;plain,addon") == Env{{a, "addon"}, {b, "camp"}});   // non-MC2_ and non-string skipped
    CHECK(layerEnv(root, "", "addon") == Env{{a, "addon"}, {b, "addon"}});
    CHECK(layerEnv(root, "missing", "").empty());   // a layer with no manifest sets nothing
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

// Trigger paths: code/purchase_catalog.h, code/logisticsdata_availability.cpp,
// code/mechpurchasescreen.cpp. Offline purchase population and section rules.
// Also triggers: mclib/vfs.cpp, code/logisticsmech.cpp, code/logisticsdata_save.cpp.
#include "doctest.h"
#include "purchase_catalog.h"
#include "game_rules.h"
#include "inifile.h"
#include "test_repo_root.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

TEST_CASE("purchase_catalog/third party chassis outside the unlock table stay available") {
    const std::vector<mc2purchase::Unlock> table{{"mw5_atlas", 9}};
    CHECK(mc2purchase::supplementalAvailable("bt2018_marauder", true, 1, table));
    CHECK(mc2purchase::supplementalAvailable("mw5_atlas", true, 1, table));  // every MW5 chassis is available from mission one
    CHECK(mc2purchase::supplementalAvailable("mw5_atlas", true, 9, table));
    CHECK_FALSE(mc2purchase::supplementalAvailable("atlas", false, 1, table));
}

TEST_CASE("purchase_catalog/vehicle rule defaults off and filters every vehicle source") {
    mc2::rules::GameRules rules;
    CHECK_FALSE(rules.purchaseVehicles);
    for (bool vehicle : {false, true}) {
        rules.purchaseVehicles = false;
        CHECK(mc2purchase::purchasable(vehicle, rules.purchaseVehicles) == !vehicle);
        rules.purchaseVehicles = true;
        CHECK(mc2purchase::purchasable(vehicle, rules.purchaseVehicles));
    }
    rules.purchaseVehicles = true;
    mc2::rules::GameRules restored;
    for (const auto& entry : mc2::rules::cfgEntries(rules))
        mc2::rules::loadCfgText(restored, entry.key + "=" + entry.text + "\n");
    CHECK(restored.purchaseVehicles);
}

TEST_CASE("purchase_catalog/zero rating vehicle prices use shipped tonnage and role data") {
    FitIniFile table;
    REQUIRE(table.open((std::string(MC2_REPO_ROOT) + "/data/defs/purchase/vehicle_prices.fit").c_str()) == NO_ERR);
    REQUIRE(table.seekBlock("VehiclePrices") == NO_ERR);
    long perTon = 0, minimum = 0;
    REQUIRE(table.readIdLong("PerTon", perTon) == NO_ERR);
    REQUIRE(table.readIdLong("Minimum", minimum) == NO_ERR);
    REQUIRE(perTon > 0);
    REQUIRE(minimum > 0);
    for (float tons : {0.f, 1.f, 5.f, 20.f, 25.f, 30.f, 75.f, 100.f})
        CHECK(mc2purchase::vehiclePrice(0, tons, perTon, minimum) > 0);
    for (const auto* role : {"minelayer", "repairtruck", "mobilehq", "mog"}) {
        long rate = 0;
        REQUIRE(table.readIdLong(role, rate) == NO_ERR);
        CHECK(rate >= perTon);
        CHECK(mc2purchase::vehiclePrice(0, 30.f, rate, minimum) >= 30 * perTon);
    }
    CHECK(mc2purchase::vehiclePrice(2500, 75.f, perTon, minimum) == 2500);
}

TEST_CASE("purchase_catalog/transition bounds and closed group keyboard traversal") {
    mc2purchase::Group group{"bt2018", {0, 4, 1}, false};
    CHECK(mc2purchase::validItems(group, 0).empty());
    CHECK(mc2purchase::validItems(group, 2) == std::vector<std::size_t>{0, 1});
    group.open = true;
    CHECK(mc2purchase::validItems(group, 0).empty());
    CHECK(mc2purchase::validItems(group, 2) == std::vector<std::size_t>{0, 1});
}

TEST_CASE("purchase_catalog/screen end resets views and begin rebuilds them") {
    const auto root = std::filesystem::path(MC2_REPO_ROOT);
    INFO("__FILE__=" << __FILE__ << ", cwd=" << std::filesystem::current_path().string()
        << ", fixture=" << (root / "code/mechpurchasescreen.cpp").string());
    std::ifstream file(root / "code/mechpurchasescreen.cpp");
    REQUIRE(file.good());
    const std::string source{std::istreambuf_iterator<char>(file), {}};
    const auto beginAt = source.find("void MechPurchaseScreen::begin()");
    const auto endAt = source.find("void MechPurchaseScreen::end()");
    REQUIRE(beginAt != std::string::npos);
    REQUIRE(endAt != std::string::npos);
    const auto begin = source.substr(beginAt, endAt - beginAt);
    const auto end = source.substr(endAt, source.find("void MechPurchaseScreen::setMech", endAt) - endAt);
    for (const auto* reset : {"purchaseMechs.clear();", "purchaseGroups.clear();",
            "purchaseGroupNames.clear();", "purchaseKeyboardGroup = 0;", "pDragMech = nullptr;"})
        CHECK_MESSAGE(end.find(reset) != std::string::npos, std::string(reset));
    CHECK(end.find("endDrag(") == std::string::npos);
    CHECK(begin.find("purchaseGroups = mc2purchase::group(") != std::string::npos);
    CHECK(begin.find("purchaseGroupNames.clear();") != std::string::npos);
    CHECK(begin.find("purchaseKeyboardGroup = 0;") != std::string::npos);
    CHECK(begin.find("purchaseGroupNames.push_back(") != std::string::npos);
    const auto f7 = source.substr(source.find("const auto valid ="), source.find("Key::F8") -source.find("const auto valid ="));
    CHECK(f7.find("group.open = true;") != std::string::npos);
    CHECK(f7.find("group.open)") == std::string::npos);
}

TEST_CASE("purchase_catalog/installed assets mount without selecting a campaign") {
    CHECK(mc2purchase::mountInstalled("assets", false, false));
    CHECK(mc2purchase::mountInstalled("", false, true));
    CHECK_FALSE(mc2purchase::mountInstalled("campaign", true, true));
    CHECK_FALSE(mc2purchase::mountInstalled("campaign", false, true));
    CHECK_FALSE(mc2purchase::mountInstalled("dependency", false, true));
    CHECK_FALSE(mc2purchase::mountInstalled("assets", true, true));
    CHECK_FALSE(mc2purchase::mountInstalled("", false, false));
    // A stock campaign mounts only selected or bundled packs.
    CHECK_FALSE(mc2purchase::mountForStock("sample_variant", ""));
    CHECK_FALSE(mc2purchase::mountForStock("sample_variant", "bt2018_mechs"));
    CHECK(mc2purchase::mountForStock("sample_variant", "bt2018_mechs; sample_variant"));
    // The imported rosters are hidden from the add-on picker, so they mount by default.
    CHECK(mc2purchase::mountForStock("bt2018_mechs", ""));
    // The MCO/MC2X bases are dependency packs: not auto-mounted, but a picker selection (MC2_MOD_DEPS) mounts them for stock.
    CHECK_FALSE(mc2purchase::mountForStock("mc2x-compat", ""));
    CHECK(mc2purchase::mountForStock("mc2x-compat", "mc2x-compat"));
    CHECK(mc2purchase::mountForStock("mco-compat", "extra,mco-compat"));
    CHECK(mc2purchase::mountForStock("mw5_mechs", ""));
    CHECK(mc2purchase::mountForStock("mw5-vehicles", ""));
    CHECK(mc2purchase::mountForStock("mc2-vehicle-kit", ""));
    CHECK(mc2purchase::identityMatches("pack-a", "Atlas", std::nullopt, "ATLAS"));
    CHECK_FALSE(mc2purchase::identityMatches("pack-b", "Atlas", std::string("pack-a"), "Atlas"));
    CHECK_FALSE(mc2purchase::identityMatches("pack-a", "Atlas", std::string("missing"), "Atlas"));
    CHECK_FALSE(mc2purchase::identityMatches("pack-a", "Atlas", std::string(""), "Atlas"));
    // A save naming mc2x-compat finds the chassis the release moved into compat-core (a custom variant of a compat chassis must still load).
    CHECK(mc2purchase::identityMatches("compat-core", "data/objects/madcatmkiii.csv", std::string("mc2x-compat"), "data/objects/madcatmkiii.csv"));
    CHECK_FALSE(mc2purchase::identityMatches("compat-core", "data/objects/madcatmkiii.csv", std::string("mw5_mechs"), "data/objects/madcatmkiii.csv"));
}

TEST_CASE("purchase_catalog/availability preserves stock progression") {
    const std::vector<mc2purchase::Unlock> table{{"hunter", 1}, {"vedette", 3}, {"mw5_atlas", 9}, {"mw5_direwolf", 22}};
    for (int mission = 1; mission <= 24; ++mission) {
        CHECK(mc2purchase::unlocked("hunter", mission, table));
        CHECK(mc2purchase::unlocked("vedette", mission, table) == (mission >= 3));
        CHECK(mc2purchase::unlocked("mw5_atlas", mission, table));
        CHECK(mc2purchase::unlocked("mw5_direwolf", mission, table));
        CHECK_FALSE(mc2purchase::unlocked("unknown_pack", mission, table));
        const auto path = "data/missions/purchase" + std::string(mission < 10 ? "0" : "") + std::to_string(mission) + ".fit";
        CHECK(mc2purchase::missionNumber(path) == mission);
    }
    CHECK(mc2purchase::missionNumber("data/missions/purchase_all.fit") == 1);
    CHECK(mc2purchase::unlocked("hunter", mc2purchase::missionNumber("data/missions/purchaseKVe.fit"), table));
    CHECK(mc2purchase::unlocked("mw5_atlas", mc2purchase::missionNumber("purchaseKVe.fit"), table));
    CHECK(mc2purchase::missionNumber("purchase00.fit") == 0);
    CHECK(mc2purchase::missionNumber("purchase25.fit") == 0);
    CHECK_FALSE(mc2purchase::unlocked("hunter", 0, table));
    CHECK(mc2purchase::source("bt2018", "skin") == "bt2018");
    CHECK(mc2purchase::source("", "desertfox") == "desertfox");
    CHECK(mc2purchase::source("", "").empty());
}

TEST_CASE("purchase_catalog/1705 ammunition outside the author's list does not keep a named mech off the shelf") {
    CHECK(mc2purchase::partSellable(true, false));
    CHECK(mc2purchase::partSellable(false, true));   // AC Ammo, ST SRM Ammo: Bushwacker Prime, Hunchback HBK-4H
    CHECK_FALSE(mc2purchase::partSellable(false, false));   // a weapon the author left out still hides its mech
}

TEST_CASE("purchase_catalog/mission one and custom campaigns list every MW5 chassis") {
    FitIniFile file;
    REQUIRE(file.open((std::string(MC2_REPO_ROOT) + "/data/defs/purchase/unlocks.fit").c_str()) == NO_ERR);
    REQUIRE(file.seekBlock("Unlocks") == NO_ERR);
    std::vector<mc2purchase::Unlock> table;
    for (int i = 0; ; ++i) {
        char stem[256];
        long mission = 0;
        if (file.readIdString(("Unit" + std::to_string(i)).c_str(), stem, sizeof(stem)) != NO_ERR) break;
        REQUIRE(file.readIdLong(("Mission" + std::to_string(i)).c_str(), mission) == NO_ERR);
        table.push_back({stem, mission});
    }
    for (const auto* purchase : {"purchase01.fit", "purchase02.fit", "purchaseKVe.fit"}) {
        const int mission = mc2purchase::missionNumber(purchase);
        for (const auto& row : table)
            CHECK(mc2purchase::unlocked(row.chassis, mission, table) ==
                (row.chassis.substr(0, 4) == "mw5_" || mission >= row.mission));
        CHECK(mc2purchase::unlocked("mw5_future_chassis", mission, {}));
    }
}

TEST_CASE("purchase_catalog/vehicles have separate stable dropdowns") {
    const std::vector<mc2purchase::Item> items{{"", "Hunter", 25, true}, {"", "Atlas", 100},
        {"mw5-vehicles", "MW5 Scorpion", 25, true}, {"", "Vedette", 50, true}};
    const auto groups = mc2purchase::group(items, "");
    REQUIRE(groups.size() == 3);
    CHECK_FALSE(groups[0].vehicle);
    CHECK(groups[1].vehicle);
    CHECK(groups[1].items == std::vector<std::size_t>{3, 0});
    CHECK(groups[2].vehicle);
    CHECK(groups[2].source == "mw5-vehicles");
}

TEST_CASE("purchase_catalog/normal launch exposes installed mech sections") {
    const std::vector<mc2purchase::Item> items = {
        {"bt2018", "Marauder", 75}, {"", "Atlas", 100},
        {"bt2018", "Archer", 70}, {"omnitech", "Raven", 35},
        {"bt2018", "Black Knight", 75}};
    const auto groups = mc2purchase::group(items, "omnitech");
    REQUIRE(groups.size() == 3);
    CHECK(groups[0].source.empty());
    CHECK(groups[0].open);
    CHECK(groups[1].source == "bt2018");
    CHECK(groups[1].open);
    CHECK(groups[1].items == std::vector<std::size_t>{4, 0, 2});
    CHECK(groups[2].open);
    const auto stock = mc2purchase::group(items, "");
    CHECK(stock[0].open);
    CHECK(stock[1].open);
    CHECK(stock[2].open);
    CHECK(mc2purchase::group({}, "").empty());
}

TEST_CASE("purchase_catalog/large packs retain every variant and stable ties") {
    const std::vector<mc2purchase::Item> items(600, {"bt2018", "Marauder", 75});
    const auto groups = mc2purchase::group(items, "");
    REQUIRE(groups.size() == 1);
    REQUIRE(groups[0].items.size() == 600);
    for (std::size_t i = 0; i < 600; ++i) CHECK(groups[0].items[i] == i);
}

TEST_CASE("purchase categories filter by unit type and weight band") {
    using mc2purchase::Category;
    using mc2purchase::matchesCategory;
    CHECK(matchesCategory(Category::All, true, 5.f));
    CHECK(matchesCategory(Category::Mechs, false, 55.f));
    CHECK_FALSE(matchesCategory(Category::Mechs, true, 55.f));
    CHECK(matchesCategory(Category::Vehicles, true, 20.f));
    CHECK_FALSE(matchesCategory(Category::Vehicles, false, 20.f));
    CHECK(matchesCategory(Category::Light, false, 35.f));
    CHECK(matchesCategory(Category::Medium, false, 40.f));
    CHECK(matchesCategory(Category::Medium, false, 55.f));
    CHECK(matchesCategory(Category::Heavy, false, 60.f));
    CHECK(matchesCategory(Category::Heavy, false, 75.f));
    CHECK(matchesCategory(Category::Assault, false, 80.f));
    CHECK_FALSE(matchesCategory(Category::Assault, false, 75.f));
    // a vehicle is never in a mech weight band
    CHECK_FALSE(matchesCategory(Category::Light, true, 20.f));
    CHECK_FALSE(matchesCategory(Category::Assault, true, 90.f));
}

// Owner 11-29: the MCO/MC2X chassis unlock along the stock campaign by weight class (first stock light/medium mission 1, heavy 3, assault 4),
// and the purchase list shows only what can be bought now.
namespace {
mc2purchase::UnitTable shippedTable() {
    FitIniFile file;
    REQUIRE(file.open((std::string(MC2_REPO_ROOT) + "/data/defs/purchase/unlocks.fit").c_str()) == NO_ERR);
    mc2purchase::UnitTable table;
    const auto rows = [&](const char* block, const char* value, auto add) {
        REQUIRE(file.seekBlock(block) == NO_ERR);
        for (int i = 0; ; ++i) {
            char stem[256];
            long number = 0;
            if (file.readIdString(("Unit" + std::to_string(i)).c_str(), stem, sizeof(stem)) != NO_ERR) break;
            if (*value) REQUIRE(file.readIdLong((value + std::to_string(i)).c_str(), number) == NO_ERR);
            add(std::string(stem), number);
        }
    };
    rows("Unlocks", "Mission", [&](std::string s, long m) { table.unlocks.push_back({s, m}); });
    rows("Vehicles", "Icon", [&](std::string s, long i) { table.vehicles.push_back({s, i}); });
    rows("NotForSale", "", [&](std::string s, long) { table.notForSale.push_back(s); });
    return table;
}
}

TEST_CASE("purchase_catalog/compat chassis unlock by weight class along the stock campaign") {
    const auto table = shippedTable();
    const auto sold = [&](const char* chassis, int mission) { return mc2purchase::supplementalAvailable(chassis, true, mission, table.unlocks); };
    CHECK(sold("locust", 1));            // light, 20 t: first stock light chassis is sold at mission 1
    CHECK(sold("hunchbackiic", 1));      // medium, 50 t: mission 1
    CHECK_FALSE(sold("warhammer", 2));   // heavy, 70 t: stock's first heavy is mission 3
    CHECK(sold("warhammer", 3));
    CHECK_FALSE(sold("battlemaster", 3));   // assault, 85 t: mission 4
    CHECK(sold("battlemaster", 4));
    CHECK_FALSE(sold("direwolf", 1));
    CHECK(sold("BattleMaster", 24));     // chassis stems compare without case
    for (const auto& row : table.unlocks) CHECK(row.mission >= 1);
}

TEST_CASE("purchase_catalog/community campaign sells pack mechs only with Purchase All") {
    const auto table = shippedTable();
    CHECK_FALSE(mc2purchase::supplementalSold("atlas", true, 1, table.unlocks, false, false, false));    // Carver V mission 1: not the author's
    CHECK(mc2purchase::supplementalSold("atlas", true, 1, table.unlocks, false, true, false));           // Purchase All sells the packs
    CHECK_FALSE(mc2purchase::supplementalSold("atlas", true, 1, table.unlocks, false, true, true));      // OnlyThese keeps the author list
    CHECK_FALSE(mc2purchase::supplementalSold("battlemaster", true, 4, table.unlocks, false, false, false));   // a table unlock stays out of a community shop
    CHECK(mc2purchase::supplementalSold("hunchbackiic", true, 1, table.unlocks, true, false, false));    // stock campaign unchanged
    CHECK_FALSE(mc2purchase::supplementalSold("battlemaster", true, 3, table.unlocks, true, false, false));
    CHECK(mc2purchase::supplementalSold("battlemaster", true, 4, table.unlocks, true, false, false));
}

TEST_CASE("purchase_catalog/shop kind follows the running campaign's own file source") {
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / "code/logisticsdata_availability.cpp", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    REQUIRE_FALSE(text.empty());
    CHECK(text.find("LookupModOwner( ( campaignFile.empty()") != std::string::npos);
    CHECK(text.find("activeModId") == std::string::npos);
    CHECK(text.find("campaignFile.empty() ? purchaseFileName : campaignFile") != std::string::npos);   // solo: the purchase file names the source
    CHECK(text.find("GuiRuntime/PlayerFrontEnd.h") == std::string::npos);
}

TEST_CASE("purchase_catalog/list shows only units the player can buy now") {
    const auto table = shippedTable();
    const auto never = [&](const char* chassis) { return mc2purchase::neverSold(table, chassis); };
    for (const char* ship : {"fortress", "warship", "lion", "union", "overlord", "leopard", "jfbroadsword"}) { INFO(ship, " of ", table.notForSale.size()); CHECK(never(ship)); }
    CHECK_FALSE(never("warhammer"));
    // a dropship is never listed, even when every unit is made available; a locked mech is not listed; an unlocked one is
    CHECK_FALSE(mc2purchase::listed(true, never("fortress"), false, true, false));
    CHECK_FALSE(mc2purchase::listed(false, never("warhammer"), false, true, false));
    CHECK(mc2purchase::listed(true, never("warhammer"), false, false, false));
    // a vehicle needs the vehicle rule or the campaign's own purchase file
    CHECK_FALSE(mc2purchase::listed(true, false, true, false, false));
    CHECK(mc2purchase::listed(true, false, true, true, false));
    CHECK(mc2purchase::listed(true, false, true, false, true));
    // DEE's "mechs" that are vehicles carry the campaign's own icon cell
    const auto* shock = mc2purchase::tableVehicle(table, "ShockMaster");
    REQUIRE(shock);
    CHECK(shock->icon == 27);
    CHECK(mc2purchase::tableVehicle(table, "warhammer") == nullptr);
}

TEST_CASE("purchase_catalog/jevelin and javelin name one chassis") {
    // Stock unlocks.fit Unit174 and the buildings.csv row spell it "jevelin"; installed packs ship javelin.csv.
    const std::vector<mc2purchase::Unlock> table{{"jevelin", 1}};
    CHECK(mc2purchase::sameStem("jevelin", "javelin"));
    CHECK(mc2purchase::sameStem("Javelin", "JEVELIN"));
    CHECK_FALSE(mc2purchase::sameStem("jevelin", "jenner"));
    CHECK(mc2purchase::unlocked("javelin", 1, table));
    CHECK(mc2purchase::unlocked("jevelin", 1, table));
    CHECK_FALSE(mc2purchase::unlocked("javelin", 0, table));
    CHECK(mc2purchase::aliasChassisPath("data/objects/jevelin.csv") == "data/objects/javelin.csv");
    CHECK(mc2purchase::aliasChassisPath("data\\objects\\javelin.csv") == "data\\objects\\jevelin.csv");
    CHECK(mc2purchase::aliasChassisPath("jevelin.csv") == "javelin.csv");
    CHECK(mc2purchase::aliasChassisPath("data/objects/jenner.csv").empty());
}

TEST_CASE("purchase_catalog/a save that passed stock missions regains their bonus files once") {
    const auto exists = [](const std::string& p) { return p != "data/missions/PurBonus02.fit"; };   // mc2_02 awards none
    const std::vector<std::string> passed{"mc2_02", "mc2_11", "mc2_13.fit", "mc2_17", "carver_01"};
    const auto got = mc2purchase::missingBonusFiles(passed, {"data\\missions\\PURBONUS13.fit"}, "data/missions/", exists);
    CHECK(got == std::vector<std::string>{"data/missions/PurBonus11.fit", "data/missions/PurBonus17.fit"});   // 13 held, 02 absent, custom skipped
    CHECK(mc2purchase::missingBonusFiles({}, {}, "data/missions/", exists).empty());   // a new campaign has passed nothing
    const std::vector<std::string> twice{"mc2_11", "mc2_11", "mc2_17"};
    CHECK(mc2purchase::missingBonusFiles(twice, {}, "data/missions/", exists) == std::vector<std::string>{"data/missions/PurBonus11.fit", "data/missions/PurBonus17.fit"});   // listed twice, restored once
    CHECK(mc2purchase::bonusFileName("mc2_24") == "PurBonus24.fit");
    CHECK(mc2purchase::bonusFileName("mc2_x4").empty());
}

TEST_CASE("purchase_catalog/stock campaign mounts the chassis CSV of a compat mech that stock does not own") {
    const std::set<std::string> stock{"data/objects/atlas.csv", "data/objects/jevelin.csv"};
    const std::set<std::string> modelled{"anubis", "atlas", "javelin", "pilots"};
    const auto hasModel = [&](std::string_view stem) { return modelled.contains(std::string(stem)) && stem != "pilots"; };
    const auto inStock = [&](const std::string& key) { return stock.contains(key); };
    CHECK(mc2purchase::mountsCompatChassisCsv("data/objects/anubis.csv", hasModel, inStock));        // MC2X-only mech
    CHECK_FALSE(mc2purchase::mountsCompatChassisCsv("data/objects/atlas.csv", hasModel, inStock));   // stock chassis is never replaced
    CHECK_FALSE(mc2purchase::mountsCompatChassisCsv("data/objects/javelin.csv", hasModel, inStock)); // stock owns it as jevelin
    CHECK_FALSE(mc2purchase::mountsCompatChassisCsv("data/objects/pilots.csv", hasModel, inStock));  // no model: not a mech
    CHECK_FALSE(mc2purchase::mountsCompatChassisCsv("data/tgl/anubis.ini", hasModel, inStock));
    CHECK(mc2purchase::objectCsvStem("data/objects/anubis.csv") == "anubis");
    CHECK(mc2purchase::objectCsvStem("data/objects/sub/anubis.csv").empty());
}

TEST_CASE("purchase_catalog/compat mechs join the stock table once, alias spellings included") {
    const auto got = mc2purchase::compatOnlyStems({"anubis", "atlas", "javelin", "anubis", "bloodasp"}, {"atlas", "jevelin"});
    CHECK(got == std::vector<std::string>{"anubis", "bloodasp"});
    CHECK(mc2purchase::compatOnlyStems({}, {"atlas"}).empty());
}

TEST_CASE("purchase_catalog/remastered buildings mount only from the Graphics switch or a picker selection (MODDING-14)") {
    using mc2purchase::mountInstalledPack;
    // OFF and not selected: never mounted, stock or under a campaign mod (installed alone is not enough).
    CHECK_FALSE(mountInstalledPack("remastered-buildings", true, "", false));
    CHECK_FALSE(mountInstalledPack("remastered-buildings", false, "", false));
    // The switch mounts it; so does an explicit picker selection.
    CHECK(mountInstalledPack("remastered-buildings", true, "", true));
    CHECK(mountInstalledPack("remastered-buildings", false, "", true));
    CHECK(mountInstalledPack("remastered-buildings", true, "bt2018_mechs, remastered-buildings", false));
    CHECK(mountInstalledPack("remastered-trees", true, "", false));   // the tree rows decide at mission load, not the mount
    // Every other pack keeps the old rule.
    CHECK(mountInstalledPack("sample_variant", false, "", false));
    CHECK_FALSE(mountInstalledPack("sample_variant", true, "", true));
    CHECK(mountInstalledPack("sample_variant", true, "sample_variant", false));
    // The model-override mount order sees the same selection, lowest priority last, never twice.
    CHECK(mc2purchase::selectedDepsWithOptions("", false).empty());
    CHECK(mc2purchase::selectedDepsWithOptions("", true) == "remastered-buildings");
    CHECK(mc2purchase::selectedDepsWithOptions("addon_a;addon_b", true) == "addon_a;addon_b,remastered-buildings");
    CHECK(mc2purchase::selectedDepsWithOptions("remastered-buildings", true) == "remastered-buildings");
    CHECK(mc2purchase::selectedDepsWithOptions("addon_a", false) == "addon_a");
}

// 1004: a list of catalog parts that outlives the catalog. ComponentIconListBox needs the front end to run, so the order of its two steps is
// read from the source: the comparison stands before the early return, and the drop of the catalog raises the number before it clears.
TEST_CASE("purchase_catalog/1004 the part list compares the catalog number before it keeps its rows") {
    const auto read = [](const char* path) {
        std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto list = read("code/componentlistbox.cpp");
    const auto body = list.find("void ComponentIconListBox::setType(");
    REQUIRE(body != std::string::npos);
    const auto compare = list.find("catalogGeneration != LogisticsData::catalogGeneration()", body);
    const auto early = list.find("newType == type && itemCount", body);
    REQUIRE(compare != std::string::npos);
    REQUIRE(early != std::string::npos);
    CHECK(compare < early);
    CHECK(list.find("masterComponentList.clear();", compare) < early);

    const auto save = read("code/logisticsdata_save.cpp");
    const auto drop = save.find("void LogisticsData::reloadForModLayers()");
    REQUIRE(drop != std::string::npos);
    CHECK(save.find("++s_catalogGeneration;", drop) < save.find("components.clear();", drop));
}

TEST_CASE("purchase_catalog/1004 a new campaign compares the shop after its rules are published and before its roster is made") {
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / "code/logisticsdata.cpp", std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>(in), {});
    const auto publish = text.find("mc2::rules::publish( campaignRules );");
    const auto compare = text.find("catalogNeedsRebuild( catalogBuild, purchaseAllNow() )");
    REQUIRE(publish != std::string::npos);
    REQUIRE(compare != std::string::npos);
    CHECK(publish < compare);
    CHECK(compare < text.find("resetCampaignRoster();", publish));
    CHECK(text.find("reloadForModLayers();", compare) < text.find("missionInfo->init( file )", compare));
}

TEST_CASE("purchase_catalog/1004 another Purchase All needs another catalog only when a kit mech comes or goes") {
    using mc2::inventory_restore::CatalogBuild;
    using mc2::inventory_restore::catalogNeedsRebuild;
    CHECK_FALSE(catalogNeedsRebuild({}, false));
    CHECK_FALSE(catalogNeedsRebuild({}, true));   // no kit: nothing to add
    CHECK(catalogNeedsRebuild({.leftOut = true}, true));
    CHECK_FALSE(catalogNeedsRebuild({.leftOut = true}, false));
    CHECK(catalogNeedsRebuild({.purchaseAll = true, .addedByPurchaseAll = true}, false));
    CHECK_FALSE(catalogNeedsRebuild({.purchaseAll = true, .addedByPurchaseAll = true}, true));
    CHECK_FALSE(catalogNeedsRebuild({.purchaseAll = true}, false));
}

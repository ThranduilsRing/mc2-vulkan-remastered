// tests/unit/test_foot_infantry_seam.cpp
// Foot infantry from an old save: kept in the file, never shown, piloted or deployed. LogisticsData::footHidden, getInventory, the
// loadMech tail, the load count line and the inventory save loop compile verbatim from code/logisticsdata_inventory.cpp and
// code/logisticsdata_save.cpp by the mc2_height_slice step in CMakeLists.txt (regenerated on source change). The doubles supply
// only the logistics inventory: no engine objects, no live play.

#include "doctest.h"

#include <algorithm>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <format>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "economy_rules.h"
#include "mc2str.h"

namespace {

std::vector<std::string> logged;
#define MC2_LOG(category, level, text, ...) logged.push_back(std::format(text, __VA_ARGS__))

struct LogisticsVariant {
    struct Chassis {
        bool foot = false;
        bool vehicle = false;
        bool isFoot() const { return foot; }
        bool isVehicle() const { return vehicle; }
    } chassis;
    bool sold = false;   // the campaign's purchase files list it
    const Chassis* getChassis() const { return &chassis; }
};
struct LogisticsPilot {
    std::string file;
    bool used = false;
    bool isUsed() const { return used; }
    bool dead = false;
    bool isDead() const { return dead; }
    const std::string& getFileName() const { return file; }
};
struct FitIniFile { std::vector<const LogisticsVariant*> written; std::vector<std::string> pilotKeys; };   // pilotKeys: the Pilot key each unit wrote (empty: none)
struct LogisticsMech {
    LogisticsVariant* variant = nullptr;
    LogisticsPilot* pilot = nullptr;
    std::string keptPilotKey;
    int forceGroup = 0;
    LogisticsVariant* getVariant() const { return variant; }
    LogisticsPilot* getPilot() { return pilot; }
    const std::string& getKeptPilotKey() const { return keptPilotKey; }
    void setPilot(LogisticsPilot* p) { pilot = p; if (p) p->used = true; }
    void setForceGroup(int g) { forceGroup = g; }
    void setColors(unsigned long, unsigned long, unsigned long) {}
    int getForceGroup() const { return forceGroup; }
    void keepPilotKey(std::string key) { keptPilotKey = std::move(key); }
    void save(FitIniFile& file, int) const { file.written.push_back(variant); file.pilotKeys.push_back(pilot ? pilot->file : keptPilotKey); }   // LogisticsMech::save writes the pilot's file name, else the kept key
};

struct LogisticsData {
    using MechList = std::vector<LogisticsMech*>;
    std::vector<std::unique_ptr<LogisticsMech>> inventory;
    std::vector<LogisticsPilot> pilots{{"pmwolf"}, {"pmhawk"}};   // the roster's pilots, by profile file name
    bool campaignSells(const LogisticsVariant* pVar) const { return pVar->sold; }
    bool footHidden(const LogisticsVariant* pVar) const;
    bool isVehicleUnit(LogisticsMech* pMech) { return pMech && pMech->getVariant() && pMech->getVariant()->getChassis()->isVehicle(); }
    MechList getInventory() {
        MechList snapshot;
#include "foot_inventory_view.inc"
        return snapshot;
    }
    // loadMech from the push onto the inventory to the pilot loop (all verbatim): a shown unit with a Pilot key takes the pilot of that
    // name that no unit holds, and the next force group slot.
    std::expected<void, long> loadMech(LogisticsVariant* variant, std::optional<std::string> pilotKey, int& count) {
        auto mech = std::make_unique<LogisticsMech>();
        mech->variant = variant;
        LogisticsMech* pMech = mech.get();
#include "foot_load_mech.inc"
        if ( pilotKey )
        {
            if ( false ) {}
#include "foot_pilot_loop.inc"
        }
        return {};
    }
    std::expected<void, long> loadMech(LogisticsVariant* variant, bool hasPilotKey, int& count) {
        return loadMech(variant, hasPilotKey ? std::optional<std::string>("pmwolf") : std::nullopt, count);
    }
    void loadReport() {
#include "foot_load_report.inc"
    }
    static constexpr int BAD_WRITE_ERR = -1;
    bool saveExtra(FitIniFile&) { return true; }   // the campaign extension block has its own test
    int save(FitIniFile& file) {
#include "foot_save_inventory.inc"
        return 0;
    }
    // addMechToInventory's tail (verbatim): a unit recovered in a mission or authored into a quickstart mission joins the force group with its pilot.
    void addRecovered(LogisticsVariant* pVar, int addToForceGroup, LogisticsPilot* pPilot) {
        auto mech = std::make_unique<LogisticsMech>();
        mech->variant = pVar;
        LogisticsMech* pMech = mech.get();
        inventory.push_back(std::move(mech));
        const unsigned long baseColor = 0, highlight1 = 0, highlight2 = 0;
#include "foot_add_inventory.inc"
    }
    // The load's pre-stockpile migration (verbatim): a vehicle outside the force group moves to the stockpile.
    struct Rules { bool purchaseVehicles = false; } rulesValue;
    const Rules& rules() const { return rulesValue; }
    std::vector<const LogisticsVariant*> stocked;
    void stockVehicle(LogisticsVariant* v) { stocked.push_back(v); }
    void migrate(bool stockpileBlockPresent) {
#include "foot_migration.inc"
    }
};

#include "foot_hidden.inc"

}

// The real campaignSells (the campaign's purchase files and its cache key), over a purchase-file store the test switches by campaign.
namespace sells {
constexpr long NO_ERR = 0;
std::map<std::string, std::map<std::string, std::vector<std::string>>> store;   // campaign -> purchase file path -> [Mechs] stems
std::string mounted;                                                           // the campaign whose data the virtual file system serves
struct FitIniFile {
    const std::vector<std::string>* mechs = nullptr;
    long open(const char* path) {
        const auto& files = store[mounted];
        const auto at = files.find(path);
        if (at == files.end()) return -1;
        mechs = &at->second;
        return NO_ERR;
    }
    long seekBlock(const char* block) { return std::string(block) == "Mechs" && mechs ? NO_ERR : -1; }
    long readIdString(const char* key, char* out, long size) {
        const long n = std::atol(std::string(key).substr(4).c_str());
        if (!mechs || n >= static_cast<long>(mechs->size())) return -1;
        std::snprintf(out, static_cast<size_t>(size), "%s", (*mechs)[static_cast<size_t>(n)].c_str());
        return NO_ERR;
    }
};
struct MissionInfo {
    std::string campaign;
    std::vector<std::string> paths, granted;
    const std::string& getCampaignName() const { return campaign; }
    long getAllPurchaseFiles(const char** list, long& maxCount) { maxCount = static_cast<long>(paths.size()); for (size_t i = 0; i < paths.size(); ++i) list[i] = paths[i].c_str(); return 0; }
    int getAdditionalPurachaseFiles(const char** list, long& maxCount) {
        if (list && maxCount >= static_cast<long>(granted.size()))
            for (size_t i = 0; i < granted.size(); ++i) list[i] = granted[i].c_str();
        maxCount = static_cast<long>(granted.size());
        return static_cast<int>(granted.size());
    }
};
struct LogisticsVariant { std::string file; const std::string& getFileName() const { return file; } };
struct LogisticsData {
    std::unique_ptr<MissionInfo> missionInfo;
    mutable std::string campaignSoldKey;
    mutable std::set<std::string> campaignSoldStems;
    bool campaignSells(const LogisticsVariant* pVar) const;
    // What every rebuild of missionInfo does (logisticsdata_init.cpp, logisticsdata_save.cpp reloadForModLayers): a new missionInfo and a cleared cache.
    void rebuild(const std::string& campaign) {
        missionInfo = std::make_unique<MissionInfo>();
        campaignSoldKey.clear(); campaignSoldStems.clear();
        missionInfo->campaign = campaign;
        missionInfo->paths = {"data/campaign/purchase.fit"};   // TangoMaster and MC2X-TCE list the same path
        mounted = campaign;
    }
};
#include "foot_campaign_sells.inc"
}

TEST_CASE("foot infantry seam: TangoMaster then MC2X-TCE, and the other way round, show the same infantry as each campaign alone (the real campaignSells)") {
    using sells::store; using sells::mounted;
    using SellsData = sells::LogisticsData; using Variant = sells::LogisticsVariant;
    store.clear();
    store["TangoMaster"]["data/campaign/purchase.fit"] = {"bushwacker", "lrmcarrier"};
    store["MC2X-TCE"]["data/campaign/purchase.fit"] = {"bushwacker", "elemental", "trooper"};
    const Variant elemental{"data/objects/Elemental.csv"}, trooper{"data/objects/trooper.csv"}, bushwacker{"data/objects/bushwacker.csv"};
    struct Seen { bool elemental, trooper, bushwacker; };
    const auto seen = [&](SellsData& data) { return Seen{data.campaignSells(&elemental), data.campaignSells(&trooper), data.campaignSells(&bushwacker)}; };
    SellsData alone;
    alone.rebuild("TangoMaster"); const Seen tangoAlone = seen(alone);
    alone.rebuild("MC2X-TCE"); const Seen tceAlone = seen(alone);
    CHECK_FALSE(tangoAlone.elemental);
    CHECK(tceAlone.elemental);
    CHECK(tceAlone.trooper);
    for (const char* first : {"TangoMaster", "MC2X-TCE"}) {
        const std::string second = std::string(first) == "TangoMaster" ? "MC2X-TCE" : "TangoMaster";
        CAPTURE(first);
        SellsData data;
        data.rebuild(first); seen(data);                                  // the first campaign is played, its cache filled
        data.rebuild(second);
        const Seen after = seen(data);
        const Seen want = second == "TangoMaster" ? tangoAlone : tceAlone;
        CHECK(after.elemental == want.elemental);
        CHECK(after.trooper == want.trooper);
        CHECK(after.bushwacker == want.bushwacker);
    }
    // Without the reset in a rebuild the answer of the first campaign would stay for the second only if the key matched; the key names the campaign too.
    SellsData switched;
    switched.rebuild("TangoMaster"); seen(switched);
    switched.missionInfo->campaign = "MC2X-TCE"; mounted = "MC2X-TCE";   // no clear(): only the key tells the campaigns apart
    const Seen viaKey = seen(switched);
    CHECK(viaKey.elemental == tceAlone.elemental);
    CHECK(viaKey.trooper == tceAlone.trooper);
    // The same campaign name with its layers changed under it (a mod toggled): the rebuild's reset makes the cache read the new files.
    SellsData layers;
    layers.rebuild("MC2X-TCE"); CHECK(seen(layers).elemental);
    store["MC2X-TCE"]["data/campaign/purchase.fit"] = {"bushwacker"};
    CHECK(seen(layers).elemental);                                           // no rebuild: the cache is kept by design
    layers.rebuild("MC2X-TCE");
    CHECK_FALSE(seen(layers).elemental);
}

TEST_CASE("foot infantry seam: a pilot a unit already holds is not given a second time (the real pilot loop)") {
    LogisticsVariant tank, tank2;   // shown units
    LogisticsData data;
    int count = 0;
    CHECK(data.loadMech(&tank, std::string("pmwolf"), count).has_value());
    CHECK(data.loadMech(&tank2, std::string("PMWOLF"), count).has_value());   // the same pilot named again (a file's keys match without case)
    REQUIRE(data.inventory.size() == 2);
    CHECK(data.inventory[0]->pilot == &data.pilots[0]);
    CHECK(data.inventory[0]->forceGroup == 1);
    CHECK(data.inventory[1]->pilot == nullptr);                                 // one holder only
    CHECK(data.inventory[1]->forceGroup == 0);
    CHECK(count == 1);
    CHECK(data.loadMech(&tank2, std::string("pmhawk"), count).has_value());
    CHECK(data.inventory[2]->pilot == &data.pilots[1]);
    CHECK(count == 2);
}

TEST_CASE("foot infantry seam: a deployed mech keeps its pilot when a hidden infantry unit names the same one") {
    LogisticsVariant infantry; infantry.chassis.foot = true;
    LogisticsVariant mech;
    LogisticsData first;
    int count = 0;
    CHECK(first.loadMech(&infantry, std::string("pmwolf"), count).has_value());   // hidden: keeps the key, holds no pilot
    CHECK(first.loadMech(&mech, std::string("pmwolf"), count).has_value());       // the free pilot goes to the mech
    REQUIRE(first.inventory[1]->pilot != nullptr);
    FitIniFile saved;
    first.save(saved);
    REQUIRE(saved.pilotKeys.size() == 2);
    CHECK(saved.pilotKeys[0].empty());                                            // the hidden unit gives the key up: one holder in the file
    CHECK(saved.pilotKeys[1] == "pmwolf");
    // The next load, with the infantry visible and first in the file (the reward sells it), still leaves the pilot with the mech.
    infantry.sold = true;
    LogisticsData second;
    count = 0;
    CHECK(second.loadMech(&infantry, saved.pilotKeys[0].empty() ? std::nullopt : std::optional<std::string>(saved.pilotKeys[0]), count).has_value());
    CHECK(second.loadMech(&mech, saved.pilotKeys[1], count).has_value());
    CHECK(second.inventory[0]->pilot == nullptr);
    CHECK(second.inventory[1]->pilot == &second.pilots[0]);
    CHECK(second.inventory[1]->forceGroup == 1);
}

TEST_CASE("foot infantry seam: a hidden vehicle infantry unit keeps its pilot key next to a deployed vehicle holding the shared vehicle pilot") {
    LogisticsVariant infantry; infantry.chassis.foot = true; infantry.chassis.vehicle = true;
    LogisticsVariant apc; apc.chassis.vehicle = true;
    LogisticsPilot scout{"pmwscout"};
    LogisticsData data;
    int count = 0;
    CHECK(data.loadMech(&infantry, std::string("pmwscout"), count).has_value());   // an old save: the deployed infantry wrote the shared vehicle pilot
    CHECK(data.loadMech(&apc, std::nullopt, count).has_value());
    data.inventory[1]->setPilot(&scout);                                            // the game gives every deployed vehicle PMWScout
    FitIniFile saved;
    data.save(saved);
    REQUIRE(saved.pilotKeys.size() == 2);
    CHECK(saved.pilotKeys[0] == "pmwscout");                                        // not dropped: the vehicle is no second holder in the file
    CHECK(saved.pilotKeys[1] == "pmwscout");
}

TEST_CASE("foot infantry seam: a save with 8 infantry keeps all 8 in the file and lists, pilots and deploys none of them") {
    LogisticsVariant infantry; infantry.chassis.foot = true;
    LogisticsVariant poweredArmor; poweredArmor.chassis.foot = true;
    LogisticsVariant lrmCarrier;
    LogisticsData data;
    int count = 0;
    for (int i = 0; i < 8; ++i)
        CHECK(data.loadMech(i % 2 ? &poweredArmor : &infantry, i == 0, count).has_value());   // the first was deployed (a Pilot key)
    CHECK(data.loadMech(&lrmCarrier, true, count).has_value());
    logged.clear();
    data.loadReport();
    REQUIRE(logged.size() == 1);
    CHECK(logged[0] == "logistics: 8 foot infantry kept in the save, not shown or deployable");
    // Storage, deployment and the drop weight read getInventory: the LRM Carrier only, in force group slot 1.
    const auto shown = data.getInventory();
    REQUIRE(shown.size() == 1);
    CHECK(shown[0]->getVariant() == &lrmCarrier);
    CHECK(shown[0]->forceGroup == 1);
    for (const auto& mech : data.inventory)
        if (mech->getVariant() != &lrmCarrier) {
            CHECK(mech->pilot == nullptr);
            CHECK(mech->forceGroup == 0);
        }
    // Saved again: all 9 still in the file.
    FitIniFile file;
    data.save(file);
    CHECK(file.written.size() == 9);
    CHECK(std::ranges::count(file.written, &lrmCarrier) == 1);
}

TEST_CASE("foot infantry seam: a deployed hidden infantry unit keeps its pilot key, so a save, load and save writes the same file") {
    LogisticsVariant infantry; infantry.chassis.foot = true;
    LogisticsData first, second;
    int count = 0;
    CHECK(first.loadMech(&infantry, true, count).has_value());    // deployed with a pilot in the file, hidden by this campaign
    CHECK(first.loadMech(&infantry, false, count).has_value());   // one without
    FitIniFile saved;
    first.save(saved);
    REQUIRE(saved.pilotKeys.size() == 2);
    CHECK(saved.pilotKeys[0] == "pmwolf");                         // the key survives the load
    CHECK(saved.pilotKeys[1].empty());
    count = 0;
    CHECK(second.loadMech(&infantry, !saved.pilotKeys[0].empty(), count).has_value());
    CHECK(second.loadMech(&infantry, !saved.pilotKeys[1].empty(), count).has_value());
    FitIniFile again;
    second.save(again);
    CHECK(again.pilotKeys == saved.pilotKeys);
    CHECK(again.written == saved.written);
    CHECK(count == 0);                                             // neither took a force group slot
}

TEST_CASE("foot infantry seam: a unit shown since the load (a reward sells it) writes no stale pilot key") {
    LogisticsVariant infantry; infantry.chassis.foot = true;
    LogisticsData data;
    int count = 0;
    CHECK(data.loadMech(&infantry, true, count).has_value());     // hidden at load, key kept
    infantry.sold = true;                                          // a reward's purchase file now sells it
    FitIniFile saved;
    data.save(saved);
    REQUIRE(saved.pilotKeys.size() == 1);
    CHECK(saved.pilotKeys[0].empty());                             // no second holder of that pilot after the next load
}

TEST_CASE("foot infantry seam: a campaign that sells its infantry shows it as before") {
    LogisticsVariant infantry; infantry.chassis.foot = true; infantry.sold = true;
    LogisticsData data;
    int count = 0;
    CHECK(data.loadMech(&infantry, true, count).has_value());
    logged.clear();
    data.loadReport();
    CHECK(logged.empty());
    REQUIRE(data.getInventory().size() == 1);
    CHECK(data.inventory[0]->forceGroup == 1);
    CHECK_FALSE(data.footHidden(nullptr));
}

TEST_CASE("foot infantry seam: the campaign-sells cache is keyed on the campaign, not on the purchase file names alone, and every rebuild of missionInfo clears it") {
    // TangoMaster and MC2X-TCE list identical purchase paths but sell different chassis; a key of names alone carries the first
    // campaign's exclusions into the second (Elementals hidden, then lost from the load).
    std::ifstream in(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "code" / "logisticsdata_inventory.cpp", std::ios::binary);
    REQUIRE(in.good());
    const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto at = src.find("bool LogisticsData::campaignSells(");
    REQUIRE(at != std::string::npos);
    const std::string body = src.substr(at, src.find("bool LogisticsData::footHidden(") - at);
    CHECK(body.find("std::string key = missionInfo->getCampaignName()") != std::string::npos);
    CHECK(body.find("missionInfo.get()") == std::string::npos);   // never a pointer: a freed one is reused; logisticsdata_save/init clear the cache at each rebuild
}

TEST_CASE("foot infantry seam: an old save without the stockpile block keeps a deployed hidden vehicle infantry entry and its Pilot key through save, load, save") {
    LogisticsVariant infantry; infantry.chassis.foot = true; infantry.chassis.vehicle = true;   // hidden: the campaign does not sell it
    LogisticsVariant apc; apc.chassis.vehicle = true;                                           // a salvaged vehicle the migration still moves
    LogisticsData first, second;
    int count = 0;
    CHECK(first.loadMech(&infantry, std::string("pmwscout"), count).has_value());   // deployed in the old save, so it has a Pilot key
    CHECK(first.loadMech(&apc, std::nullopt, count).has_value());
    first.migrate(false);
    CHECK(first.stocked == std::vector<const LogisticsVariant*>{&apc});             // the salvaged vehicle moved, the infantry did not
    FitIniFile saved;
    first.save(saved);
    REQUIRE(saved.written.size() == 1);
    CHECK(saved.written[0] == &infantry);
    CHECK(saved.pilotKeys[0] == "pmwscout");                                        // the entry and its Pilot key stay as loaded
    count = 0;
    CHECK(second.loadMech(&infantry, !saved.pilotKeys[0].empty() ? std::optional<std::string>(saved.pilotKeys[0]) : std::nullopt, count).has_value());
    second.migrate(true);                                                           // the re-save carries the block
    FitIniFile again;
    second.save(again);
    CHECK(again.written == saved.written);
    CHECK(again.pilotKeys == saved.pilotKeys);
}

TEST_CASE("foot infantry seam: a hidden foot unit recovered in a mission or authored into a mission takes no force group and no pilot, and its Pilot key is kept") {
    LogisticsVariant elemental; elemental.chassis.foot = true;   // a mech-chassis foot unit (an MCO Elemental) the campaign does not sell
    LogisticsVariant hawk; hawk.sold = true;
    LogisticsPilot pilot{"pmwscout"}, other{"pmwolf"};
    LogisticsData data;
    data.addRecovered(&elemental, 3, &pilot);
    data.addRecovered(&hawk, 4, &other);
    REQUIRE(data.inventory.size() == 2);
    CHECK(data.inventory[0]->getForceGroup() == 0);              // not in the lance the next mission would drop
    CHECK(data.inventory[0]->getPilot() == nullptr);
    CHECK_FALSE(pilot.used);                                      // the pilot stays free for the roster
    CHECK(data.inventory[0]->getKeptPilotKey() == "pmwscout");    // and the save still writes the key
    CHECK(data.inventory[1]->getForceGroup() == 4);               // a shown unit joins as before
    CHECK(data.inventory[1]->getPilot() == &other);
    CHECK(data.getInventory().size() == 1);
    FitIniFile saved;
    data.save(saved);
    CHECK(saved.pilotKeys[0] == "pmwscout");
}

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
#include <optional>
#include <string>
#include <vector>

#include "economy_rules.h"

namespace {

std::vector<std::string> logged;
#define MC2_LOG(category, level, text, ...) logged.push_back(std::format(text, __VA_ARGS__))

struct LogisticsVariant {
    struct Chassis {
        bool foot = false;
        bool isFoot() const { return foot; }
    } chassis;
    bool sold = false;   // the campaign's purchase files list it
    const Chassis* getChassis() const { return &chassis; }
};
struct LogisticsPilot {};
struct FitIniFile { std::vector<const LogisticsVariant*> written; };
struct LogisticsMech {
    LogisticsVariant* variant = nullptr;
    LogisticsPilot* pilot = nullptr;
    int forceGroup = 0;
    LogisticsVariant* getVariant() const { return variant; }
    void setPilot(LogisticsPilot* p) { pilot = p; }
    void setForceGroup(int g) { forceGroup = g; }
    void save(FitIniFile& file, int) const { file.written.push_back(variant); }
};

struct LogisticsData {
    using MechList = std::vector<LogisticsMech*>;
    std::vector<std::unique_ptr<LogisticsMech>> inventory;
    LogisticsPilot pilot;
    bool campaignSells(const LogisticsVariant* pVar) const { return pVar->sold; }
    bool footHidden(const LogisticsVariant* pVar) const;
    MechList getInventory() {
        MechList snapshot;
#include "foot_inventory_view.inc"
        return snapshot;
    }
    // loadMech from the push onto the inventory; a shown unit with a Pilot key takes a pilot and the next force group slot.
    std::expected<void, long> loadMech(LogisticsVariant* variant, bool hasPilotKey, int& count) {
        auto mech = std::make_unique<LogisticsMech>();
        mech->variant = variant;
        LogisticsMech* pMech = mech.get();
        const std::optional<std::string> pilotKey = hasPilotKey ? std::optional<std::string>("pmwolf") : std::nullopt;
#include "foot_load_mech.inc"
        if ( pilotKey )
        {
            pMech->setPilot(&pilot);
            if (++count > -1 && count < 13) pMech->setForceGroup(count);
        }
        return {};
    }
    void loadReport() {
#include "foot_load_report.inc"
    }
    void save(FitIniFile& file) {
#include "foot_save_inventory.inc"
    }
};

#include "foot_hidden.inc"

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

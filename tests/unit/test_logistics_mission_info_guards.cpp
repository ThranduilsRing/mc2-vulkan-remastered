// A campaign file with no usable group (GroupCount < 1, no CampaignName) is rejected by LogisticsMissionInfo::init, and a missing or
// out-of-range stage answers empty from the accessors instead of indexing a null groups array.
#include "doctest.h"

#define private public
#include "logisticsmissioninfo.h"
#undef private
#include "inifile.h"
#include "paths.h"

#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>

namespace {

std::string writeFit(const char* name, const char* body) {
    const std::string path = std::string(name) + ".fit";
    std::ofstream out(path, std::ios::binary);
    out << "FITini\r\n" << body;
    return path;
}

bool initFrom(LogisticsMissionInfo& info, const char* name, const char* body) {
    const std::string path = writeFit(name, body);
    FitIniFile file;
    REQUIRE(file.open(path.c_str()) == NO_ERR);
    const bool ok = info.init(file).has_value();
    file.close();
    std::remove(path.c_str());
    return ok;
}

}

TEST_CASE("campaign init: GroupCount 0 and a missing CampaignName are rejected") {
    LogisticsMissionInfo zero;
    CHECK_FALSE(initFrom(zero, "lmi_guard_zero", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 0\r\n"));
    CHECK(zero.groupCount == 0);

    LogisticsMissionInfo unnamed;
    CHECK_FALSE(initFrom(unnamed, "lmi_guard_unnamed", "[Campaign]\r\nl GroupCount = 1\r\n"));
}

TEST_CASE("campaign init: GroupCount is bounded (1 loads, 2000000000 and cap+1 are rejected, not allocated)") {
    LogisticsMissionInfo one;
    CHECK(initFrom(one, "lmi_guard_one", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 1\r\n[Group0]\r\nl MissionCount = 0\r\nl Tune = 0\r\n"));
    LogisticsMissionInfo huge;
    CHECK_FALSE(initFrom(huge, "lmi_guard_huge", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 2000000000\r\nl CBills = 0\r\n"));
    CHECK(huge.groupCount == 0);
    LogisticsMissionInfo over;
    CHECK_FALSE(initFrom(over, "lmi_guard_over", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 4097\r\nl CBills = 0\r\n"));
    LogisticsMissionInfo atCap;   // readIdLong misses a block's last line, hence the filler keys; the cap itself passes the count check (its missing group blocks are skipped)
    initFrom(atCap, "lmi_guard_cap", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 4096\r\nl CBills = 0\r\n");
    CHECK(atCap.groupCount == 4096);
}

TEST_CASE("campaign init: a MissionCount beyond the cap is rejected") {
    LogisticsMissionInfo info;
    CHECK_FALSE(initFrom(info, "lmi_guard_mc", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 1\r\n[Group0]\r\nl MissionCount = 2000000000\r\nl Tune = 0\r\n"));
    CHECK(info.groupCount == 0);
}

TEST_CASE("campaign accessors with no groups answer empty") {
    LogisticsMissionInfo info;
    const char* names[4];
    int count = 4;
    CHECK(info.getAvailableMissions(names, count) == 0);
    CHECK(count == 0);
    count = 4;
    CHECK(info.getCurrentMissions(names, count) == 0);
    CHECK(count == 0);
    CHECK(info.getCurrentPurchaseFile().empty());
    CHECK_FALSE(info.setNextMission("m0101").has_value());

    info.currentStage = 5;   // out of range for groupCount 0
    count = 4;
    CHECK(info.getAvailableMissions(names, count) == 0);
    CHECK(info.getCurrentPurchaseFile().empty());
    CHECK_FALSE(info.setNextMission("m0101").has_value());
}

TEST_CASE("campaign results use the completed mission's salvage and pilot review settings") {
    LogisticsMissionInfo info;
    info.groupCount = 1;
    info.groups = std::make_unique<LogisticsMissionInfo::MissionGroup[]>(1);
    auto& group = info.groups[0];
    group.numberToBeCompleted = 3;
    for (const char* name : {"first", "chosen", "last"}) {
        auto mission = std::make_unique<LogisticsMissionInfo::MissionInfo>();
        mission->fileName = name;
        mission->mandatory = true;
        group.infos.push_back(std::move(mission));
    }
    group.infos[1]->playSalvage = true;
    group.infos[1]->playPilotPromotion = true;
    group.infos[2]->playSalvage = false;
    group.infos[2]->playPilotPromotion = false;
    info.currentMission = 1;
    info.currentMissionName = "chosen";

    info.setMissionComplete();

    CHECK(info.currentMission == 0);
    CHECK(info.getLastMission() == "chosen");
    CHECK_FALSE(info.skipSalvageScreen());
    CHECK_FALSE(info.skipPilotReview());
}

TEST_CASE("solo mission loads the player's lance: logistics is played, not quickstarted") {
    // beginMission takes MISSION_LOAD_SP_QUICKSTART (the mission's authored default lance) when skipLogistics() is true,
    // ignoring what the player picked in the mech bay and pilot screens. A solo mission must therefore not skip logistics.
    const std::string path = writeFit("lmi_solo_mission",
        "[MissionSettings]\r\nst MissionName = \"Honor Guard\"\r\nst Blurb2 = \"b\"\r\nf DropWeightLimit = 200\r\n");
    char saved[80];
    std::snprintf(saved, sizeof saved, "%s", missionPath);
    missionPath[0] = '\0';

    LogisticsMissionInfo info;
    info.setSingleMission("lmi_solo_mission");
    CHECK(info.isSingleMission());
    CHECK_FALSE(info.skipLogistics());

    std::snprintf(missionPath, sizeof saved, "%s", saved);
    std::remove(path.c_str());
}

// Item 1060: the career's home campaign (the shipped data/campaign/mc2career.fit): its first slot takes one map after the other.
namespace {
struct HomeCampaign {
    std::string oldMissionPath = missionPath;
    LogisticsMissionInfo info;
    HomeCampaign() {
        missionPath[0] = 0;
        std::ifstream in(std::string(MC2_REPO_ROOT) + "/data/campaign/mc2career.fit", std::ios::binary);
        REQUIRE(in.good());
        std::ofstream("mc2career.fit", std::ios::binary) << in.rdbuf();
        for (const char* map : {"e3demo", "tut_01", "hc_a", "hc_b", "mc2_08"})
            writeFit(map, "[MissionSettings]\r\nst MissionName = \"map\"\r\nst Blurb2 = \"go\"\r\nl ResourcePoints = 1200\r\n"
                          "l AdditionalCBills = 350000\r\nf DropWeightLimit = 180\r\nl Pad = 0\r\nFITend\r\n");
        writeFit("PurBonus08", "[Bonus]\r\nl Count = 0\r\nFITend\r\n");
        FitIniFile file;
        REQUIRE(file.open("mc2career.fit") == NO_ERR);
        REQUIRE(info.init(file).has_value());
        file.close();
    }
    ~HomeCampaign() {
        std::snprintf(missionPath, 80, "%s", oldMissionPath.c_str());
        for (const char* f : {"mc2career.fit", "e3demo.fit", "tut_01.fit", "hc_a.fit", "hc_b.fit", "mc2_08.fit", "PurBonus08.fit", "hc_save.fit"}) std::remove(f);
    }
    void buyDropWeight() {
        info.decrementCBills(5000);
        info.addDropWeightPurchase(5000);
        REQUIRE(info.getDropWeightPurchases() == 1);
    }
    void save(const char* title, const char* map) {
        FitIniFile out;
        REQUIRE(out.create("hc_save.fit") == NO_ERR);
        out.writeBlock("General");
        info.save(out, mc2::career::SaveLabel{title, map});
        out.close();
    }
    static void load(LogisticsMissionInfo& into, const mc2::career::HomeSlot& slot) {
        FitIniFile in;
        REQUIRE(in.open("hc_save.fit") == NO_ERR);
        REQUIRE(into.load(in, slot).has_value());
        in.close();
    }
};
}

TEST_CASE("career home campaign: a contract replaces the first slot; the money and the campaign itself stay") {
    HomeCampaign home;
    auto& info = home.info;
    CHECK(info.isHomeCampaign());
    CHECK_FALSE(info.isSingleMission());                     // a solo mission has no saves
    CHECK(info.getCBills() == 80000);
    CHECK_FALSE(info.setContractMission("hc_gone").has_value());
    CHECK(info.contractIs("e3demo"));                        // a refusal changes nothing
    REQUIRE(info.setContractMission("hc_a").has_value());
    CHECK(info.contractIs("HC_A"));
    CHECK(info.getCurrentMission() == "hc_a");
    CHECK(info.getCurrentDropWeight() == 180);
    CHECK(info.getCBills() == 80000);                        // the map's own 350,000 is not paid: the contract pays
    CHECK(info.getCurrentPurchaseFile() == "purchase.fit");
    CHECK_FALSE(info.skipLogistics());
    CHECK(info.getCurrentMissionId() == -1);                 // no place in the stock campaign, so no campaign ribbon

    info.setMissionComplete();                               // a win: the campaign is not over and pays nothing
    CHECK_FALSE(info.campaignOver());
    CHECK(info.getLastMission() == "hc_a");
    CHECK(info.getCBills() == 80000);
    CHECK_FALSE(info.isMissionOpen("hc_a"));
    REQUIRE(info.setContractMission("hc_b").has_value());
    CHECK(info.isMissionOpen("hc_b"));
    REQUIRE(info.setContractMission("hc_a").has_value());    // a won map can come back
    CHECK(info.isMissionOpen("hc_a"));
}

TEST_CASE("career home campaign: bought drop weight is given back when the contract is left and gone when it is lost") {
    HomeCampaign home;
    auto& info = home.info;
    REQUIRE(info.setContractMission("hc_a").has_value());
    home.buyDropWeight();
    REQUIRE(info.setContractMission("hc_b").has_value());
    CHECK(info.getCBills() == 80000);
    home.buyDropWeight();
    info.clearDropWeight();                                  // lost: the weight was used
    REQUIRE(info.setContractMission("hc_a").has_value());
    CHECK(info.getCBills() == 75000);
}

TEST_CASE("career home campaign: a load puts the contract's map back with its bought drop weight; a map that is gone still loads") {
    HomeCampaign home;
    REQUIRE(home.info.setContractMission("hc_a").has_value());
    home.buyDropWeight();
    home.save("A map", "hc_a");
    LogisticsMissionInfo again;
    HomeCampaign::load(again, {"hc_a", false});
    CHECK(again.isHomeCampaign());
    CHECK(again.contractIs("hc_a"));
    CHECK(again.getCurrentMission() == "hc_a");
    CHECK(again.getDropWeightPurchases() == 1);
    CHECK(again.getCBills() == 75000);

    std::remove("hc_a.fit");
    LogisticsMissionInfo gone;
    HomeCampaign::load(gone, {"hc_a", false});
    CHECK(gone.isHomeCampaign());
    CHECK_FALSE(gone.contractIs("hc_a"));
    CHECK(gone.getCBills() == 80000);                        // its bought weight is refunded
}

TEST_CASE("career home campaign: the checks before a load read the save without its contract's map and accept it in every phase") {
    // LogisticsData::validateCampaignSave and savedCampaignLoads (saveload.cpp) ask an empty mission list with no slot: only the home campaign has to open.
    HomeCampaign home;
    REQUIRE(home.info.setContractMission("hc_a").has_value());
    home.buyDropWeight();
    for (const char* phase : {"ready", "debrief after a win", "the map is gone"}) {
        CAPTURE(phase);
        if (std::string_view(phase).starts_with("debrief")) home.info.setMissionComplete();
        if (std::string_view(phase).ends_with("gone")) std::remove("hc_a.fit");
        home.save("A map", "hc_a");
        LogisticsMissionInfo probe;
        HomeCampaign::load(probe, {});
        CHECK(probe.isHomeCampaign());
    }
}

TEST_CASE("career home campaign: a contract picked after a win loads open and without its bonus purchase file") {
    HomeCampaign home;
    REQUIRE(home.info.setContractMission("hc_a").has_value());
    home.info.setMissionComplete();
    home.save("Eight", "mc2_08");                            // PICK saves; the slot still holds the won map until LAUNCH, so slot 0 is listed as completed
    LogisticsMissionInfo picked;
    HomeCampaign::load(picked, {"mc2_08", false});
    CHECK(picked.isMissionOpen("mc2_08"));
    CHECK(picked.additionalPurchaseFiles.empty());
    LogisticsMissionInfo won;
    HomeCampaign::load(won, {"mc2_08", true});               // the same file, with that map really won
    CHECK_FALSE(won.isMissionOpen("mc2_08"));
    CHECK(won.additionalPurchaseFiles.size() == 1);
}

// Game global the campaign class reads (defined in the game executable, not in the unit support set).
char missionName[1024] = {};

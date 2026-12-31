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

namespace {

std::string writeFit(const char* name, const char* body) {
    const std::string path = std::string(name) + ".fit";
    std::ofstream out(path, std::ios::binary);
    out << "FITini\r\n" << body;
    return path;
}

// An empty terrain packet file (version word, no packets): the campaign loader refuses a mission without one.
void writePak(const std::string& name) { std::ofstream(name + ".pak", std::ios::binary).write("\xCE\xFA\xED\xFE\x08\0\0\0", 8); }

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
    one.soloStart = true;   // a campaign start or load clears what a solo start set: a campaign of one mission is not a solo mission
    CHECK(initFrom(one, "lmi_guard_one2", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 1\r\n[Group0]\r\nl MissionCount = 0\r\nl Tune = 0\r\n"));
    CHECK_FALSE(one.startedAsSolo());
    LogisticsMissionInfo huge;
    CHECK_FALSE(initFrom(huge, "lmi_guard_huge", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 2000000000\r\nl CBills = 0\r\n"));
    CHECK(huge.groupCount == 0);
    LogisticsMissionInfo over;
    CHECK_FALSE(initFrom(over, "lmi_guard_over", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 4097\r\nl CBills = 0\r\n"));
    LogisticsMissionInfo atCap;   // readIdLong misses a block's last line, hence the filler keys; the cap itself passes the count check (its missing group blocks are skipped)
    initFrom(atCap, "lmi_guard_cap", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 4096\r\nl CBills = 0\r\n");
    CHECK(atCap.groupCount == 4096);
}

TEST_CASE("campaign init: a mission with its .fit but without its terrain .pak is refused") {
    std::string oldMissionPath = missionPath;
    missionPath[0] = 0;
    writeFit("lmi_nopak", "[MissionSettings]\r\nst MissionName = \"m\"\r\nst Blurb2 = \"go\"\r\nl Pad = 0\r\nFITend\r\n");
    const char* campaign = "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 1\r\n[Group0]\r\nl MissionCount = 1\r\nl Tune = 0\r\n"
                           "[Group0Mission0]\r\nst FileName = \"lmi_nopak\"\r\nl Pad = 0\r\n";
    LogisticsMissionInfo missing;
    CHECK_FALSE(initFrom(missing, "lmi_guard_nopak", campaign));   // was accepted: the mission later built a map of side 0
    writePak("lmi_nopak");
    LogisticsMissionInfo present;
    CHECK(initFrom(present, "lmi_guard_pak", campaign));
    for (const char* f : {"lmi_nopak.fit", "lmi_nopak.pak"}) std::remove(f);
    std::snprintf(missionPath, 80, "%s", oldMissionPath.c_str());
}

TEST_CASE("campaign init: a MissionCount beyond the cap is rejected") {
    LogisticsMissionInfo info;
    CHECK_FALSE(initFrom(info, "lmi_guard_mc", "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 1\r\n[Group0]\r\nl MissionCount = 2000000000\r\nl Tune = 0\r\n"));
    CHECK(info.groupCount == 0);
}

TEST_CASE("campaign missions: a hidden seventh mission is allowed; seven visible missions are refused by the list") {
    std::string oldMissionPath = missionPath;
    missionPath[0] = 0;
    for (int i = 0; i < 7; ++i) {
        const std::string stem = "lmi_seven_" + std::to_string(i);
        writePak(stem);
        writeFit(stem.c_str(), "[MissionSettings]\r\nst MissionName = \"m\"\r\nst Blurb2 = \"b\"\r\nl Pad = 0\r\nFITend\r\n");
    }
    const auto campaign = [](bool hideLast) {
        std::string text = "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 1\r\nl CBills = 0\r\n[Group0]\r\nl MissionCount = 7\r\nl Tune = 0\r\n";
        for (int i = 0; i < 7; ++i) {
            text += "[Group0Mission" + std::to_string(i) + "]\r\nst FileName = \"lmi_seven_" + std::to_string(i) + "\"\r\n";
            if (hideLast && i == 6) text += "b Hidden = TRUE\r\n";
            text += "l Pad = 0\r\n";
        }
        return text;
    };
    LogisticsMissionInfo hidden;
    CHECK(initFrom(hidden, "lmi_guard_hidden7", campaign(true).c_str()));
    const char* names[8] = {};
    int count = 8;
    CHECK(hidden.getCurrentMissions(names, count) == 0);
    CHECK(count == 6);
    count = 8;
    CHECK(hidden.getAvailableMissions(names, count) == 0);
    CHECK(count == 6);
    CHECK_FALSE(hidden.setNextMission("lmi_seven_6").has_value());
    count = 0;
    hidden.getCurrentMissions(nullptr, count);   // the mission page asks for the count first, with no array
    CHECK(count == 6);
    LogisticsMissionInfo visible;
    CHECK(initFrom(visible, "lmi_guard_visible7", campaign(false).c_str()));
    count = 8;
    CHECK(visible.getCurrentMissions(names, count) == 0);
    CHECK(count == 6);   // seven visible: six are listed, in the author's order
    CHECK(std::string(names[5]) == "lmi_seven_5");
    CHECK(visible.missionPageCount() == 2);   // 1728: the seventh open mission is on a second page
    visible.cycleMissionPage(1);
    count = 8;
    CHECK(visible.getCurrentMissions(names, count) == 0);
    REQUIRE(count == 1);
    CHECK(std::string(names[0]) == "lmi_seven_6");
    visible.cycleMissionPage(1);
    CHECK(visible.missionPageIndex() == 0);   // wraps back to the first page
    REQUIRE(visible.setNextMission("lmi_seven_6").has_value());
    visible.showPageOfCurrent();   // a screen that opens with the pick on page 2 shows page 2
    CHECK(visible.missionPageIndex() == 1);
    REQUIRE(visible.setNextMission("lmi_seven_0").has_value());
    visible.showPageOfCurrent();
    CHECK(visible.missionPageIndex() == 0);
    auto& infos = visible.groups[0].infos;
    infos[0]->completed = true;   // finish one: the seventh moves up, the finished one drops out of the six
    count = 8;
    CHECK(visible.getCurrentMissions(names, count) == 0);
    CHECK(count == 6);
    CHECK(std::string(names[0]) == "lmi_seven_1");
    CHECK(std::string(names[5]) == "lmi_seven_6");
    infos[0]->completed = false;
    infos[6]->mandatory = true;   // a mandatory seventh is never left out
    count = 8;
    CHECK(visible.getCurrentMissions(names, count) == 0);
    bool sawSeventh = false;
    for (int i = 0; i < count; ++i) sawSeventh |= std::string(names[i]) == "lmi_seven_6";
    CHECK(sawSeventh);
    CHECK(count == 6);
    for (int i = 0; i < 7; ++i) {
        const std::string stem = "lmi_seven_" + std::to_string(i);
        std::remove((stem + ".fit").c_str());
        std::remove((stem + ".pak").c_str());
    }
    std::snprintf(missionPath, 80, "%s", oldMissionPath.c_str());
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

TEST_CASE("campaign mission: a missing named purchase file is chosen and plays with an empty shop") {
    std::string oldMissionPath = missionPath;
    missionPath[0] = 0;
    writePak("lmi_nobuy");
    writeFit("lmi_nobuy", "[MissionSettings]\r\nst MissionName = \"m\"\r\nst Blurb2 = \"b\"\r\nl Pad = 0\r\nFITend\r\n");
    LogisticsMissionInfo info;
    const char* campaign = "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 1\r\nl CBills = 500\r\n[Group0]\r\nl MissionCount = 1\r\nl Tune = 0\r\n"
                           "[Group0Mission0]\r\nst FileName = \"lmi_nobuy\"\r\nst PurchaseFile = \"lmi_missing\"\r\nl Pad = 0\r\n";
    REQUIRE(initFrom(info, "lmi_guard_nobuy", campaign));
    CHECK(info.getMissionPurchaseFile("lmi_nobuy") == "lmi_missing.fit");
    CHECK(info.setNextMission("lmi_nobuy").has_value());
    CHECK(info.currentMission == 0);
    CHECK(info.CBills == 500);
    std::remove("lmi_nobuy.fit");
    std::remove("lmi_nobuy.pak");
    std::snprintf(missionPath, 80, "%s", oldMissionPath.c_str());
}

TEST_CASE("campaign load: a saved mission with a missing purchase file stays the chosen mission") {
    std::string oldMissionPath = missionPath;
    missionPath[0] = 0;
    for (const auto& [stem, pay] : {std::pair<const char*, const char*>{"lmi_bad", "350000"}, {"lmi_good", "100000"}}) {
        writePak(stem);
        writeFit(stem, (std::string("[MissionSettings]\r\nst MissionName = \"m\"\r\nst Blurb2 = \"b\"\r\nl AdditionalCBills = ") + pay + "\r\nl Pad = 0\r\nFITend\r\n").c_str());
    }
    const char* campaign = "[Campaign]\r\nst CampaignName = \"x\"\r\nl GroupCount = 1\r\nl CBills = 500\r\n[Group0]\r\nl NumberToComplete = 1\r\nl MissionCount = 2\r\nl Tune = 0\r\n"
                           "[Group0Mission0]\r\nst FileName = \"lmi_bad\"\r\nst PurchaseFile = \"lmi_missing\"\r\nl Pad = 0\r\n"
                           "[Group0Mission1]\r\nst FileName = \"lmi_good\"\r\nl Pad = 0\r\n";
    writeFit("lmi_load_camp", campaign);
    writeFit("lmi_load_save", "[General]\r\nst CampaignFile = \"lmi_load_camp.fit\"\r\nl CBills = 400000\r\nl Group = 0\r\nl CompletedMissions = 0\r\nst MissionFileName = \"lmi_bad\"\r\nl Pad = 0\r\nFITend\r\n");
    FitIniFile save;
    REQUIRE(save.open("lmi_load_save.fit") == NO_ERR);
    LogisticsMissionInfo info;
    CHECK(info.load(save).has_value());
    CHECK(info.getCurrentMission() == "lmi_bad");
    CHECK(info.getCBills() == 400000);   // 400000 saved, the mission stays chosen and its 350000 stipend is not paid twice
    save.close();
    for (const char* f : {"lmi_bad.fit", "lmi_good.fit", "lmi_bad.pak", "lmi_good.pak", "lmi_load_camp.fit", "lmi_load_save.fit"})
        std::remove(f);
    std::snprintf(missionPath, 80, "%s", oldMissionPath.c_str());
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

TEST_CASE("campaign advancement skips locked missions before and across a stage boundary") {
    LogisticsMissionInfo info;
    info.groupCount = 2;
    info.groups = std::make_unique<LogisticsMissionInfo::MissionGroup[]>(2);
    for (int i = 0; i < 2; ++i) {
        auto& group = info.groups[i];
        group.numberToBeCompleted = 2;
        for (const char* name : {"locked", "first", "last"}) {
            auto m = std::make_unique<LogisticsMissionInfo::MissionInfo>();
            m->fileName = name;
            m->hidden = group.infos.empty();
            m->mandatory = i == 1;
            group.infos.push_back(std::move(m));
        }
    }
    info.currentMission = 1;
    info.setMissionComplete();
    CHECK(info.getCurrentMission() == "last");
    info.setMissionComplete();
    CHECK(info.getCurrentMission() == "first");
    CHECK(info.currentStage == 1);
}

TEST_CASE("campaign places: the stage being played answers, even when it names no places") {
    LogisticsMissionInfo info;
    info.groupCount = 2;
    info.groups = std::make_unique<LogisticsMissionInfo::MissionGroup[]>(2);
    for (int g = 0; g < 2; ++g) {
        auto mission = std::make_unique<LogisticsMissionInfo::MissionInfo>();
        mission->fileName = "shared";
        mission->places = g == 0 ? 4 : 0;
        info.groups[g].infos.push_back(std::move(mission));
    }
    info.currentMissionName = "shared";
    info.currentStage = 1;
    CHECK(info.getPlaces() == 12);
    info.currentStage = 0;
    CHECK(info.getPlaces() == 4);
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
    CHECK(info.startedAsSolo());
    CHECK_FALSE(info.skipLogistics());
    CHECK(info.getCurrentDropWeight() == 200);
    writeFit("lmi_solo_mission", "[MissionSettings]\r\nst MissionName = \"Honor Guard\"\r\nst Blurb2 = \"b\"\r\n");
    info.setSingleMission("lmi_solo_mission");
    CHECK(info.getCurrentDropWeight() == 300);
    CHECK(info.getCBills() == 460000);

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
            writePak(map), writeFit(map,"[MissionSettings]\r\nst MissionName = \"map\"\r\nst Blurb2 = \"go\"\r\nl ResourcePoints = 1200\r\n"
                          "l AdditionalCBills = 350000\r\nf DropWeightLimit = 180\r\nl Pad = 0\r\nFITend\r\n");
        writeFit("PurBonus08", "[Bonus]\r\nl Count = 0\r\nFITend\r\n");
        writeFit("purchase", "[Components]\r\n[Mechs]\r\n[Pilots]\r\nFITend\r\n");
        FitIniFile file;
        REQUIRE(file.open("mc2career.fit") == NO_ERR);
        REQUIRE(info.init(file).has_value());
        file.close();
    }
    ~HomeCampaign() {
        std::snprintf(missionPath, 80, "%s", oldMissionPath.c_str());
        for (const char* f : {"mc2career.fit", "e3demo.fit", "tut_01.fit", "hc_a.fit", "hc_b.fit", "mc2_08.fit", "PurBonus08.fit", "purchase.fit", "hc_save.fit",
                              "e3demo.pak", "tut_01.pak", "hc_a.pak", "hc_b.pak", "mc2_08.pak"}) std::remove(f);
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

// Game global the campaign class reads (defined in the game executable, not in the unit support set).
char missionName[1024] = {};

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

// Game global the campaign class reads (defined in the game executable, not in the unit support set).
char missionName[1024] = {};

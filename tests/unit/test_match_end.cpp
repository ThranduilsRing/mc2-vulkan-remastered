// 219: the end of a network match (code/net/match_end.h).
#include "doctest.h"
#include "net/match_end.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
using namespace mc2::net;

namespace {
std::string readSource(const char* relative) {
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / relative, std::ios::binary);
    std::stringstream all;
    all << in.rdbuf();
    std::string out;
    for (char c : all.str())
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') out += c;   // whitespace-free, so a pin survives reformatting
    return out;
}
bool has(const std::string& src, const char* pin) { return src.find(pin) != std::string::npos; }
}

TEST_CASE("match end: the result waits for both games, a lost link or exactly five seconds") {
    CHECK_FALSE(endWaitDone(false, false, 4999));
    CHECK(endWaitDone(false, false, 5000));
    CHECK(endWaitDone(true, false, 0));
    CHECK(endWaitDone(false, true, 0));
}
TEST_CASE("match end: every outcome of a lobby match shows its page and touches no campaign, career or save") {
    // A loaded career at `deployed` is never debriefed by a match (logistics.cpp careerDebrief/careerDebriefSave sit behind it).
    const auto lobby = resultRoute(MissionOrigin::Lobby);
    CHECK(lobby.page);
    CHECK_FALSE(lobby.career); CHECK_FALSE(lobby.campaign); CHECK_FALSE(lobby.autosave); CHECK_FALSE(lobby.quit);
    // --host/--join ends the process as before, without the campaign part.
    const auto command = resultRoute(MissionOrigin::CommandLine);
    CHECK(command.quit);
    CHECK_FALSE(command.career); CHECK_FALSE(command.campaign); CHECK_FALSE(command.autosave); CHECK_FALSE(command.page);
    // A solo mission keeps the stock flow.
    for (auto origin : {MissionOrigin::SinglePlayer, MissionOrigin::None}) {
        const auto solo = resultRoute(origin);
        CHECK(solo.career); CHECK(solo.campaign); CHECK(solo.autosave);
        CHECK_FALSE(solo.quit); CHECK_FALSE(solo.page);
    }
    CHECK(matchOutcome(1) == Outcome::Lost);
    CHECK(matchOutcome(2) == Outcome::Lost);
    CHECK(matchOutcome(3) == Outcome::Draw);
    CHECK(matchOutcome(4) == Outcome::Won);
    CHECK(matchOutcome(5) == Outcome::Won);
    CHECK(std::string(outcomeText(Outcome::Draw)) == "Draw");
    for (std::uint32_t value = 0; value < 8; ++value)
        CHECK(validOutcome(value) == (value == 1 || value == 3 || value == 5));
}
TEST_CASE("match end: a match is torn down after its result, also with a finished campaign in memory") {
    // mechcmd2_frame.cpp: before 219 a lost match with campaignOver() true kept the mission active and the link open.
    CHECK(destroyAfterResult(MissionOrigin::Lobby, true, false, false));
    CHECK(destroyAfterResult(MissionOrigin::CommandLine, true, false, false));
    // A finished solo campaign keeps its mission for the final video, as before.
    CHECK_FALSE(destroyAfterResult(MissionOrigin::SinglePlayer, true, false, false));
    CHECK(destroyAfterResult(MissionOrigin::SinglePlayer, false, false, false));
    CHECK(destroyAfterResult(MissionOrigin::SinglePlayer, true, true, false));
    CHECK(destroyAfterResult(MissionOrigin::SinglePlayer, true, false, true));
}
TEST_CASE("match end: a kept mission is not updated while its own result page is up (MC1, MW4), one result per mission") {
    // Own page: the finished campaign's mission is kept (destroyAfterResult false) and stands still while the page is up.
    const bool ownPage = !destroyAfterResult(MissionOrigin::SinglePlayer, true, false, false);
    CHECK(ownPage);
    CHECK_FALSE(missionUpdates(ownPage, true));
    CHECK(missionUpdates(ownPage, false));   // closeCampaign() took it down: nothing left to hold
    // No own page (stock final video, or any other win): the mission is gone or runs as before.
    CHECK(missionUpdates(!destroyAfterResult(MissionOrigin::SinglePlayer, false, false, false), true));
    // A lobby match is torn down, never kept.
    CHECK(missionUpdates(!destroyAfterResult(MissionOrigin::Lobby, true, false, false), true));
}
TEST_CASE("match end: the game calls the holds (source pins: frame gate, paid once, release when the page closes by Load or New; MW4 shares the page path)") {
    const std::string frame = readSource("code/mechcmd2_frame.cpp");
    CHECK(has(frame, "options.runMission&&mc2::net::missionUpdates(s_keptForResult,mission->isActive())"));
    CHECK(has(frame, "elses_keptForResult=true;"));
    CHECK(has(readSource("code/logisticsdata_mission_end.cpp"), "if(!mc2::net::completionPays(missionInfo->campaignOver()))return;"));
    CHECK(has(readSource("code/campaign_extra.cpp"), "if(!mc2::net::completionPays(missionInfo->campaignOver()))return0;"));
    // The page closed without closeCampaign (Load, New campaign): the kept mission goes down before end() and the next mission.
    CHECK(has(readSource("code/logistics.cpp"), "if(!MPlayer&&mission&&mission->isActive())endMission(MissionEnd::StartAnother);missionResults->end();"));
    // MW4's own page (begin() branch) leaves the same kept mission in log_RESULTS, so it takes the same gate and release.
    CHECK(has(readSource("code/missionresults.cpp"), "begin();afterWin=false;"));
}
TEST_CASE("match end: the last mission of a finished campaign is paid once") {
    CHECK(completionPays(false));
    CHECK_FALSE(completionPays(true));   // setMissionCompleted and dropBonus on the repeat
}
TEST_CASE("match end: after a lobby start a later solo mission does not quit the game") {
    CHECK_FALSE(justStartMissionAfterStart(true));   // the lobby start
    CHECK(justStartMissionAfterStart(false));        // the editor start
    CHECK_FALSE(campaignRewardsAllowed(true));
    CHECK(campaignRewardsAllowed(false));
}
TEST_CASE("match end: the campaign's C-Bills and resource points come back; inventory and tables are not rebuilt") {
    struct Data {
        int cbills = 75000, rp = 123;
        bool rpJustAdded = true;
        struct { std::int64_t pending = 900; } rpLedger;
        std::vector<int> inventory{4, 8}, forceGroup{4}, tables{77, 99};
        int getCBills() { return cbills; }
        int getResourcePoints() { return rp; }
        void addCBills(int delta) { cbills += delta; }
        void setResourcePoints(long value) { rp = static_cast<int>(value); rpJustAdded = false; }
    } data;
    const auto ledger = CampaignLedger::capture(data);
    const auto* inventory = data.inventory.data();
    const auto* tables = data.tables.data();
    // The match's mission sets its own resource points (mission_init.cpp) and kills add to them.
    data.rp = 5000; data.rpJustAdded = false; data.cbills = 70000; data.rpLedger.pending = 0;
    ledger.restore(data);
    CHECK(data.cbills == 75000); CHECK(data.rp == 123); CHECK(data.rpJustAdded); CHECK(data.rpLedger.pending == 900);
    CHECK(data.inventory.size() == 2); CHECK(data.forceGroup.size() == 1);
    CHECK(data.inventory.data() == inventory); CHECK(data.tables.data() == tables);
}
TEST_CASE("match end: the result box's stats count each unit under the commander that owns it") {
    const std::vector<UnitRow> units{{0, false, 2}, {0, true, 0}, {1, false, 0}, {2, true, 0}, {2, true, 0}, {2, false, 1}, {-1, true, 5}};
    const auto stats = tallyMatch(units, 4500);
    CHECK(stats.side[0] == SideTally{2, 1, 2});
    CHECK(stats.side[1] == SideTally{1, 0, 0});
    CHECK(stats.side[2] == SideTally{3, 2, 1});   // the allied unit (-1) is in no row
    CHECK(tallyMatch(units, 4500) == stats);      // the same units give the same numbers on both games
    CHECK(matchClock(4500) == "2:30");
    CHECK(matchClock(30 * 61 + 29) == "1:01");
}
TEST_CASE("match end: a wreck the mission places and a home unit still to link up are not units the match started") {
    CHECK_FALSE(startsInMatch(true, false, false));    // mc2_11's dead enemy mechs, mc2_09's dead trucks
    CHECK_FALSE(startsInMatch(false, true, false));    // mc2_08's shut-down Atlas
    CHECK(startsInMatch(false, true, true));
    CHECK(startsInMatch(false, false, false));         // an enemy that is not on the GUI yet is still an enemy unit
}
TEST_CASE("match end: a neutral or teamless mover (mc2_24's rebels) is on no side, an enemy is side 2, a home unit its slot") {
    CHECK(startSide(false, 0, false) == -1);
    CHECK(startSide(false, 0, true) == 2);
    CHECK(startSide(true, 1, false) == 1);
}
TEST_CASE("match end: a unit the mission removed alive is no unit and no loss, but its kills stay") {
    // mc2_17's camera dummies and the Highlanders that flee off the map; one that was destroyed before it was freed is still a loss.
    const std::vector<UnitRow> units{{2, false, 1, true}, {2, true, 0, false}, {2, false, 0, false}};
    const auto stats = tallyMatch(units, 100);
    CHECK(stats.side[2] == SideTally{2, 1, 1});
}

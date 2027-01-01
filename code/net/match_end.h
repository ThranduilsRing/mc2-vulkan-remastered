#pragma once
// The end of a network match as pure rules (tests/unit/test_match_end.cpp): its outcome, how long the two games wait for each
// other at the last step, and which part of the stock result flow a match may take. A match changes no campaign: no career
// debrief, no completion, no money, force or autosave change (brief 219). The solo routes stay as they are.
#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace mc2::net {
enum class MissionOrigin { None, SinglePlayer, CommandLine, Lobby };
// The mis_PLAYER_* values Mission::forceTerminate takes for a scripted end.
enum class Outcome : std::uint32_t { Lost = 1, Draw = 3, Won = 5 };
constexpr bool validOutcome(std::uint32_t value) { return value == 1 || value == 3 || value == 5; }
// scenarioResult -> outcome: below mis_PLAYER_DRAW (3) a loss, above it a win.
constexpr Outcome matchOutcome(long result) {
    return result < 3 ? Outcome::Lost : result == 3 ? Outcome::Draw : Outcome::Won;
}
constexpr const char* outcomeText(Outcome outcome) {
    return outcome == Outcome::Won ? "Won" : outcome == Outcome::Lost ? "Lost" : "Draw";
}
// The result goes out when both games have finished the last step, when the link is gone, or after 5 seconds.
inline constexpr std::uint64_t endWaitMs = 5000;
constexpr bool endWaitDone(bool bothFinished, bool linkLost, std::uint64_t ageMs) {
    return bothFinished || linkLost || ageMs >= endWaitMs;
}
// Logistics::start(log_RESULTS). career: the GAMEPLAY-18.6 debrief and its save; campaign: force group, completion and salvage;
// autosave: the results screen's and the final mission's save; quit: the process ends (the --host/--join exit, its code kept);
// page: the match result page, then the main menu.
struct ResultRoute { bool career, campaign, autosave, quit, page; };
constexpr ResultRoute resultRoute(MissionOrigin origin) {
    if (origin == MissionOrigin::Lobby) return {false, false, false, false, true};
    if (origin == MissionOrigin::CommandLine) return {false, false, false, true, false};
    return {true, true, true, false, false};   // the stock single-player flow
}
// DoGameLogic after the result: a finished solo campaign keeps its mission for the final video; a match is always torn down,
// also with a finished campaign in memory (otherwise its result comes back every frame and the link stays open).
constexpr bool destroyAfterResult(MissionOrigin origin, bool campaignOver, bool oldMultiplayer, bool singleMission) {
    return origin == MissionOrigin::Lobby || origin == MissionOrigin::CommandLine || !campaignOver || oldMultiplayer || singleMission;
}
// A mission kept after its result (the finished campaign's own result page, MC1 / MW4) is not updated while that page is up: its
// "won" would open the page again on every frame. Solo only; a match is always torn down.
constexpr bool missionUpdates(bool keptForResult, bool missionActive) { return !(keptForResult && missionActive); }
// A finished campaign has paid its last mission: a second completion pays nothing (no objectives, no drop bonus).
constexpr bool completionPays(bool campaignOver) { return !campaignOver; }
// Objective rewards (new technology in the shop) belong to the campaign, not to a match.
constexpr bool campaignRewardsAllowed(bool network) { return !network; }
// A lobby start enters through the command-line route; only the editor's start needs justStartMission (which quits after it).
constexpr bool justStartMissionAfterStart(bool lobbyStart) { return !lobbyStart; }
// The mission's resource points share the campaign's ledger (mission_init.cpp sets them, kills and support change them).
// Kept at the lobby start and put back on the way to the menu; inventory and force group are never rebuilt for it.
struct CampaignLedger {
    int cbills = 0;
    long resourcePoints = 0;
    bool rpJustAdded = false;
    std::int64_t rpPending = 0;   // the in-mission RP exchange (a saved field; the match start discards it)
    template <class Data> static CampaignLedger capture(Data& data) {
        return {data.getCBills(), data.getResourcePoints(), data.rpJustAdded, data.rpLedger.pending};
    }
    template <class Data> void restore(Data& data) const {
        data.addCBills(cbills - data.getCBills());
        data.setResourcePoints(resourcePoints);
        data.rpJustAdded = rpJustAdded;
        data.rpLedger.pending = rpPending;
    }
};
// The mission stats of the result box, counted from the simulation at the agreed last step (the same on both games). Side 0 and 1
// are the two players (their roster slots), side 2 the enemy. destroyed = the kills the side's pilots hold (the game keeps no other
// count); a unit is down when it is destroyed or disabled. Only the units the match started with count (Mission::start).
struct SideTally { int started = 0, lost = 0, destroyed = 0; bool operator==(const SideTally&) const = default; };
struct MatchStats {
    std::uint64_t ticks = 0;
    std::array<SideTally, 3> side{};
    bool operator==(const MatchStats&) const = default;
};
// Which movers the match started with: not one the mission places already disabled, and not a home unit that is still to link up
// (shut down and off the GUI). Only these are counted, so a wreck on the map is no loss.
constexpr bool startsInMatch(bool startDisabled, bool home, bool onGui) { return !startDisabled && (!home || onGui); }
// The side of a started mover: a home unit its roster slot, a unit of a team that is the enemy of the home team side 2, any other
// (allied, neutral such as mc2_24's rebels, no team) -1.
constexpr int startSide(bool home, int slot, bool enemy) { return home ? slot : enemy ? 2 : -1; }
// taken at the mission start; side as in MatchStats. removed: the mission freed it (a script's objectRemove, a flight off the map), with
// removedDown = it was destroyed or disabled by then and removedKills = its pilot's kills; a freed mover can no longer be looked up.
struct StartUnit { std::uint32_t watchId = 0; int side = -1; bool removed = false, removedDown = false; int removedKills = 0; };
// side -1: not counted (allied or neutral). left: it left the game alive, so it is no unit and no loss of the match (its kills stay).
struct UnitRow { int side = -1; bool down = false; int kills = 0; bool left = false; };
inline MatchStats tallyMatch(std::span<const UnitRow> units, std::uint64_t ticks) {
    MatchStats stats;
    stats.ticks = ticks;
    for (const auto& unit : units) {
        if (unit.side < 0 || unit.side > 2) continue;
        auto& tally = stats.side[static_cast<std::size_t>(unit.side)];
        tally.destroyed += unit.kills;
        if (unit.left) continue;
        ++tally.started;
        if (unit.down) ++tally.lost;
    }
    return stats;
}
// The match clock "m:ss" of the steps run (30 steps a second).
inline std::string matchClock(std::uint64_t ticks) {
    const auto seconds = ticks / 30;
    return std::to_string(seconds / 60) + (seconds % 60 < 10 ? ":0" : ":") + std::to_string(seconds % 60);
}
// The result page, copied before Mission::destroy (which deletes Team::home and the objectives): no pointer into the match.
// continued: Continue was pressed (Logistics::update then returns to the menu); menuPending: the menu has not been shown yet.
struct ResultPage {
    bool visible = false, announced = false, continued = false, menuPending = false;
    Outcome outcome = Outcome::Draw;
    std::uint64_t tick = 0;   // the last step of the match
    std::string mission;   // the mission title (MPLoadMap::getMapNameFromFile)
    MatchStats stats;
};
inline ResultPage resultPage;
void drawResultPage();   // code/mainmenu.cpp, inside the ImGui frame (Logistics::render)
}

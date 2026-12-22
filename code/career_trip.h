#pragma once
// Item 1060: an ALL MAPS contract on the map of an installed pack. Packs number their mech parts differently, so the company's own mechs would
// change or lose weapons under one: the employer supplies the lance, the map plays the way Solo Missions plays it, and the company stays at
// home in its own save file. LAUNCH writes that file (contract still ready) and reads it back; nothing writes it while the company is away; the
// way home loads it again and only then books how the mission ended. A crash or a quit on the way costs nothing and pays nothing.
// Pure rules first; the two engine functions are in code/career_trip.cpp and are called by the main menu, which alone switches mod layers.
#include "career_launch.h"
#include "career_state.h"
#include "mc2str.h"
#include <functional>
#include <optional>
#include <string>
#include <string_view>

class FitIniFile;
class LogisticsData;
namespace PlayerFrontEnd { struct ModLayers; }

namespace mc2::career {
// In memory only: the company's save never knows about it.
struct Trip {
    std::string file;              // the company's save
    long contract = 0;
    std::string pack, mission;
    RosterFacts roster{};          // the company as it left
    std::optional<bool> won{};     // how the mission ended the first time; nullopt = it has not ended
    bool failed = false;           // the company could not be loaded: the player decides when to try again
};
// The contract that is ready is for the map of a pack. (A CAMPAIGN or RANDOM company's contracts name the mod it plays on: no trip.)
inline bool needsTrip(const State& s) {
    return s.order == Order::allMaps && s.phase == Phase::ready && s.contract && !s.contract->source.mod.empty();
}
// Notes the end of a mission. Only the contract's own map under its own pack counts, and only the first time.
inline bool noteEnd(std::optional<Trip>& trip, std::string_view pack, std::string_view mission, bool won) {
    if (!trip || trip->won || pack != trip->pack || !mc2::str::iequals(mission, trip->mission)) return false;
    trip->won = won;
    return true;
}
// The title menu takes the company home by itself, once, when the mission has ended. The menu over the mech bay never does: the player may
// only be looking at the options. Everywhere else BACK TO COMPANY does it.
inline bool returnsNow(const std::optional<Trip>& trip, bool titleMenu) { return trip && titleMenu && trip->won && !trip->failed; }
// This save is the company that left: the same contract, still ready.
inline bool isHomeOf(const Trip& trip, const State& s) {
    return needsTrip(s) && s.contract->id == trip.contract && s.contract->source.mod == trip.pack && s.contract->source.mission == trip.mission;
}
// Books the end of the mission into the company, which is then at debrief: SETTLE pays it. All or nothing; no repairs, the mechs were the employer's.
inline bool bookOutcome(State& s, const Trip& trip) {
    if (!trip.won || !isHomeOf(trip, s)) return false;
    State trial = s;
    const MissionSource source = trial.contract->source;
    if (!trial.launch(source) || !trial.finish(trip.contract, {*trip.won, 0})) return false;
    s = std::move(trial);
    return true;
}

// What only the main menu can do: mount other mod layers, and load a save under its own.
struct TripHost {
    std::function<void(const PlayerFrontEnd::ModLayers&)> mount;
    std::function<bool(FitIniFile&)> load;
};
// LAUNCH of a contract on a pack's map: "" = the pack is mounted and its map is the current solo mission. Otherwise the reason, and the company
// is where it was; if even that failed, `careerTrip` is still set and the menu offers the way home.
std::string leaveHome(LogisticsData& data, const TripHost& host);
// The way home. Returns what the career window tells the player. `careerTrip` still set = the company could not be loaded, nothing has changed.
std::string returnHome(LogisticsData& data, const TripHost& host);
}

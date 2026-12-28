// Item 1060: the engine side of code/career_trip.h. The mission itself is the Solo Missions path (setSingleMission), so everything that is
// closed for a solo mission (saves, the campaign's own completion) is closed here too. Front end only.
#include "career_trip.h"
#include "career_archive.h"
#include "career_catalog.h"
#include "inifile.h"
#include "logisticsdata.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GameOS/gameos/utils/mc2log.h"

namespace mc2::career {
namespace {
constexpr long saveBlocks = 50;   // as the Load dialog opens a save; the case of the names in it is kept
// What lies on the disk now, read the way a load reads it.
bool homeFileHolds(const Trip& trip) {
    FitIniFile file;
    if (file.open(trip.file.c_str(), READ, saveBlocks, true) != NO_ERR) return false;
    State saved;
    const bool holds = read(file, saved) == Read::ok && isHomeOf(trip, saved);
    file.close();
    return holds;
}
}

std::string leaveHome(LogisticsData& data, const TripHost& host) {
    if (!needsTrip(data.career)) return "no contract on the map of a pack is ready";
    const MissionSource frozen = data.career.contract->source;
    const auto refuse = [&](std::string why) {
        MC2_LOG(Core, Warn, "[CAREER v1] event=launch_refused mod={} mission={} reason=\"{}\"", frozen.mod, frozen.mission, why);
        return why;
    };
    const auto fresh = qualifyPackMap(frozen.mod, frozen.mission);   // the pack's files on the disk now: it may have been removed or changed since PICK
    if (!fresh.source.approved) return refuse("the pack " + frozen.mod + " cannot play this map: " + fresh.reason + "; CANCEL drops the contract");
    if (auto why = launchRefusal(data.career, fresh.source, true); !why.empty()) return refuse(std::move(why));
    if (!data.autosaveCareerHub()) return refuse("the company could not be saved, so it cannot leave");
    Trip trip;
    trip.file = data.careerSaveFile();
    trip.contract = data.career.contract->id;
    trip.pack = frozen.mod;
    trip.mission = frozen.mission;
    trip.roster = data.careerRoster();
    if (!homeFileHolds(trip)) return refuse("the company's save cannot be read back, so it cannot leave");
    const mc2::rules::GameRules rules = data.rules();
    const PlayerFrontEnd::ModLayers home{PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps()};
    MC2_LOG(Core, Info, "[CAREER v1] event=trip_leave contract={} mod={} mission={} file={}", trip.contract, trip.pack, trip.mission, trip.file);
    data.career = {};   // before the switch: it rebuilds the catalogue, and a save of an active company would then hold the pack's
    host.mount(PlayerFrontEnd::rulesLayers(rules, PlayerFrontEnd::soloLayers(trip.pack, home)));
    if (const auto mounted = qualifyMountedMission(packGround(trip.pack), trip.mission); mounted.source.fingerprint != frozen.fingerprint) {
        data.careerTrip = std::move(trip);
        std::string back = returnHome(data, host);
        return refuse(data.careerTrip ? back : "the mounted pack serves other files for this map (" + mounted.reason + ")");
    }
    data.setSingleMission(trip.mission.c_str(), &rules);   // the company's own rules, published before the shop is built: a solo mission otherwise takes options.cfg's
    data.careerTrip = std::move(trip);
    return {};
}

std::string returnHome(LogisticsData& data, const TripHost& host) {
    if (!data.careerTrip) return {};
    Trip trip = *data.careerTrip;   // a load that succeeds drops the one in `data`
    FitIniFile file;
    const bool opened = file.open(trip.file.c_str(), READ, saveBlocks, true) == NO_ERR;
    const bool loaded = opened && host.load(file);
    if (opened) file.close();
    if (!loaded) {
        MC2_LOG(Core, Error, "[CAREER v1] event=trip_stuck contract={} file={}: the company could not be loaded", trip.contract, trip.file);
        std::string text = "Your company could not be loaded from " + trip.file + ". BACK TO COMPANY tries again. A new campaign, a saved game or a solo mission gives this mission up.";
        trip.failed = true;
        data.careerTrip = std::move(trip);
        return text;
    }
    data.careerTrip.reset();
    if (!isHomeOf(trip, data.career)) {
        MC2_LOG(Core, Error, "[CAREER v1] event=trip_lost contract={} file={}: the save holds another contract", trip.contract, trip.file);
        return "This save no longer holds the contract you left with: nothing was booked.";
    }
    const auto roster = data.careerRoster();
    const bool kept = roster.mechs == trip.roster.mechs && roster.pilots == trip.roster.pilots && roster.cbills == trip.roster.cbills;
    MC2_LOG(Core, Info, "[CAREER v1] event=trip_home contract={} mod={} mission={} end={}", trip.contract, trip.pack, trip.mission,
        !trip.won ? "none" : *trip.won ? "won" : "lost");
    if (!kept) MC2_LOG(Core, Error, "[CAREER v1] event=roster_changed mission={}: the company did not come back as it left", trip.mission);
    if (!trip.won) return "The mission was not played to its end: the contract is ready again.";
    const std::string fingerprint = data.career.contract->source.fingerprint;
    if (!bookOutcome(data.career, trip)) {
        MC2_LOG(Core, Error, "[CAREER v1] event=debrief_refused contract={} played={}", trip.contract, trip.mission);
        return "The end of the mission could not be booked: the contract is ready again.";
    }
    // The same rows a contract at home writes, so tools/career_log_check.py reads one kind of contract.
    MC2_LOG(Core, Info, "[CAREER v1] event=launch mod={} mission={} fingerprint={} contract={}", trip.pack, trip.mission, fingerprint, trip.contract);
    MC2_LOG(Core, Info, "[CAREER v1] event=roster pilots={} mechs={} cbills_before={} cbills={} kept={}", roster.pilots.size(), roster.mechs.size(),
        trip.roster.cbills, roster.cbills, kept ? 1 : 0);
    MC2_LOG(Core, Info, "[CAREER v1] event=debrief contract={} mission={} played={} won={} mechs=0 fees=0 cbills={}", trip.contract, trip.mission,
        trip.mission, *trip.won ? 1 : 0, roster.cbills);
    data.careerDebriefSave();
    std::string text = *trip.won ? "The mission is won: SETTLE pays the contract." : "The mission is lost: SETTLE closes the contract.";
    if (data.hubSaveFailed) text += " The autosave failed: this change is not saved yet.";
    return text;
}
}

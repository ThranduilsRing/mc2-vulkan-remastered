#pragma once
// Item 1060: the maps an ALL MAPS company is offered, the base game's and the installed packs', found by what is in the files: no list of
// missions, and not the IsSinglePlayer flag (mc2_m09 and mc2_m10 carry the multiplayer flag and have main goals). Pure rules;
// code/career_catalog.cpp reads the files.
#include "career_content.h"
#include "career_contracts.h"
#include "mission_catalog.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career {
inline constexpr double defaultDropLimit = 300;   // tons, for a mission without DropWeightLimit (LogisticsMissionInfo::readMissionInfo)
inline constexpr double lightestStockMech = 30;   // tons: under this limit no mech can be brought
inline constexpr long minMissionPay = 20000;      // the contract tops the map's own objective pay up to this
inline constexpr long maxPackPay = 205000;        // a pack's map pays what its objectives name, between minMissionPay and the most a stock map pays
inline constexpr long maxObjectives = 256;
inline constexpr std::string_view packObjective = "Lead a lance of the employer";
inline constexpr std::array<std::string_view, 5> trainingMaps{{"tut_01", "tut_02", "tut_03", "tut_04", "tut_05"}};
inline constexpr std::string_view testMap = "gaea_peaks_01";
// The editor's scene-reload copy (code/game_editor.cpp). It is the editor's own, never a map to play.
inline constexpr std::string_view editorWorkingName = "mc2_editor_working";

// What a mission FIT says about itself.
struct MapFacts {
    bool settings = false;        // has [MissionSettings]: it is a mission
    bool texts = false;           // a name and a briefing: readMissionInfo stops the game without them
    bool playerStart = false, mainObjective = false;
    std::string title;            // MissionName, or "" when titleId names a resource string
    unsigned long titleId = 0;
    double dropLimit = defaultDropLimit;
    long objectivePay = 0;        // all authored objectives of team 0
};
inline bool fitTrue(std::string_view value) { const auto v = missions::lower(value); return v == "true" || v == "1"; }
inline MapFacts mapFacts(std::string_view text) {
    const auto fit = missions::parseFit(text);
    MapFacts f;
    const auto found = fit.blocks.find("missionsettings");
    if (found == fit.blocks.end()) return f;
    f.settings = true;
    const auto& settings = found->second;
    const bool nameById = fitTrue(fit.get("missionsettings", "missionnameuseresourcestring"));
    f.texts = settings.contains("blurb2") && settings.contains(nameById ? "missionnameresourcestringid" : "missionname");
    if (nameById) f.titleId = std::strtoul(fit.get("missionsettings", "missionnameresourcestringid").c_str(), nullptr, 10);
    else f.title = fit.get("missionsettings", "missionname");
    if (settings.contains("dropweightlimit")) f.dropLimit = std::strtod(fit.get("missionsettings", "dropweightlimit").c_str(), nullptr);
    for (const auto& [name, keys] : fit.blocks) {
        if (f.playerStart || !name.starts_with("part")) continue;
        const std::string team = fit.get(name, "teamid");
        f.playerStart = fitTrue(fit.get(name, "playerpart")) && (team.empty() || team == "0");
    }
    const long count = std::clamp(std::strtol(fit.get("team0objectives", "numobjectives").c_str(), nullptr, 10), 0L, maxObjectives);
    double pay = 0;
    for (long i = 0; i < count; ++i) {
        const std::string block = "team0objective" + std::to_string(i);
        if (fit.get(block, "priority") == "1" && std::strtol(fit.get(block, "numconditions").c_str(), nullptr, 10) > 0) f.mainObjective = true;
        pay += std::strtod(fit.get(block, "resourcepoints").c_str(), nullptr);
    }
    f.objectivePay = static_cast<long>(std::clamp(pay, 0.0, static_cast<double>(maxFee)));
    return f;
}
// Why a map is not offered, "" = it is. Only a main objective with a condition ends a solo mission with a win (code/mission_update.cpp).
inline std::string mapRefusal(std::string_view mission, const MapFacts& f, bool hasPak) {
    if (mission.find('.') != std::string_view::npos) return "editor copy";   // <stem>.playtest-orig.fit (editor/EditorPlaytest.cpp)
    if (std::find(trainingMaps.begin(), trainingMaps.end(), mission) != trainingMaps.end()) return "training";
    if (mission == testMap) return "test map";
    if (mission == editorWorkingName) return "editor working copy";
    if (!f.settings) return "no mission settings";
    if (!f.texts) return "no name or no briefing";
    if (!hasPak) return "no pak file";
    if (!f.playerStart) return "no player start";
    if (!f.mainObjective) return "no main objective";
    if (!(f.dropLimit >= lightestStockMech)) return "drop limit too low";
    return {};
}

struct CareerMap { std::string mission, title; double dropLimit = defaultDropLimit; long objectivePay = 0; std::string pack; };   // pack "" = the base game
struct BaseMaps { std::vector<CareerMap> listed; long leftOut = 0; std::map<std::size_t, std::string> texts; };   // texts: hash of each listed FIT -> its map
// One mission of an installed pack, as the background read found it.
struct PackFile { CareerMap map; std::size_t text = 0; std::string refusal; };
struct PackMaps { std::vector<CareerMap> listed; long leftOut = 0; bool ready = false; };   // ready: the read is done
// Of equal mission FITs the first is the map: the base game's (`seen`), then the packs' in the order they were read.
template<class LeftOut> PackMaps listPackMaps(std::span<const PackFile> files, std::map<std::size_t, std::string> seen, LeftOut&& leftOut) {
    PackMaps maps;
    maps.ready = true;
    for (const auto& f : files) {
        std::string why = f.refusal;
        if (why.empty())
            if (const auto [same, fresh] = seen.emplace(f.text, f.map.pack + "/" + f.map.mission); !fresh) why = "same map as " + same->second;
        if (why.empty()) maps.listed.push_back(f.map);
        else { ++maps.leftOut; leftOut(f.map, why); }
    }
    return maps;
}
// The ALL MAPS board. The first offer is always a map of the base game, when one is left: the own company always has work, and it is the same
// offer whether the packs have been read yet or not. The others come from all maps. A won map is not offered again until too few others of its
// kind are left for a board; then all of them are back. A map of the base game whose drop limit is under the lightest mech the company owns is
// never offered; on a pack's map the employer brings the mechs. The offers carry no fingerprint: the caller qualifies the ones on the board.
inline std::vector<Contract> allMapsBoard(const State& state, std::span<const CareerMap> maps, double lightestOwned) {
    if (state.phase != Phase::board && state.phase != Phase::settled) return {};
    std::vector<MissionSource> base, packs;
    std::map<std::string, long> pay;   // on top of the bonus
    const auto key = [](const MissionSource& s) { return completedKey(Order::allMaps, s.mod, s.mission); };
    for (const auto& map : maps) {
        const bool pack = !map.pack.empty();
        if (!pack && map.dropLimit < lightestOwned) continue;
        MissionSource s;
        s.mod = map.pack; s.mission = map.mission; s.title = map.title; s.campaign = std::string(homeCampaign);
        s.objective = std::string(pack ? packObjective : campaignObjective);
        // At home the campaign pays the map's own objectives, so the contract only tops them up. A pack's map pays into the employer's budget, which
        // does not come home: the contract pays them.
        pay[key(s)] = pack ? std::clamp(map.objectivePay, minMissionPay, maxPackPay) : std::max(0L, minMissionPay - map.objectivePay);
        (pack ? packs : base).push_back(std::move(s));
    }
    std::vector<const MissionSource*> open;
    const auto add = [&](const std::vector<MissionSource>& from) {
        const auto unwon = std::count_if(from.begin(), from.end(), [&](const MissionSource& s) { return !hasWon(state, key(s)); });
        for (const auto& s : from)
            if (unwon < offersPerBoard || !hasWon(state, key(s))) open.push_back(&s);
        return open.size();
    };
    const std::size_t own = add(base);
    add(packs);
    auto board = drawBoard(state, std::move(open), own);
    for (auto& c : board) c.source.payout += pay[key(c.source)];
    return board;
}

// What the contract on a pack's map belongs to: the career's home campaign, and the pack that serves the files.
inline Ground packGround(std::string_view pack) { return {std::string(pack), std::string(homeCampaign)}; }

// Engine glue (code/career_catalog.cpp), main thread only. The base game's maps as installed now; one log row for each one left out.
const BaseMaps& baseMaps();
// The maps of the installed packs, read once per process on a thread of its own; the first call starts it. wait = do not return before it is done
// (test hooks). A pack installed later is found after a restart.
const PackMaps& packMaps(bool wait = false);
// One pack map as its files are on the disk now, the pack not being mounted. The fingerprint is the one its mounted files give.
Qualified qualifyPackMap(std::string_view pack, std::string_view mission);
}

#pragma once
// Item 1060: the pure rules of a company at home. The names of its files (every company its own), the map its frozen contract puts into the
// home campaign (data/campaign/mc2career.fit), and what the Load list shows for its save.
// Read by the career adapter (code/logisticsdata_career.cpp), the mission list (code/logisticsmissioninfo.cpp) and the save code.
#include "career_content.h"
#include "career_state.h"
#include <optional>
#include <filesystem>
#include <string>
#include <string_view>

namespace mc2::career {
// "Ember Quay Company" -> "career_ember_quay_company"; "_2", "_3", ... while taken(name) says that a file of that name exists. "" when no
// name is free within maxNameTries: the caller then starts or saves nothing, because the alternative is to overwrite another company.
inline constexpr int maxNameTries = 1000;
template<class Taken> std::string freeSaveName(std::string_view company, Taken&& taken) {
    constexpr std::size_t suffixRoom = 5;   // "_1000"
    std::string stem(saveNamePrefix);
    for (unsigned char c : company) {
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c + ('a' - 'A'));
        if (stem.size() < maxSaveName - suffixRoom) stem += saveNameChar(c) ? static_cast<char>(c) : '_';
    }
    if (stem.size() == saveNamePrefix.size()) stem += "company";
    for (int n = 1; n <= maxNameTries; ++n) {
        const std::string name = n == 1 ? stem : stem + "_" + std::to_string(n);
        if (!taken(name)) return name;
    }
    return {};
}
// The in-mission quick save's file name: a career has its own, everybody else the stock one. Without this two companies, or a company and a
// normal campaign, would overwrite each other's quick save.
inline constexpr std::string_view stockQuickSave = "testgame";
// A loaded career save keeps its company's slot only when it is that slot's own file; a copy must not write over the other company's saves.
inline bool ownsSaveSlot(const char* loaded, const std::string& slotFile)
{
    std::error_code ec;
    return loaded && !slotFile.empty() && std::filesystem::equivalent(std::filesystem::u8path(loaded), std::filesystem::u8path(slotFile), ec) && !ec;
}
// A company without a free slot has no quicksave: never the stock one.
inline bool quickSaveAllowed(bool companyActive, const std::string& slot) { return !companyActive || !slot.empty(); }
inline std::string quickSaveName(const State& s) { return std::string(s.active() && !s.saveName.empty() ? std::string_view(s.saveName) : stockQuickSave); }

// The base-game map that belongs in the home campaign's slot now; "" = none: another order, a pack's map, or between contracts. `Phase::ready`
// is in it because a deployed contract that is called back keeps the drop weight bought for its map.
inline std::string homeContractMap(const State& s) {
    const bool set = s.phase == Phase::ready || s.phase == Phase::deployed || s.phase == Phase::debrief;
    return set && s.order == Order::allMaps && s.contract && s.contract->source.mod.empty() ? s.contract->source.mission : std::string();
}
// The home campaign's first slot as a save restores it: the map, and whether the company has won it. A save lists slot 0 as completed from the
// win until the next LAUNCH, so a contract picked in between would load as won, with its bonus purchase file, if the list alone decided.
struct HomeSlot { std::string mission; bool won = false; };
inline HomeSlot homeSlot(const State& s) {
    HomeSlot slot{homeContractMap(s)};
    slot.won = !slot.mission.empty() && s.phase == Phase::debrief && s.result.won;   // a pack's map is not in the slot
    return slot;
}
inline std::string contractTitle(const MissionSource& s) { return s.title.empty() ? s.mission : s.title; }
// What the Load list shows for a company on the home campaign, whose mission list says nothing: the contract, or that there is none.
// mission "" = no map picture (the map of a pack is not in the mounted files). nullopt = not on the home campaign: the stock text stays.
struct SaveLabel { std::string title, mission; };
inline std::optional<SaveLabel> homeSaveLabel(const State& s) {
    if (!s.active() || s.order != Order::allMaps) return std::nullopt;
    if (!s.contract || s.phase == Phase::settled) return SaveLabel{"Between contracts", ""};
    const auto& source = s.contract->source;
    return SaveLabel{contractTitle(source) + (source.mod.empty() ? std::string() : " (" + source.mod + ")"), homeContractMap(s)};
}
}

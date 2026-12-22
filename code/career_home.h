#pragma once
// Item 1060: the pure rules of a company at home. The names of its files (every company its own), the map its frozen contract puts into the
// home campaign (data/campaign/mc2career.fit), and what the Load list shows for its save.
// Read by the career adapter (code/logisticsdata_career.cpp), the mission list (code/logisticsmissioninfo.cpp) and the save code.
#include "career_content.h"
#include "career_state.h"
#include <optional>
#include <string>
#include <string_view>

namespace mc2::career {
// "Ember Quay Company" -> "Career_Ember_Quay_Company"; "_2", "_3", ... while taken(name) says that a file of that name exists. "" when no
// name is free within maxNameTries: the caller then starts or saves nothing, because the alternative is to overwrite another company.
inline constexpr int maxNameTries = 1000;
template<class Taken> std::string freeSaveName(std::string_view company, Taken&& taken) {
    constexpr std::size_t suffixRoom = 5;   // "_1000"
    std::string stem(saveNamePrefix);
    for (const unsigned char c : company)
        if (stem.size() < maxSaveName - suffixRoom) stem += saveNameChar(c) ? static_cast<char>(c) : '_';
    if (stem.size() == saveNamePrefix.size()) stem += "Company";
    for (int n = 1; n <= maxNameTries; ++n) {
        const std::string name = n == 1 ? stem : stem + "_" + std::to_string(n);
        if (!taken(name)) return name;
    }
    return {};
}
// The in-mission quick save's file name: a career has its own, everybody else the stock one. Without this two companies, or a company and a
// normal campaign, would overwrite each other's quick save.
inline constexpr std::string_view stockQuickSave = "testgame";
inline std::string quickSaveName(const State& s) { return std::string(s.active() && !s.saveName.empty() ? std::string_view(s.saveName) : stockQuickSave); }

// The base-game map that belongs in the home campaign's slot now; "" = none: another order, a pack's map, or between contracts. `Phase::ready`
// is in it because a deployed contract that is called back keeps the drop weight bought for its map.
inline std::string homeContractMap(const State& s) {
    const bool set = s.phase == Phase::ready || s.phase == Phase::deployed || s.phase == Phase::debrief;
    return set && s.order == Order::allMaps && s.contract && s.contract->source.mod.empty() ? s.contract->source.mission : std::string();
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

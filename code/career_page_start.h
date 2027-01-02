#pragma once
// The page a new company starts from: WAR ZONES is the company a player starts with; ADVANCED steps to the two older orders.
#include "career_preview.h"
#include "career_zones_game.h"

namespace mc2::career {
enum class StartChoice { zones, allMaps, campaign };
inline StartChoice& startChoice() { static StartChoice choice = StartChoice::zones; return choice; }
inline std::vector<std::string> startPageLines() {
    const auto choice = startChoice();
    std::vector<std::string> out{"NEW COMPANY"};
    out.push_back(std::string(choice == StartChoice::zones ? "> " : "  ") + "WAR ZONES: the zones at war, three contracts where you stand");
    out.push_back("  COMPANY BOOKS (later)");
    out.push_back("  CONTRACT BOARD (later)");
    if (choice == StartChoice::zones) out.push_back("No mod is needed; the company starts with four mechs of its own and plays every map.");
    else out.push_back(std::string(choice == StartChoice::allMaps ? "ADVANCED: ALL MAPS. " : "ADVANCED: CAMPAIGN. ") + previewDescription(choice == StartChoice::allMaps ? Order::allMaps : Order::campaign));
    if (LogisticsData::instance && !LogisticsData::instance->careerRaw.empty()) {
        out.push_back("This save holds career data this build cannot read;");
        out.push_back("it is kept unchanged and no new company can start over it.");
    }
    if (!previewNotice().empty()) out.push_back(previewNotice());
    return out;
}
inline const char* startPagePrimary() { return LogisticsData::instance && LogisticsData::instance->careerRaw.empty() ? "START" : ""; }
inline const char* startPageNone() { return ""; }
inline const char* startPageOrder() { return "ADVANCED"; }
inline Action startPagePress() {
    previewNotice().clear();
    const auto choice = startChoice();
    zg::startZones() = choice == StartChoice::zones;
    previewOrder() = choice == StartChoice::campaign ? Order::campaign : Order::allMaps;
    return Action::start;
}
inline void startPageNoPress() {}
inline void startPageOrderPress() {
    previewNotice().clear();
    auto& choice = startChoice();
    choice = choice == StartChoice::zones ? StartChoice::allMaps : choice == StartChoice::allMaps ? StartChoice::campaign : StartChoice::zones;
}
}  // namespace mc2::career

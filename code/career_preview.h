#pragma once
#include "logisticsdata.h"
#include <cstdio>
#include <string>
#include <format>
#include <vector>
#include "Gates/preferences_values.h"
#include "Gates/gate_cold.h"

namespace mc2::career {
// The preview is OFF by default (options.cfg CareerPreview = TRUE shows it); the owner decides whether it ships.
// A career already in the save keeps its hub with the preference off: the mission-end debrief runs for it regardless, so its settlement must stay reachable.
inline bool previewEnabled() { return mc2::options::runtimePreferences().careerPreview || (LogisticsData::instance && LogisticsData::instance->career.active()); }
// The mission-end settlement window (a career debrief, its save and the return to the menu) is reachable: one predicate for logistics.cpp and the menu.
inline bool settleReachable() { return previewEnabled() || !mc2::gate::str<"MC2_BOOT_CAREER">().empty(); }
// previewOpen: the player opened the window. previewDrawn: unused by the dialog (kept for suppressMenuUpdate). The menu's update() is suppressed only
// while the window is really being drawn, so a window that stops being drawn (dialog, context loss, menu exit) can never soft-lock the menu.
inline bool previewOpen = false;
inline bool previewDrawn = false;
// Called at the top of MainMenu::update(); true = skip this update because the preview window owns the frame.
inline bool suppressMenuUpdate() {
    if (!previewOpen) return false;
    if (previewEnabled() && previewDrawn) { previewDrawn = false; return true; }
    previewOpen = previewDrawn = false;
    return false;
}
inline void closePreview() { previewOpen = previewDrawn = false; }
// A loaded career that is between missions (a board, a frozen contract, a debrief waiting to settle) returns to the hub, never into the
// campaign's ordinary logistics: that menu has no career window, so a pending settlement could be skipped by starting the next mission.
// Only a deployed contract (its mission is about to start) takes the stock RESTART.
inline bool loadReachesHub() {
    if (!LogisticsData::instance) return false;
    const auto phase = LogisticsData::instance->career.phase;
    return phase == Phase::board || phase == Phase::ready || phase == Phase::debrief || phase == Phase::settled;
}
// What the dialog asks the main menu to do this frame.
enum class Action { none, launch };   // launch: the contract's mission is the campaign's current one; the menu RESTARTs into MissionBegin
// GAMEPLAY-18.7 (career B4): the career hub behind CareerPreview, shown by the MC2 dialog (code/career_dialog.h), not an ImGui window.
// Start / Pick / Launch / Settle go through the LogisticsData career adapter (code/logisticsdata_career.cpp): the company plays the mounted
// Carver V campaign in order and keeps its roster and C-bills. A refusal is shown as the reason the adapter gave; nothing changes on a refusal.
// Never calls setSingleMission (the solo reset path).
inline std::string& previewNotice() { static std::string notice; return notice; }   // last refusal or confirmation, until the next click
// The contract order a new company starts with: the START screen's selector (code/career_dialog.cpp, button ORDER). Campaign is the default.
inline Order& previewOrder() { static Order order = Order::campaign; return order; }
inline bool previewOrderSelectable() { return LogisticsData::instance && LogisticsData::instance->career.phase == Phase::inactive && LogisticsData::instance->careerRaw.empty(); }
// Board entry (the starter lance for a depleted random roster) runs BEFORE the offers and the buttons are worked out: PICK is hidden while
// nothing is offered, so recovery behind PICK could never run. Latched in the adapter (cheap when nothing changed); the dialog calls it on
// every refresh (opening, after each click), never per frame.
inline void previewEnter() {
    if (!LogisticsData::instance) return;
    auto& data = *LogisticsData::instance;
    if (data.career.phase != Phase::board && data.career.phase != Phase::settled) return;
    if (!data.careerBoardEntry() && previewNotice().empty()) previewNotice() = "No contract can be offered: the company has no pilot who can take a mech.";
}
// The header's description fits the order in play: a running company shows its own saved order, a new one the START screen's selector.
inline const char* previewDescription(Order order) {
    return order == Order::random ? "Preview: the company takes random contracts, any mission it has not won; pilots, mechs and C-bills carry over."
                                  : "Preview: the company plays the Carver V campaign in order; pilots, mechs and C-bills carry over.";
}
inline std::vector<std::string> previewLines() {
    std::vector<std::string> out{"START COMPANY > PICK CONTRACT > LAUNCH > DEBRIEF > SETTLE", previewDescription(previewOrder())};
    if (!LogisticsData::instance) return out;
    auto& data = *LogisticsData::instance;
    auto& state = data.career;
    if (state.phase != Phase::inactive) out[1] = previewDescription(state.order);
    if (state.phase == Phase::inactive) {
        if (data.careerRaw.empty()) {
            out.push_back("No company yet.");
            out.push_back(previewOrder() == Order::random ? "Order: random. Any mission you have not won can be offered, in any stage."
                                                          : "Order: campaign. The missions are offered in the campaign's own sequence.");
        }
        else {
            out.push_back("This save holds career data this build cannot read;");
            out.push_back("it is kept unchanged and no new company can start over it.");
        }
    } else {
        const auto here = findSector(state.location);
        out.push_back(std::format("{} | C-Bills: {} | Day: {} | Reputation: {}", state.company, data.getCBills(), state.day, state.reputation));
        out.push_back(here ? here->name : state.location.c_str());
        if (state.phase == Phase::board || state.phase == Phase::settled) {
            const auto offers = data.careerOffers();
            if (offers.empty()) out.push_back("No contract is offered: the campaign is over, or no mission qualifies.");
            else {
                out.push_back(std::format("{} | {}", offers.front().source.mission, offers.front().source.employer));
                out.push_back(offers.front().source.objective);
            }
        } else if (state.phase == Phase::ready) out.push_back(std::format("Contract frozen: {} ({})", state.contract->id, state.contract->source.mission));
        else if (state.phase == Phase::debrief)
            out.push_back(std::format("Contract {}: {} | {}", state.contract->id, state.contract->source.mission, state.result.won ? "Won" : "Not won"));
        else out.push_back("Awaiting mission debrief.");
    }
    if (!previewNotice().empty()) out.push_back(previewNotice());
    return out;
}
// The second and third buttons: "" = hidden. ORDER picks the contract order before the company starts; CANCEL drops a frozen contract.
inline const char* previewOrderLabel() { return !previewOrderSelectable() ? "" : previewOrder() == Order::random ? "ORDER: RANDOM" : "ORDER: CAMPAIGN"; }
inline const char* previewCancelLabel() { return LogisticsData::instance && LogisticsData::instance->career.phase == Phase::ready ? "CANCEL" : ""; }
// The one action button: "" = hidden. previewPrimary() performs it and says whether the mission should launch.
inline const char* previewPrimaryLabel() {
    if (!LogisticsData::instance) return "";
    auto& data = *LogisticsData::instance;
    switch (data.career.phase) {
    case Phase::inactive: return data.careerRaw.empty() ? "START" : "";
    case Phase::board: case Phase::settled: return data.careerOffers().empty() ? "" : "PICK";
    case Phase::ready: return "LAUNCH";
    case Phase::debrief: return "SETTLE";
    default: return "";
    }
}
inline Action previewPrimary(const mc2::rules::GameRules& rules) {
    if (!LogisticsData::instance) return Action::none;
    auto& data = *LogisticsData::instance;
    auto& state = data.career;
    auto& notice = previewNotice();
    notice.clear();
    switch (state.phase) {
    case Phase::inactive:
        if (!data.careerRaw.empty()) break;
        notice = data.startCareer("Ember Quay Company", rules, previewOrder());
        if (notice.empty()) notice = previewOrder() == Order::random ? "Company started: random contracts." : "Company started on the Carver V campaign.";
        break;
    case Phase::board: case Phase::settled: {
        if (!data.careerBoardEntry()) { notice = "No contract can be offered: the company has no pilot who can take a mech."; break; }
        const auto offers = data.careerOffers();
        if (!offers.empty()) {
            notice = data.acceptCareerContract(offers.front());   // refusal text, or "" when frozen
            if (notice.empty()) notice = "Contract frozen.";
        }
        break;
    }
    case Phase::ready:
        notice = data.launchCareerContract();
        if (notice.empty()) return Action::launch;
        break;
    case Phase::debrief:
        notice = data.settleCareer();                 // pays the ledger once, then mirrors it
        if (notice.empty()) notice = "Contract settled.";
        break;
    default: break;
    }
    if (data.hubSaveFailed) notice += " The autosave failed: this change is not saved yet.";
    return Action::none;
}
// ORDER: flips the order a new company will start with (nothing else changes).
inline void previewOrderPress() {
    previewNotice().clear();
    if (previewOrderSelectable()) previewOrder() = previewOrder() == Order::random ? Order::campaign : Order::random;
}
// CANCEL: a frozen contract that cannot be launched (a refusal at LAUNCH) goes back to the board through the adapter, which saves it.
inline void previewCancelPress() {
    auto& notice = previewNotice();
    notice.clear();
    if (!LogisticsData::instance) return;
    auto& data = *LogisticsData::instance;
    notice = data.cancelCareerContract();
    if (notice.empty()) notice = "Contract dropped.";
    if (data.hubSaveFailed) notice += " The autosave failed: this change is not saved yet.";
}
}

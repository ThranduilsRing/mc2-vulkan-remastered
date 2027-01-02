#pragma once
#include "logisticsdata.h"
#include "career_catalog.h"
#include "career_home.h"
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
// The page of the career window (code/career_pages.h); empty = "classic".
inline std::string& pageName() { static std::string name; return name; }
// What the dialog asks the main menu to do this frame.
// launch: the contract's mission is the campaign's current one; the menu enters MissionBegin. start: a new company; only the menu may switch
// the mod layers it starts on. trip: the contract is on the map of a pack; only the menu may mount that (career_trip.h).
enum class Action { none, launch, start, trip };
// GAMEPLAY-18.7 (career B4): the career hub behind CareerPreview, shown by the MC2 dialog (code/career_dialog.h), not an ImGui window.
// Start / Pick / Launch / Settle go through the LogisticsData career adapter (code/logisticsdata_career.cpp): the company plays the maps of the
// base game, or a campaign in order, and keeps its roster and C-bills. A refusal is shown as the reason the adapter gave; nothing changes on a refusal.
// Never calls setSingleMission (the solo reset path).
inline std::string& previewNotice() { static std::string notice; return notice; }   // last refusal or confirmation, until the next click
// The contract order a new company starts with: the START screen's selector (code/career_dialog.cpp, button ORDER). ALL MAPS is the default: it
// needs no mod.
inline Order& previewOrder() { static Order order = Order::allMaps; return order; }
inline constexpr std::string_view newCompany = "Ember Quay Company";
inline bool previewOrderSelectable() { return LogisticsData::instance && LogisticsData::instance->career.phase == Phase::inactive && LogisticsData::instance->careerRaw.empty(); }
// Which of the board's offers the window shows (OTHER OFFER steps through them); PICK takes that one.
inline std::size_t& previewOffer() { static std::size_t shown = 0; return shown; }
inline Contract displayedOffer;
inline const Contract& shownOffer(const std::vector<Contract>& offers) { return offers[previewOffer() % offers.size()]; }
// Board entry (the starter lance for a depleted roster) runs BEFORE the offers and the buttons are worked out: PICK is hidden while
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
    return order == Order::allMaps  ? "Preview: every map that can be won alone. Your own mechs on the maps of the base game, a lance of the employer on those of packs."
           : order == Order::random ? "Preview: the company takes random contracts, any mission it has not won; pilots, mechs and C-bills carry over."
                                    : "Preview: the company plays the campaign in order; pilots, mechs and C-bills carry over.";
}
// The contract is on the map of a pack. (The contracts of the other orders name the mod the campaign plays on.)
inline bool packContract(const State& state, const MissionSource& source) { return state.order == Order::allMaps && !source.mod.empty(); }
inline std::string shownTitle(const State& state, const MissionSource& source) {
    return packContract(state, source) ? contractTitle(source) + " (" + source.mod + ")" : contractTitle(source);
}
// true once, when the background read of the packs' maps is done while the window is open: the board and the count change.
inline bool packMapsArrived() {
    static bool seen = false;
    const bool wanted = LogisticsData::instance && (LogisticsData::instance->career.active() ? LogisticsData::instance->career.order : previewOrder()) == Order::allMaps;
    if (seen || !wanted || !packMaps().ready) return false;
    return seen = true;
}
inline std::vector<std::string> previewLines() {
    displayedOffer = {};
    std::vector<std::string> out{"START COMPANY > PICK CONTRACT > LAUNCH > DEBRIEF > SETTLE", previewDescription(previewOrder())};
    if (!LogisticsData::instance) return out;
    auto& data = *LogisticsData::instance;
    auto& state = data.career;
    if (state.phase != Phase::inactive) out[1] = previewDescription(state.order);
    if (state.phase == Phase::inactive) {
        if (data.careerRaw.empty()) {
            out.push_back("No company yet.");
            out.push_back(previewOrder() == Order::allMaps ? "Order: all maps. No mod is needed; the company starts with four mechs of its own."
                                                           : "Order: campaign. The campaign you started or loaded last, else the mounted mod's or the base game's.");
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
            if (offers.empty()) out.push_back(state.order == Order::allMaps ? "No contract is offered: no map fits the lightest mech you own."
                                                                            : "No contract is offered: the campaign is over, or no mission qualifies.");
            else {
                const auto& offer = shownOffer(offers);
                displayedOffer = offer;
                out.push_back(std::format("{} | {}", shownTitle(state, offer.source), offer.source.employer));
                out.push_back(std::format("{} | {}: {} | Days: {}{}", offer.source.objective, packContract(state, offer.source) ? "Pay" : "Bonus", offer.source.payout, offer.days,
                    offers.size() > 1 ? std::format(" | Offer {} of {}", previewOffer() % offers.size() + 1, offers.size()) : std::string()));
            }
            if (state.order == Order::allMaps) {
                const auto& base = baseMaps();
                const auto& packs = packMaps();
                out.push_back(packs.ready ? std::format("{} maps of the base game, {} of installed packs, {} left out (reasons in the log)", base.listed.size(),
                                                packs.listed.size(), base.leftOut + packs.leftOut)
                                          : std::format("{} maps of the base game; reading the maps of the installed packs...", base.listed.size()));
            }
        } else if (state.phase == Phase::ready) out.push_back(std::format("Contract frozen: {} ({})", state.contract->id, shownTitle(state, state.contract->source)));
        else if (state.phase == Phase::debrief)
            out.push_back(std::format("Contract {}: {} | {}", state.contract->id, shownTitle(state, state.contract->source), state.result.won ? "Won" : "Not won"));
        else out.push_back("Awaiting mission debrief.");
    }
    if (!previewNotice().empty()) out.push_back(previewNotice());
    return out;
}
// The second and third buttons: "" = hidden. ORDER picks the contract order before the company starts, and on the board steps to the next offer;
// CANCEL drops a frozen contract.
inline const char* previewOrderLabel() {
    if (previewOrderSelectable()) return previewOrder() == Order::allMaps ? "ORDER: ALL MAPS" : "ORDER: CAMPAIGN";
    return LogisticsData::instance && LogisticsData::instance->careerOffers().size() > 1 ? "OTHER OFFER" : "";   // no offers outside the board
}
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
inline Action previewPrimary() {
    if (!LogisticsData::instance) return Action::none;
    auto& data = *LogisticsData::instance;
    auto& state = data.career;
    auto& notice = previewNotice();
    notice.clear();
    switch (state.phase) {
    case Phase::inactive:
        if (!data.careerRaw.empty()) break;
        return Action::start;
    case Phase::board: case Phase::settled: {
        if (!data.careerBoardEntry()) { notice = "No contract can be offered: the company has no pilot who can take a mech."; break; }
        const auto offers = data.careerOffers();
        if (!offers.empty()) {
            if (state.order == Order::allMaps) {
                const auto& pick = shownOffer(offers);
                const auto& a = pick.source;
                const auto& b = displayedOffer.source;
                if (pick.id != displayedOffer.id || pick.days != displayedOffer.days || a.mod != b.mod || a.mission != b.mission ||
                    a.fingerprint != b.fingerprint || a.employer != b.employer || a.payout != b.payout) break;
            }
            notice = data.acceptCareerContract(shownOffer(offers));   // refusal text, or "" when frozen
            if (notice.empty()) { notice = "Contract frozen."; previewOffer() = 0; }
        }
        break;
    }
    case Phase::ready:
        if (needsTrip(state)) return Action::trip;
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
// The menu's answer to Action::start: why the company was not started, "" = it was.
inline void previewStarted(const std::string& refusal) {
    const bool named = refusal.empty() && LogisticsData::instance && LogisticsData::instance->career.order != Order::allMaps;
    previewNotice() = !refusal.empty() ? refusal : named ? "Company started on the campaign " + LogisticsData::instance->careerGround().campaign + "." : "Company started.";
    if (refusal.empty() && LogisticsData::instance && LogisticsData::instance->hubSaveFailed) previewNotice() += " The autosave failed: this change is not saved yet.";
}
// ORDER: flips the order a new company will start with; OTHER OFFER: the next one of the board. Nothing else changes.
inline void previewOrderPress() {
    previewNotice().clear();
    if (previewOrderSelectable()) previewOrder() = previewOrder() == Order::allMaps ? Order::campaign : Order::allMaps;
    else ++previewOffer();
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

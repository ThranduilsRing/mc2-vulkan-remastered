#pragma once
#include "logisticsdata.h"
#include "imgui.h"
#include "Gates/preferences_values.h"

namespace mc2::career {
// The preview is OFF by default (options.cfg CareerPreview = TRUE shows it); the owner decides whether it ships.
inline bool previewEnabled() { return mc2::options::runtimePreferences().careerPreview; }
// previewOpen: the player opened the window. previewDrawn: drawPreview submitted it this frame. The menu's update() is suppressed only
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
// What the window asks the main menu to do this frame.
enum class Action { none, launch };   // launch: the contract's mission is the campaign's current one; the menu RESTARTs into MissionBegin
// GAMEPLAY-18.7 (career B4): the career hub behind CareerPreview. Start / Pick / Launch / Settle go through the LogisticsData career
// adapter (code/logisticsdata_career.cpp): the company plays the mounted Carver V campaign in order and keeps its roster and C-bills.
// A refusal is shown as the reason the adapter gave; nothing changes on a refusal. Never calls setSingleMission (the solo reset path).
inline Action drawPreview(const mc2::rules::GameRules& rules) {
    if (!previewEnabled()) { closePreview(); return Action::none; }
    if (!ImGui::GetCurrentContext() || !LogisticsData::instance) return Action::none;
    auto& open = previewOpen;
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 12,
        viewport->WorkPos.y + 12), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::Begin("Career entry", nullptr, ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration);
    if (ImGui::Button("Career (Preview)")) open = true;
    ImGui::End();
    if (!open) return Action::none;
    previewDrawn = true;
    static std::string notice;                        // the last refusal or confirmation, shown until the next click
    static char companyName[64] = "Ember Quay Company";
    auto& data = *LogisticsData::instance;
    auto& state = data.career;
    Action action = Action::none;
    ImGui::SetNextWindowSize(ImVec2(520, 380), ImGuiCond_FirstUseEver);
    ImGui::Begin("Carver V career (Preview)", &open, ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextWrapped("Start company > Pick contract > Launch > Debrief > Settle > Next contract");
    ImGui::TextWrapped("Preview: the company plays the Carver V - Marik Intervention campaign in order; pilots, mechs and C-bills carry over.");
    ImGui::Separator();
    if (state.phase == Phase::inactive) {
        if (!data.careerRaw.empty())
            ImGui::TextWrapped("This save holds career data this build cannot read; it is kept unchanged and a new company cannot be started over it.");
        else {
            ImGui::InputText("Company", companyName, sizeof(companyName));
            if (ImGui::Button("Start career")) {
                notice = data.startCareer(companyName, rules);
                if (notice.empty()) notice = "Company started on the Carver V campaign.";
            }
        }
    } else {
        const auto here = findSector(state.location);
        ImGui::Text("%s | C-Bills: %d | Day: %ld | Reputation: %ld", state.company.c_str(), data.getCBills(), state.day, state.reputation);
        ImGui::TextUnformatted(here ? here->name : state.location.c_str());
        if (state.phase == Phase::board || state.phase == Phase::settled) {
            const auto offers = data.careerOffers();
            if (offers.empty())
                ImGui::TextWrapped("No contract is offered: the campaign is over, or no Carver V mission it offers now qualifies.");
            for (const auto& offer : offers) {
                ImGui::PushID(offer.source.mission.c_str());
                ImGui::Text("%s | %s", offer.source.mission.c_str(), offer.source.employer.c_str());
                ImGui::TextWrapped("%s. Pay: the mission's own objectives.", offer.source.objective.c_str());
                if (ImGui::Button("Pick contract"))
                    notice = state.accept(offer) ? "Contract frozen." : "This contract can no longer be picked.";
                ImGui::PopID();
            }
        } else if (state.phase == Phase::ready) {
            ImGui::Text("Contract %ld: %s", state.contract->id, state.contract->source.mission.c_str());
            if (ImGui::Button("Launch mission")) {
                notice = data.launchCareerContract();
                if (notice.empty()) action = Action::launch;
            }
        } else if (state.phase == Phase::debrief) {
            ImGui::Text("Contract %ld: %s | %s", state.contract->id, state.contract->source.mission.c_str(), state.result.won ? "Won" : "Not won");
            if (ImGui::Button("Settle contract")) {
                notice = data.settleCareer();                 // pays the ledger once, then mirrors it
                if (notice.empty()) notice = "Contract settled.";
            }
        } else ImGui::TextUnformatted("Awaiting mission debrief.");
    }
    if (!notice.empty()) { ImGui::Separator(); ImGui::TextWrapped("%s", notice.c_str()); }
    ImGui::End();
    if (action == Action::launch) { notice.clear(); closePreview(); }
    return action;
}
}

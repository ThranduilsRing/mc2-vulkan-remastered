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
// Kept in the logistics front end. A Preview never calls setSingleMission,
// which clears the company (big62 P1); live adapters remain explicit TODOs.
inline void drawPreview() {
    if (!previewEnabled()) { closePreview(); return; }
    if (!ImGui::GetCurrentContext() || !LogisticsData::instance) return;
    auto& open = previewOpen;
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 12,
        viewport->WorkPos.y + 12), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::Begin("Career entry", nullptr, ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration);
    if (ImGui::Button("Career (Preview)")) open = true;
    ImGui::End();
    if (!open) return;
    previewDrawn = true;
    ImGui::SetNextWindowSize(ImVec2(480, 360), ImGuiCond_FirstUseEver);
    ImGui::Begin("Carver V career (Preview)", &open, ImGuiWindowFlags_NoSavedSettings);
    auto& state = LogisticsData::instance->career;
    ImGui::TextWrapped("Start company > Pick contract > Launch > Debrief > Settle > Next contract");
    ImGui::TextWrapped("Preview: mission launch and logistics roster transfer are under construction.");
    if (state.phase == Phase::inactive) {
        if (!LogisticsData::instance->careerRaw.empty())
            ImGui::TextWrapped("This save holds career data this build cannot read; it is kept unchanged and a new company cannot be started over it.");
        else if (ImGui::Button("Start career preview")) state.start("Ember Quay Company", 100000);
    } else {
        const auto here = findSector(state.location);
        ImGui::Text("%s | Funds: %ld | Day: %ld | Reputation: %ld",
            state.company.c_str(), state.funds, state.day, state.reputation);
        ImGui::TextUnformatted(here ? here->name : state.location.c_str());
        if (state.phase == Phase::board || state.phase == Phase::settled) {
            ImGui::Text("Employer: %s", reduxPreview.employer.c_str());
            ImGui::Text("Mission: %s | Payout: %ld", reduxPreview.mission.c_str(), reduxPreview.payout);
            ImGui::TextWrapped("Requires the owner's Carver V Redux edition; content has not been qualified for career, so no contract can be picked yet.");
            ImGui::BeginDisabled(!reduxPreview.approved); ImGui::Button("Pick contract"); ImGui::EndDisabled();
        } else if (state.phase == Phase::ready) {
            ImGui::TextWrapped("Contract frozen. Launch is unavailable until the mounted edition and logistics adapter are qualified.");
            ImGui::BeginDisabled(); ImGui::Button("Launch mission"); ImGui::EndDisabled();
        } else if (state.phase == Phase::debrief) {
            if (ImGui::Button("Settle contract")) LogisticsData::instance->settleCareer();   // pays the ledger once, then mirrors it
        } else ImGui::TextUnformatted("Awaiting mission debrief.");
    }
    // TODO(big62 P1): enter existing mech bay/pilot/salvage screens, feed real
    // losses/fees to finish(), then persist via LogisticsData::save before next offer.
    ImGui::End();
}
}

#pragma once
#include "logisticsdata.h"
#include "imgui.h"

namespace mc2::career {
inline bool previewVisible = false;
// Kept in the logistics front end. A Preview never calls setSingleMission,
// which clears the company (big62 P1); live adapters remain explicit TODOs.
inline void drawPreview() {
    if (!ImGui::GetCurrentContext() || !LogisticsData::instance) return;
    auto& open = previewVisible;
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 12,
        viewport->WorkPos.y + 12), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::Begin("Career entry", nullptr, ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration);
    if (ImGui::Button("Career (Preview)")) open = true;
    ImGui::End();
    if (!open) return;
    ImGui::SetNextWindowSize(ImVec2(480, 360), ImGuiCond_FirstUseEver);
    ImGui::Begin("Carver V career (Preview)", &open, ImGuiWindowFlags_NoSavedSettings);
    auto& state = LogisticsData::instance->career;
    ImGui::TextWrapped("Start company > Pick contract > Launch > Debrief > Settle > Next contract");
    ImGui::TextWrapped("Preview: mission launch and logistics roster transfer are under construction.");
    if (state.phase == Phase::inactive) {
        if (ImGui::Button("Start career preview")) state.start("Ember Quay Company", 100000);
    } else {
        ImGui::Text("%s | Funds: %ld | Day: %ld | Reputation: %ld",
            state.company.c_str(), state.funds, state.day, state.reputation);
        ImGui::TextUnformatted(sector[0].name);
        if (state.phase == Phase::board || state.phase == Phase::settled) {
            ImGui::Text("Employer: %s", reduxPreview.employer.c_str());
            ImGui::Text("Mission: %s | Payout: %ld", reduxPreview.mission.c_str(), reduxPreview.payout);
            ImGui::TextWrapped("Requires the owner's Carver V Redux edition; content has not been qualified for career.");
            if (ImGui::Button("Pick preview contract")) {
                auto source = reduxPreview;
                source.fingerprint = "preview-only-unqualified";
                state.accept({state.nextId, source, 1});
            }
        } else if (state.phase == Phase::ready) {
            ImGui::TextWrapped("Contract frozen. Launch is unavailable until the mounted edition and logistics adapter are qualified.");
            ImGui::BeginDisabled(); ImGui::Button("Launch mission"); ImGui::EndDisabled();
        } else if (state.phase == Phase::debrief) {
            if (ImGui::Button("Settle contract")) state.settle(state.contract->id);
        } else ImGui::TextUnformatted("Awaiting mission debrief.");
    }
    // TODO(big62 P1): enter existing mech bay/pilot/salvage screens, feed real
    // losses/fees to finish(), then persist via LogisticsData::save before next offer.
    ImGui::End();
}
}

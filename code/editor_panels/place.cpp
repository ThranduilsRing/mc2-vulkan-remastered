#include "../game_editor_internal.h"
#include "../mechcmd2_internal.h"
#include "imgui.h"
#include "UiScript.h"
#include <cstdio>

namespace game_editor::detail {
void drawPlacement() {
    if (ImGui::Begin("Place Tool", &placementOpen)) {
        if (!placementPolicy || !placementCatalog) {
            ImGui::TextUnformatted("Object catalog or pilot tables unavailable");
        } else {
            ImGui::InputText("Search objects", placementSearch, sizeof placementSearch);
            const auto search = identifier(placementSearch);
            if (ImGui::BeginCombo("Object type", placementEntry ? placementEntry->displayName.c_str() : "Select an object")) {
                for (const auto& entry : placementCatalog->entries()) {
                    if (identifier(entry.displayName).find(search) == std::string::npos &&
                        identifier(entry.stem).find(search) == std::string::npos) continue;
                    ImGui::PushID(&entry);
                    const auto label = entry.displayName + "###" + entry.stem;
                    if (ImGui::Selectable(label.c_str(), placementEntry == &entry)) {
                        placementEntry = &entry;
                        placementVariant = 0;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::SliderInt("Player", &placementPlayer, 0, 7);
            if (placementEntry && !placementEntry->variants.empty()) {
                const auto label = std::to_string(placementVariant);
                if (ImGui::BeginCombo("Variant", label.c_str())) {
                    for (const auto& variant : placementEntry->variants)
                        if (ImGui::Selectable(variant.name.c_str(), placementVariant == variant.index))
                            placementVariant = variant.index;
                    ImGui::EndCombo();
                }
            }
            ImGui::BeginDisabled(!placementEntry);
            if (ImGui::Button(placementArmed ? "Cancel placement" : "Place on map")) {
                placementArmed = !placementArmed;
                areaPick = {};
                waypointPick = {};
            }
            ImGui::EndDisabled();
            if (placementArmed) ImGui::TextUnformatted("Click a terrain location");
        }
    }
    ImGui::End();
    if (!placementOpen) placementArmed = false;
}
void placeObject(const glm::vec3& hit) {
    const auto* mapping = document->find("Player" + std::to_string(placementPlayer), "DefaultTeam");
    const auto* team = mapping && mapping->value.size() == 1 ? std::get_if<std::int64_t>(&mapping->value[0]) : nullptr;
    if (!team || *team < 0 || *team >= 8) {
        status = "Selected player has no valid team";
        return;
    }
    const PlacementChoice choice{placementPlayer, static_cast<std::int32_t>(*team), {{hit.x, hit.y, hit.z}, 0}, placementVariant};
    auto placed = placementPolicy->make(*document, *placementEntry, choice)
        .and_then([](const PlacementPlan& plan) { return plan.insert(*history); });
    if (!placed) { result(std::unexpected(placed.error())); return; }
    selected = *placed;
    placementArmed = false;
    reload = true;
    status = "Object placed";
    if (ui_script::enabled())
        std::fprintf(stderr, "Editor placed: stem=%s id=%llu\n", placementEntry->stem.c_str(),
            static_cast<unsigned long long>(selected.value));
}
}

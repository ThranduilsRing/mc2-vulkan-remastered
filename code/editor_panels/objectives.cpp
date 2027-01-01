#include "../game_editor_internal.h"
#include "../mechcmd2_internal.h"
#include "imgui.h"
#include <algorithm>
#include <array>

namespace game_editor::detail {
namespace {
void drawConditions(const editor::document::Objective& objective, std::size_t list) {
    const auto schema = conditionSchema();
    static std::array<ConditionSpecies, 2> choices{ConditionSpecies::elapsed, ConditionSpecies::elapsed};
    auto& species = choices[list / 2];
    const auto chosen = std::ranges::find(schema, species, &ConditionSpec::species);
    if (ImGui::BeginCombo("Condition type", chosen->name.data(), ImGuiComboFlags_HeightLargest)) {
        for (const auto& spec : schema)
            if (ImGui::Selectable(spec.name.data(), species == spec.species)) species = spec.species;
        ImGui::EndCombo();
    }
    const auto spec = std::ranges::find(schema, species, &ConditionSpec::species);
    ImGui::BeginDisabled(spec->reference && !document->entity(selected));
    const bool added = ImGui::Button("Add condition");
    ImGui::EndDisabled();
    if (spec->reference) ImGui::TextWrapped("Select the target in the scene or outliner.");
    if (added) {
        result(history->addObjectiveCondition(objective.section, list, species,
            spec->reference ? std::optional{selected} : std::nullopt).transform([](NodeId) {}));
        return;
    }
    for (const auto& entry : objective.entries[list]) {
        const auto current = std::get_if<ConditionSpecies>(&entry.species);
        const auto info = current ? std::ranges::find(schema, *current, &ConditionSpec::species) : schema.end();
        ImGui::PushID(std::to_string(entry.section.value).c_str());
        if (!ImGui::TreeNode("##condition", "%s", info != schema.end() ? info->name.data() : "Legacy condition")) {
            ImGui::PopID();
            continue;
        }
        bool edited = false;
        if (ImGui::Button("Delete condition")) {
            result(history->deleteObjectiveEntry(entry.section));
            edited = true;
        } else {
            ImGui::SameLine();
            ImGui::BeginDisabled(!current || *current == species || !entry.policy.empty() ||
                (spec->reference && !document->entity(selected)));
            const bool changeType = ImGui::Button("Use condition type above");
            ImGui::EndDisabled();
            if (changeType) {
                result(history->changeObjectiveCondition(entry.section, species,
                    spec->reference ? std::optional{selected} : std::nullopt).transform([](NodeId) {}));
                edited = true;
            }
            if (!edited && info != schema.end() && info->reference) {
                if (entry.reference.target)
                    ImGui::Text("Target ID %llu", static_cast<unsigned long long>(entry.reference.target->value));
                else ImGui::TextUnformatted(entry.reference.reason.data());
                ImGui::BeginDisabled(!document->entity(selected));
                const bool retarget = ImGui::Button("Use selected object");
                ImGui::EndDisabled();
                if (retarget) {
                    result(history->resolveObjectiveEntry(entry.section, selected, true));
                    edited = true;
                }
            }
            if (!edited && entry.policy.empty()) {
                const auto fields = objectivePayloadSchema(entry);
                if (std::ranges::any_of(fields, [](const auto& field) { return field.key == "TargetCenterX"; })) {
                    if (ImGui::Button("Pick center on map")) { areaPick = entry.section; placementArmed = false; waypointPick = {}; }
                    if (areaPick == entry.section) ImGui::TextWrapped("Click the terrain to set the center.");
                }
                for (std::size_t i = 0; i < std::min(fields.size(), entry.payload.size()); ++i) {
                    auto value = editValue(fields[i].key, entry.payload[i]);
                    if (!value) continue;
                    result(history->setObjectivePayload(entry.section, fields[i].key, std::move(*value)));
                    edited = true;
                    break;
                }
            }
        }
        ImGui::TreePop();
        ImGui::PopID();
        if (edited) return;
    }
}

void drawObjectives() {
    static NodeId selection;
    static int team = 0;
    const auto previous = selection;
    if (ImGui::SliderInt("Team", &team, 0, 7)) areaPick = {};
    if (ImGui::Button("Add objective")) {
        auto added = history->addObjective(team);
        if (added) selection = *added;
        result(std::move(added).transform([](NodeId) {}));
    }
    const auto label = [](const editor::document::Objective& objective) {
        const auto* title = document->objectiveScalar(objective.section, "Title");
        return std::to_string(objective.exportedIndex + 1) + ". " +
            (title ? std::get<std::string>(title->value) : std::string{});
    };
    const auto* objective = document->objective(selection);
    if (objective && objective->team != static_cast<unsigned>(team)) objective = nullptr;
    if (ImGui::BeginCombo("Objective", objective ? label(*objective).c_str() : "Select objective")) {
        for (const auto& item : document->objectives()) {
            if (item.team != static_cast<unsigned>(team)) continue;
            ImGui::PushID(std::to_string(item.section.value).c_str());
            if (ImGui::Selectable(label(item).c_str(), selection == item.section)) {
                selection = item.section;
                objective = &item;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (selection != previous || !objective) areaPick = {};
    if (!objective) return;
    if (ImGui::Button("Delete objective")) {
        result(history->deleteObjective(selection));
        areaPick = {};
        return;
    }
    const auto* priority = document->objectiveScalar(selection, "Priority");
    bool primary = priority && std::get<std::int64_t>(priority->value) == 1;
    if (ImGui::Checkbox("Primary objective", &primary)) {
        result(history->setObjectiveScalar(selection, "Priority", std::int64_t{primary ? 1 : 2}));
        return;
    }
    for (auto key : {"Title", "Description"}) {
        if (const auto* field = document->objectiveScalar(selection, key)) {
            if (auto value = editValue(key, field->value)) {
                ObjectiveTextDraft text;
                text.literal = std::get<std::string>(std::move(*value));
                result(history->setObjectiveText(selection, key, text));
                return;
            }
        }
    }
    for (const auto list : {std::size_t{0}, std::size_t{2}}) {
        if (!ImGui::CollapsingHeader(list ? "Failure conditions" : "Success conditions")) continue;
        ImGui::PushID(static_cast<int>(list));
        const auto before = document->revision();
        drawConditions(*objective, list);
        ImGui::PopID();
        if (before != document->revision()) return;
    }
}

void drawObjectivesGlue() {
    ImGui::SetNextWindowSize(ImVec2(430, 520), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Objectives", &objectivesOpen)) drawObjectives();
    ImGui::End();
    if (!objectivesOpen) areaPick = {};
}
void tickObjectives() { if (!objectivesOpen) areaPick = {}; }
}
const Panel objectivesPanel{"Objectives", &objectivesOpen, drawObjectivesGlue, tickObjectives, nullptr, nullptr};
}

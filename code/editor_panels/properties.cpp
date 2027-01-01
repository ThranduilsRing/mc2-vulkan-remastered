#include "../game_editor_internal.h"
#include "../mechcmd2_internal.h"
#include "team.h"
#include "imgui.h"
#include <algorithm>
#include <array>

namespace game_editor::detail {
void drawTeam(const Entity& entity) {
    if (entity.packetRecord && (!placementCatalog ||
        std::ranges::none_of(placementCatalog->entries(), [&](const auto& entry) {
            return entry.id == entity.objectNumber && entry.alignable;
        }))) return;
    const auto preview = entity.team < 0 ? "Neutral" : "Team " + std::to_string(entity.team);
    if (!ImGui::BeginCombo("Alignment", preview.c_str())) return;
    for (long team = entity.packetRecord ? -1L : 0L; team < MAX_TEAMS; ++team) {
        if (team >= 0 && !Team::teams[team]) continue;
        const auto label = team < 0 ? "Neutral" : "Team " + std::to_string(team);
        if (ImGui::Selectable(label.c_str(), team == entity.team) && team != entity.team)
            result(history->setTeam(entity.id, team));
    }
    ImGui::EndCombo();
}
void drawObjectProperties(const Entity& entity) {
    if (!ImGui::CollapsingHeader("Object Properties")) return;
    const auto change = [&](std::string_view key, editor::document::Scalar value) {
        auto edit = history->setObjectProperty(entity.id, key, std::move(value));
        reload |= edit.has_value();
        result(std::move(edit));
    };
    bool damaged = entity.damaged;
    if (ImGui::Checkbox("Damaged", &damaged)) change("Damage", damaged);
    const CatalogEntry* type = nullptr;
    if (placementCatalog) {
        const auto& entries = placementCatalog->entries();
        const auto entry = std::ranges::find_if(entries, [&](const CatalogEntry& candidate) {
            return candidate.id == entity.objectNumber && (!entity.csvFile || entity.csvFile->empty() ||
                identifier(candidate.stem) == identifier(*entity.csvFile));
        });
        if (entry != entries.end()) type = &*entry;
        if (type && type->family != ObjectFamily::marker && ImGui::BeginCombo("Object Type", type->displayName.c_str())) {
            for (const auto& option : entries) {
                if (option.family != type->family || option.runtimeClass != type->runtimeClass || option.alignable != type->alignable) continue;
                const auto label = option.displayName + "###type_" + option.stem;
                if (ImGui::Selectable(label.c_str(), &option == type) && &option != type) {
                    auto edit = history->changeObjectType(entity.id, *type, option);
                    reload |= edit.has_value();
                    result(std::move(edit));
                }
            }
            ImGui::EndCombo();
        }
    }
    if (!entity.section) return;
    const auto number = [&](std::string_view key, std::int64_t fallback) {
        const auto* field = document->find(*entity.section, key);
        const auto* value = field && field->value.size() == 1 ? std::get_if<std::int64_t>(&field->value[0]) : nullptr;
        return value ? *value : fallback;
    };
    bool repair = number("SelfRepairBehavior", 1) != 0;
    ImGui::TextDisabled("Self Repair: %s (legacy field, ignored by game)", repair ? "enabled" : "disabled");
    auto squad = number("SquadNum", 0);
    if (ImGui::InputScalar("Squad", ImGuiDataType_S64, &squad, nullptr, nullptr, nullptr, ImGuiInputTextFlags_EnterReturnsTrue))
        change("SquadNum", squad);
    const auto lance = document->lance(entity.id);
    int group = lance ? (*lance)[0] : -1;
    if (ImGui::InputInt("Lance (-1 unassigned)", &group, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue)) {
        auto edit = history->assignLance(entity.id, group);
        reload |= edit.has_value();
        result(std::move(edit));
    }
    if (lance) ImGui::Text("Mate %d", (*lance)[1]);
    for (const auto& [key, label, fallback] : {std::tuple{"BaseColor", "Base Color", 0xffffffu},
            {"HighlightColor1", "Highlight 1", 0xc0c0c0u}, {"HighlightColor2", "Highlight 2", 0x808080u}}) {
        auto color = static_cast<std::uint32_t>(number(key, fallback));
        if (ImGui::InputScalar(label, ImGuiDataType_U32, &color, nullptr, nullptr, "%08X",
                ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_EnterReturnsTrue))
            change(key, static_cast<std::int64_t>(color));
    }
    if (type && !type->variants.empty()) {
        const auto variant = number("VariantNumber", 0);
        const auto current = std::ranges::find(type->variants, variant, &CatalogVariant::index);
        const auto preview = current == type->variants.end() ? std::to_string(variant) : current->name;
        if (ImGui::BeginCombo("Variant", preview.c_str())) {
            for (const auto& option : type->variants)
                if (ImGui::Selectable(option.name.c_str(), option.index == variant) && option.index != variant)
                    change("VariantNumber", static_cast<std::int64_t>(option.index));
            ImGui::EndCombo();
        }
    }
    if (placementPolicy && entity.warrior) {
        const auto* field = document->find(*entity.warrior, "Profile");
        const auto* value = field && field->value.size() == 1 ? std::get_if<std::string>(&field->value[0]) : nullptr;
        const auto profile = value ? *value : std::string{};
        if (ImGui::BeginCombo("Warrior Profile", profile.empty() ? "Select a pilot" : profile.c_str())) {
            for (const auto& pilot : placementPolicy->pilots(entity.team == 0))
                if (ImGui::Selectable(pilot.profile.c_str(), pilot.profile == profile) && pilot.profile != profile)
                    change("Profile", pilot.profile);
            ImGui::EndCombo();
        }
    }
}
void drawNavigation(const Entity& entity, std::optional<PatrolPath>& route) {
    const auto marker = document->markerReference(entity.id);
    if (marker && *marker) {
        const auto* field = document->find(**marker, "radius");
        if (field && field->value.size() == 1) {
            const auto* real = std::get_if<double>(&field->value[0]);
            const auto* integer = std::get_if<std::int64_t>(&field->value[0]);
            auto radius = real ? *real : integer ? static_cast<double>(*integer) : 0.0;
            if (ImGui::InputDouble("Marker Radius", &radius, 0, 0, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue)) {
                auto changed = history->setMarkerRadius(entity.id, radius);
                reload |= changed.has_value();
                result(std::move(changed));
            }
        }
    }
    if (!entity.section) return;
    if (!ImGui::CollapsingHeader("Patrol Path")) {
        if (waypointPick == entity.id) waypointPick = {};
        return;
    }
    ImGui::BeginDisabled(route && route->points.size() >= 8);
    if (ImGui::Button(waypointPick == entity.id ? "Cancel Waypoint" : "Place Waypoint")) {
        waypointPick = waypointPick == entity.id ? EntityId{} : entity.id;
        areaPick = {};
        placementArmed = false;
    }
    ImGui::EndDisabled();
    if (waypointPick == entity.id) ImGui::TextUnformatted("Click a terrain location");
    if (!route) return;
    auto path = *route;
    bool changed = ImGui::Checkbox("Loop", &path.loop);
    changed |= ImGui::SliderInt("Stance", &path.stance, 0, 5);
    for (std::size_t i = 0; i < path.points.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const auto& point = path.points[i];
        ImGui::Text("%zu   %.0f, %.0f, %.0f", i + 1, point.position[0], point.position[1], point.position[2]);
        ImGui::SameLine();
        ImGui::BeginDisabled(i == 0);
        const bool move = ImGui::SmallButton("Move Up");
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton("Remove");
        ImGui::PopID();
        if (move) { std::swap(path.points[i], path.points[i - 1]); changed = true; break; }
        if (remove) { path.points.erase(path.points.begin() + i); changed = true; break; }
    }
    if (changed) {
        route = path.points.empty() ? std::nullopt : std::optional{std::move(path)};
        result(history->setPatrolPath(std::span{&entity.id, 1}, route));
    }
}
std::optional<editor::document::Scalar> editValue(std::string_view label, editor::document::Scalar value) {
    constexpr auto enter = ImGuiInputTextFlags_EnterReturnsTrue;
    if (auto* number = std::get_if<std::int64_t>(&value)) {
        if (ImGui::InputScalar(label.data(), ImGuiDataType_S64, number, nullptr, nullptr, nullptr, enter)) return value;
        return {};
    }
    if (auto* real = std::get_if<double>(&value)) {
        if (ImGui::InputDouble(label.data(), real, 0, 0, "%.9g", enter)) return value;
        return {};
    }
    if (auto* flag = std::get_if<bool>(&value)) {
        if (ImGui::Checkbox(label.data(), flag)) return value;
        return {};
    }
    auto& text = std::get<std::string>(value);
    std::array<char, objectiveTextLimit + 1> buffer{};
    if (text.size() >= buffer.size()) {
        ImGui::TextWrapped("%s: %s", label.data(), text.c_str());
        return {};
    }
    std::copy(text.begin(), text.end(), buffer.begin());
    if (!ImGui::InputText(label.data(), buffer.data(), buffer.size(), enter)) return {};
    text = buffer.data();
    return value;
}
}

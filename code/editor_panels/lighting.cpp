#include "../game_editor_internal.h"
#include "../mechcmd2_internal.h"
#include "imgui.h"
#include "../../GameOS/gameos/visual_tuning_profile.h"
#include <cmath>
#include <cstring>

namespace game_editor::detail {
namespace {
void drawLighting() {
    ImGui::SetNextWindowSize(ImVec2(500, 815), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Lighting and Time of Day", &lightingOpen)) {
        std::string_view section;
        for (const auto& spec : lightingFields()) {
            if (section != spec.section) {
                section = spec.section;
                ImGui::SeparatorText(section == "Cameras" ? "Sun, Ambient and Fog" :
                    section == "TheSky" ? "Sky" : "Water");
            }
            const editor::document::Field* field = nullptr;
            if (!spec.dayKey.empty() && document->find(spec.section, "DayToNightTime"))
                field = document->find(spec.section, spec.dayKey);
            if (!field) field = document->find(spec.section, spec.key);
            double value = spec.key == "SkyNumber" ? mission->theSkyNumber : 0.0;
            if (field && field->value.size() == 1) {
                if (const auto* real = std::get_if<double>(&field->value[0])) value = *real;
                if (const auto* integer = std::get_if<std::int64_t>(&field->value[0]))
                    value = spec.alphaByte ? (*integer >> 24) & 255 : *integer;
            }
            auto sun = visualTuning_sunValue(spec.sunKey);
            if (const auto edit = sunEdits.find(std::string(spec.sunKey)); edit != sunEdits.end()) {
                const auto& [editKey, editValue] = *edit;
                (void)editKey;
                sun = editValue;
            }
            if (sun) value = *sun;
            std::optional<editor::document::Scalar> changed;
            if (spec.key == "FogColor") {
                const auto rgb = static_cast<unsigned>(value);
                float color[] = {((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f};
                if (ImGui::ColorEdit3(spec.label.data(), color, ImGuiColorEditFlags_Uint8 | ImGuiColorEditFlags_NoInputs)) {
                    const auto byte = [](float channel) { return std::lround(channel * 255.f); };
                    changed = std::int64_t{(byte(color[0]) << 16) | (byte(color[1]) << 8) | byte(color[2])};
                }
            } else {
                changed = editValue(spec.label, spec.prefix == "f" ? editor::document::Scalar{value} :
                    editor::document::Scalar{static_cast<std::int64_t>(value)});
            }
            if (!changed) continue;
            const double number = spec.prefix == "f" ? std::get<double>(*changed) : std::get<std::int64_t>(*changed);
            if (sun) {
                const auto minimum = spec.sunKey == "sunPitch" ? 26.0 : spec.minimum;
                if (std::isfinite(number) && number >= minimum && number <= spec.maximum)
                    sunEdits[std::string(spec.sunKey)] = static_cast<float>(number);
                else status = "Lighting value out of range";
            } else {
                auto edit = history->setLighting(spec.key, number);
                reload |= edit.has_value();
                result(std::move(edit));
            }
        }
        ImGui::SeparatorText("Time of Day");
        ImGui::TextWrapped("Save to apply the curve. Missions using the same scenario script share its lighting profile.");
        if (ImGui::Button("New Curve") && !todDraft[0]) {
            std::strcpy(todDraft.data(), R"({"start":0,"rate":0,"keys":[{"t":0,"sunPitch":30},{"t":1,"sunPitch":60}]})");
            todEdited = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear Curve") && todDraft[0]) { todDraft[0] = '\0'; todEdited = true; }
        todEdited |= ImGui::InputTextMultiline("Curve JSON", todDraft.data(), todDraft.size(), ImVec2(0, 115));
    }
    ImGui::End();
}

void drawLightingGlue() { if (document) drawLighting(); }
}
const Panel lightingPanel{"Lighting", &lightingOpen, drawLightingGlue, nullptr, nullptr, nullptr};
}

#include "../game_editor_internal.h"
#include "../mechcmd2_internal.h"
#include "imgui.h"
#include <algorithm>
#include <array>

namespace game_editor::detail {
namespace {
void drawMissionSettings() {
    ImGui::SetNextWindowSize(ImVec2(520, 640), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Mission Settings", &missionSettingsOpen)) {
        for (const auto& spec : missionSettingFields()) {
            const auto* field = document->find("MissionSettings", spec.key);
            editor::document::Scalar value = std::int64_t{static_cast<std::int64_t>(spec.minimum)};
            if (spec.prefix == "st") value = std::string{};
            else if (spec.prefix == "b") value = false;
            else if (spec.prefix == "f") value = spec.minimum;
            if (field && field->value.size() == 1) {
                const auto& authored = field->value[0];
                if (authored.index() == value.index()) value = authored;
                else if (const auto* number = std::get_if<std::int64_t>(&authored)) {
                    if (spec.prefix == "f") value = static_cast<double>(*number);
                    else if (spec.prefix == "b") value = *number != 0;
                }
            }
            std::optional<editor::document::Scalar> changed;
            if (spec.key == "Blurb" || spec.key == "Blurb2") {
                auto text = std::get<std::string>(value);
                std::erase(text, '\r');
                std::array<char, objectiveTextLimit + 1> buffer{};
                if (text.size() < buffer.size()) {
                    std::ranges::copy(text, buffer.begin());
                    if (ImGui::InputTextMultiline(spec.label.data(), buffer.data(), buffer.size(), ImVec2(0, 75),
                            ImGuiInputTextFlags_CtrlEnterForNewLine | ImGuiInputTextFlags_EnterReturnsTrue))
                        changed = std::string(buffer.data());
                } else ImGui::TextWrapped("%s", text.c_str());
            } else changed = editValue(spec.label, std::move(value));
            if (changed) {
                auto edit = history->setMissionSetting(spec.key, std::move(*changed));
                reload |= edit.has_value();
                result(std::move(edit));
            }
        }
    }
    ImGui::End();
}

void drawMissionSettingsGlue() { drawMissionSettings(); }
}
const Panel missionPanel{"Mission Settings", &missionSettingsOpen, drawMissionSettingsGlue, nullptr, nullptr, nullptr};
}

#include "mods_window.h"
#include "imgui.h"
#include "Platform/Process.hpp"
#include "net/user_paths.h"
#include "../GuiRuntime/ModsModel.h"
#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace mc2::modsmenu {
namespace {
bool windowOpen = false, windowDrawn = false;
std::vector<PlayerFrontEnd::modsmodel::PackRow> rows;
PlayerFrontEnd::modsmodel::Saved saved;
bool loaded = false;
std::string error;

void reload() {
    saved = PlayerFrontEnd::modsmodel::readSaved(mc2::options::cfg::readTextFile(mc2::net::userFile("options.cfg").c_str()),
        PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps());
    rows = PlayerFrontEnd::modsmodel::listPacks("mods", saved.deps);
    loaded = true;
}
}

bool suppressMenuUpdate() {
    if (!windowOpen) return false;
    if (windowDrawn) { windowDrawn = false; return true; }
    windowOpen = false;   // a window that stopped being drawn can never soft-lock the menu
    return false;
}
void closeWindow() { windowOpen = windowDrawn = loaded = false; }

void drawWindow() {
    if (!ImGui::GetCurrentContext()) return;
    using namespace PlayerFrontEnd;
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 12, viewport->WorkPos.y + 56), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::Begin("Mods entry", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration);
    if (ImGui::Button("MODS") && !windowOpen) { windowOpen = true; loaded = false; }
    ImGui::End();
    if (!windowOpen) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) { windowOpen = false; return; }
    windowDrawn = true;
    if (!loaded) reload();
    const float uiScale = std::max(1.0f, viewport->WorkSize.y / 1080.0f);
    ImGui::SetNextWindowSize(ImVec2(520 * uiScale, 380 * uiScale), ImGuiCond_FirstUseEver);
    ImGui::Begin("Mods", &windowOpen, ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextWrapped("Choices apply the next time the game starts.");
    ImGui::SeparatorText("Installed packs");
    if (rows.empty()) ImGui::TextUnformatted("No packs found in the mods folder.");
    const auto nameShared = [&](const std::string& name) {
        return std::count_if(rows.begin(), rows.end(), [&](const auto& row) { return row.name == name; }) > 1;
    };
    for (const auto& row : rows) {
        if (nameShared(row.name)) ImGui::Text("%s [%s]%s", row.name.c_str(), row.id.c_str(), row.enabled ? " (on)" : "");
        else ImGui::Text("%s%s", row.name.c_str(), row.enabled ? " (on)" : "");
        ImGui::Indent();
        if (row.status.empty()) ImGui::TextUnformatted("Ready");
        else ImGui::TextWrapped("Problem: %s", row.status.c_str());
        ImGui::Unindent();
    }
    ImGui::SeparatorText("Next start");
    const auto pack = modsmodel::texturePackIn(rows, saved.deps);
    if (ImGui::BeginCombo("Texture pack", pack.empty() ? "None" : pack.c_str())) {
        std::optional<std::string> picked;
        if (ImGui::Selectable("None", pack.empty())) picked = std::string();
        for (const auto& row : rows) if (row.selectableTexture()) {
            const std::string shown = nameShared(row.name) || row.name == "None" ? row.name + " [" + row.id + "]" : row.name;
            if (ImGui::Selectable((shown + "##" + row.id).c_str(), row.id == pack)) picked = row.id;
        }
        ImGui::EndCombo();
        if (picked && *picked != pack) {
            if (modsmodel::saveTexturePack(saveContentSettings, rows, saved.activeMod, saved.deps, *picked)) { error.clear(); loaded = false; }
            else error = "Could not save options.cfg.";
        }
    }
    bool generated = saved.generated;
    if (ImGui::Checkbox("Use unit and equipment stats from mods", &generated)) {
        if (modsmodel::saveGeneratedDefinitions(saveContentSettings, generated)) { error.clear(); loaded = false; }
        else error = "Could not save options.cfg.";
    }
    if (ImGui::Button("Open mods folder")) {
        std::error_code ec;
        const auto folder = std::filesystem::absolute("mods", ec);
        if (!ec) mc2::platform::OpenFolder(folder.wstring().c_str());
    }
    if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
    ImGui::End();
}
}

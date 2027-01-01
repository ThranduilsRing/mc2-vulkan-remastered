#pragma once
// UI-free model behind the Mods screen and the options panel's "Next start" rows: the installed packs with a status line, the
// texture pack pick, and the add-on default. Writes go through PlayerFrontEnd::saveContentSettings so CPrefs keeps them.
#include "PlayerFrontEnd.h"
#include "PlayerSettings.h"
#include "Gates/render_options_cfg.h"
#include "../mclib/campaign_mods.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace PlayerFrontEnd::modsmodel {
constexpr const char* kTextureGroup = "texture-quality";

struct PackRow {
    std::string id, name, kind, group, status;   // status is empty for a usable pack, else the player-facing problem text
    std::string note;                            // settings of the pack's "env" block that mods may not set (the pack still works)
    bool enabled = false;
    bool texture() const { return group == kTextureGroup; }
    // Only a pack with no validation problem and an id that stays one ModDeps entry may be picked (a comma would split into two dependencies).
    bool selectableTexture() const { return texture() && status.empty() && id.find(',') == std::string::npos; }
};

inline std::vector<PackRow> listPacks(const std::filesystem::path& modsRoot, std::string_view deps) {
    namespace fs = std::filesystem;
    std::vector<PackRow> rows;
    std::error_code ec;
    std::vector<fs::path> dirs;
    for (fs::directory_iterator i(modsRoot, ec), end; !ec && i != end; i.increment(ec))
        if (i->is_directory(ec)) dirs.push_back(i->path());
    std::sort(dirs.begin(), dirs.end());
    for (const auto& dir : dirs) {
        const auto id = dir.filename().string();
        if (id.empty() || id[0] == '.') continue;
        std::ifstream manifest(dir / "mod.json");   // data-path-seam: loose mod manifests
        const bool manifestExists = manifest.is_open();
        const auto json = manifestExists ? nlohmann::json::parse(manifest, nullptr, false) : nlohmann::json::object();
        const auto object = json.is_object() ? json : nlohmann::json::object();
        const auto text = [&](std::string_view key) { return object.contains(key) && object[key].is_string() ? object[key].get<std::string>() : std::string(); };
        bool campaigns = false, missions = false, archives = false;
        const auto hasFit = [&](const fs::path& folder) {
            std::error_code e;
            for (fs::directory_iterator i(folder, e), end; !e && i != end; i.increment(e))
                if (i->path().extension() == ".fit" || i->path().extension() == ".FIT") return true;
            return false;
        };
        campaigns = hasFit(dir / "data" / "campaign");
        missions = hasFit(dir / "data" / "missions");
        for (fs::directory_iterator i(dir, ec), end; !ec && i != end; i.increment(ec)) archives |= i->path().extension() == ".fst";
        ec.clear();
        PackRow row;
        row.id = id;
        row.name = text("name");
        if (row.name.empty()) row.name = id;
        row.kind = packKind(text("type"), id, campaigns, missions);
        row.group = text("radioGroup");
        row.enabled = contains(deps, id);
        row.status = packProblem(json.is_discarded() ? nlohmann::json(1) : json, manifestExists, fs::is_directory(dir / "data", ec), archives, id);
        if (row.status.empty()) row.status = packNameProblem(row.kind, id);
        if (object.contains("env") && object["env"].is_object())
            for (const auto& [key, value] : object["env"].items())
                if (key.starts_with("MC2_") && value.is_string() && !modMaySet(key))
                    row.note += (row.note.empty() ? "Ignored setting (mods may not set it): " : ", ") + key;
        rows.push_back(std::move(row));
    }
    return rows;
}

// What options.cfg holds for the content keys ("-" and an absent key read as empty); a key the cfg lacks falls back to the mounted value.
struct Saved {
    std::string activeMod, deps;
    bool generated = false;
};
inline std::string cfgText(std::string_view cfg, std::string_view key) {
    auto value = mc2::options::cfg::get(cfg, key).value_or("");
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
    return loadModField(value);
}
inline Saved readSaved(std::string_view cfg, std::string_view mountedMod, std::string_view mountedDeps) {
    Saved saved;
    saved.activeMod = mc2::options::cfg::get(cfg, "ActiveMod") ? cfgText(cfg, "ActiveMod") : std::string(mountedMod);
    saved.deps = mc2::options::cfg::get(cfg, "ModDeps") ? cfgText(cfg, "ModDeps") : std::string(mountedDeps);
    saved.generated = cfgText(cfg, "GeneratedDefinitions") == "1";
    return saved;
}

// The texture pack named in a dependency list ("" = none).
inline std::string texturePackIn(const std::vector<PackRow>& rows, std::string_view deps) {
    std::string pick;
    for (const auto& row : rows) if (row.texture() && contains(deps, row.id)) pick = row.id;
    return pick;
}

// The dependency list with every texture pack removed and `pick` (when non-empty) appended; other layers keep their order.
inline std::string depsWithTexturePack(const std::vector<PackRow>& rows, std::string_view deps, std::string_view pick) {
    std::string result;
    for (const auto& id : mc2::mods::split(deps)) {
        const bool texturePack = std::any_of(rows.begin(), rows.end(), [&](const PackRow& r) { return r.id == id && r.texture(); });
        if (!texturePack) { if (!result.empty()) result += ','; result += id; }
    }
    if (!pick.empty()) { if (!result.empty()) result += ','; result += pick; }
    return result;
}

// Persist the texture pack pick (callers pass PlayerFrontEnd::saveContentSettings); `activeMod` is rewritten unchanged because the game stores both keys together.
using Writer = bool (*)(const std::vector<std::pair<std::string, std::string>>&);
inline bool saveTexturePack(Writer save, const std::vector<PackRow>& rows, std::string_view activeMod, std::string_view deps, std::string_view pick) {
    return save && save({{"ActiveMod", std::string(activeMod)}, {"ModDeps", depsWithTexturePack(rows, deps, pick)}});
}
// The generated unit/equipment definitions add-on default (read at the next start).
inline bool saveGeneratedDefinitions(Writer save, bool on) {
    return save && save({{"GeneratedDefinitions", on ? "1" : "0"}});
}
}

#pragma once
#include "campaign_mods.h"
#include "../GameOS/gameos/load_scope.h"
#include <filesystem>
#include <fstream>
#include "../3rdparty/include/nlohmann/json.hpp"
namespace mc2::mods {
inline std::set<std::string> files(const std::filesystem::path& root, std::string_view id, std::set<std::string>& visited) {
    std::set<std::string> result;
    const auto [position, inserted] = visited.emplace(id);
    if (!inserted) return result;
    const auto dir = root / id;
    std::ifstream stream(dir / "mod.json");
    auto json = nlohmann::json::parse(stream, nullptr, false);
    if (json.is_object() && json.contains("dependencies") && json["dependencies"].is_array())
        for (const auto& dep : json["dependencies"]) if (dep.is_string()) {
            const auto ids = split(dep.get<std::string>());
            if (ids.size() == 1) result.merge(files(root, ids.front(), visited));
        }
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(dir / "data", ec), end; it != end && !ec; it.increment(ec)) {
        if (it->path().filename().string().starts_with('.')) { if (it->is_directory(ec)) it.disable_recursion_pending(); continue; }
        if (!it->is_regular_file(ec)) {
            if (mc2::load::checkpoint) mc2::load::checkpoint();   // a whole add-on tree is walked inside a mod switch: pump per directory
            continue;
        }
        auto key = it->path().lexically_relative(dir).generic_string();
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        result.insert(std::move(key));
    }
    return result;
}
// Every pack the mod.json of `id` asks for, and what those ask for.
inline void needs(const std::filesystem::path& root, std::string_view id, std::set<std::string>& out) {
    std::ifstream stream(root / id / "mod.json");
    const auto json = nlohmann::json::parse(stream, nullptr, false);
    if (json.is_object() && json.contains("dependencies") && json["dependencies"].is_array())
        for (const auto& dep : json["dependencies"]) if (dep.is_string())
            if (const auto ids = split(dep.get<std::string>()); ids.size() == 1 && out.insert(ids.front()).second) needs(root, ids.front(), out);
}
// A pack of units: it says so, or it has a unit definition or an object table besides the weapon and effect tables.
inline bool addsUnits(const nlohmann::json& manifest, const std::set<std::string>& files) {
    if (manifest.contains("capabilities") && manifest["capabilities"].is_array())
        for (const auto& c : manifest["capabilities"]) if (c == "package_chassis") return true;
    return std::any_of(files.begin(), files.end(), [](std::string_view f) {
        return f.starts_with("data/defs/units/") ||
               (f.starts_with("data/objects/") && f.ends_with(".csv") && !f.ends_with("/compbas.csv") && !f.ends_with("/effects.csv"));
    });
}
inline std::vector<Addon> catalogue(const std::filesystem::path& root) {
    std::vector<Addon> out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(root, ec), end; it != end && !ec; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        const auto id = it->path().filename().string();
        // Worked examples, imported rosters and graphics are not player gameplay choices. The MC2X/MCO
        // compatibility bases stay listed: the player picks them as "MC2X/MCO mechs and models" for a stock campaign.
        if (id.starts_with("sample_") || autoPack(id)) continue;
        if (id == "magic-brain-1.45") continue; // the AI rule owns the profile (vfs refuses to mount it as an add-on)
        if (split(id).size() != 1 || id.starts_with('.')) continue;
        std::ifstream stream(it->path() / "mod.json");
        const auto json = nlohmann::json::parse(stream, nullptr, false);
        if (!json.is_object()) continue;
        // A key of another type falls back to its default: json.value() throws and closed the game at start.
        const auto text = [&](const char* key, std::string fallback = {}) {
            const auto found = json.find(key);
            return found != json.end() && found->is_string() ? found->get<std::string>() : fallback;
        };
        const auto type = text("type");
        if (type == "campaign" || !text("campaign").empty()) continue;
        // Per-campaign extras (mc2x-compat/mco-compat over compat-core) mount with their campaign, never as a pick.
        if (const auto hidden = json.find("hidden"); hidden != json.end() && hidden->is_boolean() && hidden->get<bool>()) continue;
        // Texture packs belong to Graphics Options and bundled art stays automatic. Other art add-ons (models, effects) and the
        // MC2X/MCO compatibility bases are player choices here and mount through the same selected-layers path.
        if (id == "mc2-industrial-kit" || id == "mc2-vehicle-kit" || type == "textures" || type == "texture" ||
            text("radioGroup") == "texture-quality") continue;
        std::set<std::string> visited;
        auto keys = files(root, id, visited);
        const bool units = addsUnits(json, keys);
        out.push_back({id, text("name", id), text("description"), std::move(keys), std::vector<std::string>(visited.begin(), visited.end()), type == "dependency", units});
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return out;
}
} // namespace mc2::mods

#pragma once
#include "campaign_mods.h"
#include "pak_zip.h"
#include "Platform/DataPath.hpp"
#include "../GameOS/gameos/load_scope.h"
#include <filesystem>
#include <fstream>
#include "../3rdparty/include/nlohmann/json.hpp"
namespace mc2::mods {
inline std::set<std::string> files(const std::filesystem::path& root, std::string_view id, std::set<std::string>& visited, Addon& addon) {
    std::set<std::string> result;
    const auto [position, inserted] = visited.emplace(id);
    if (!inserted) return result;
    addon.layers.emplace_back(id);
    const auto dir = root / id;
    std::ifstream stream(dir / "mod.json");
    auto json = nlohmann::json::parse(stream, nullptr, false);
    const bool graphics = json.is_object() &&
        (json["type"] == "texture" || json["type"] == "textures" || json["radioGroup"] == "texture-quality");
    if (!graphics && !compatBase(id) && id != "mc2-industrial-kit" && id != "mc2-vehicle-kit")
        addon.managed.emplace(id);
    if (json.is_object() && json.contains("dependencies") && json["dependencies"].is_array())
        for (const auto& dep : json["dependencies"]) if (dep.is_string()) {
            const auto ids = split(dep.get<std::string>());
            if (ids.size() == 1) result.merge(files(root, ids.front(), visited, addon));
        }
    std::string owner(id);
    const auto add = [&](std::string key) {
        addon.owners[key].insert(owner);
        result.insert(std::move(key));
    };
    const auto archive = [&](const std::filesystem::path& path) {
        mc2::vfs::PakZip pak(path.string());
        if (!pak.valid()) return;
        for (const auto& [key, entry] : pak.entries()) {
            if (!key.starts_with("data/")) continue;
            if (key.ends_with(".tga.ktx2") || key.ends_with(".png.ktx2") || key.ends_with(".jpg.ktx2"))
                add(key.substr(0, key.size() - 5));
            else add(key);
        }
    };
    std::error_code ec;
    const auto parts = [&](const std::filesystem::path& stem, const std::string& shared) {
        for (unsigned part = 1; ; ++part) {
            const auto path = stem.string() + (part == 1 ? "" : "-" + std::to_string(part)) + ".mc2pak";
            if (std::filesystem::is_regular_file(path, ec)) {
                // Same owner name as the .release-packs route gives this archive, so one archive never conflicts with itself.
                if (!shared.empty()) owner = shared + (part == 1 ? "" : "-" + std::to_string(part));
                archive(path);
            }
            else if (part > 1) break;
        }
    };
    const auto digits = [](std::string_view n) {
        return !n.empty() && n.find_first_not_of("0123456789") == std::string_view::npos;
    };
    std::ifstream list(dir / ".release-packs");
    if (list) {
        for (std::string name; list >> name; ) {
            if (!name.ends_with(".mc2pak")) continue;
            const auto stem = name.substr(0, name.size() - 7);
            if (stem == "mod" || (stem.starts_with("mod-") && digits(stem.substr(4)))) {
                owner = id;
                archive(dir / name);
            } else if (stem.starts_with("paks/shared-")) {
                const auto n = stem.substr(12);
                const auto dash = n.find('-');
                if (!digits(n.substr(0, dash)) || (dash != n.npos && !digits(n.substr(dash + 1)))) continue;
                owner = stem;
                archive(root.parent_path() / name);
            }
        }
    } else {
        parts(dir / "mod", "");
        std::ifstream shared(dir / ".release-shared");
        for (std::string unit; shared >> unit; ) if (unit.starts_with("shared-") && digits(unit.substr(7))) {
            parts(root.parent_path() / "paks" / unit, "paks/" + unit);
        }
    }
    owner = id;
    for (std::filesystem::recursive_directory_iterator it(dir / "data", ec), end; it != end && !ec; it.increment(ec)) {
        if (it->path().filename().string().starts_with('.')) { if (it->is_directory(ec)) it.disable_recursion_pending(); continue; }
        if (!it->is_regular_file(ec)) {
            if (mc2::load::checkpoint) mc2::load::checkpoint();   // a whole add-on tree is walked inside a mod switch: pump per directory
            continue;
        }
        auto key = it->path().lexically_relative(dir).generic_string();
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        add(std::move(key));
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
// The first pack the mod.json of `id` asks for (closure) whose data folder is not installed; empty when all are there.
// A release marker counts only when the archives it names are on disk (the VFS mounts by the same names, mclib/vfs_index.cpp).
inline bool markerPayloadThere(const std::filesystem::path& dir, const std::filesystem::path& paks, bool& marked) {
    const auto numbered = [](std::string_view n, std::string_view prefix) {
        return n.starts_with(prefix) && n.size() > prefix.size() && n.find_first_not_of("0123456789", prefix.size()) == std::string_view::npos;
    };
    std::error_code ec;
    const auto present = [&](const std::filesystem::path& path) {
        return std::filesystem::is_regular_file(mc2::platform::ResolveDataPath(path.generic_string()), ec);
    };
    bool there = true;
    if (std::ifstream shared(dir / ".release-shared"); shared) {
        marked = true;
        for (std::string unit; shared >> unit; )
            if (numbered(unit, "shared-") && !present(paks / (unit + ".mc2pak"))) there = false;
    }
    if (std::ifstream packs(dir / ".release-packs"); packs) {
        marked = true;
        for (std::string name; packs >> name; ) {
            if (!name.ends_with(".mc2pak")) continue;
            name.resize(name.size() - 7);
            if (name == "mod" || numbered(name, "mod-")) there &= present(dir / (name + ".mc2pak"));
            else if (name.starts_with("paks/shared-") || name == "paks/sound") there &= present(paks.parent_path() / (name + ".mc2pak"));
        }
    }
    return there;
}
// The first pack the mod.json of `id` asks for (closure) whose payload is not installed; empty when all are there. `paks` is the shared
// archive folder the release markers name.
inline std::string missingNeed(const std::filesystem::path& root, std::string_view id, const std::filesystem::path& paks = {}) {
    std::set<std::string> wanted;
    needs(root, id, wanted);
    const auto sharedPaks = paks.empty() ? root.parent_path() / "paks" : paks;
    std::error_code ec;
    for (const auto& pack : wanted) {
        // The VFS also mounts a pack that ships only packed data (mod*.mc2pak) or the release markers: a marker is judged by its archives.
        bool marked = false;
        bool there = markerPayloadThere(root / pack, sharedPaks, marked);
        if (!marked) {
            there = false;
            ec.clear();
            // A bare data/ folder counts only when it holds a file.
            for (std::filesystem::recursive_directory_iterator it(root / pack / "data", ec), end; !there && it != end && !ec; it.increment(ec))
                there = it->is_regular_file(ec);
            ec.clear();
            for (std::filesystem::directory_iterator it(root / pack, ec), end; !there && it != end && !ec; it.increment(ec))
                there = it->path().extension() == ".mc2pak";
        }
        if (!there) return pack;
    }
    return {};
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
        Addon addon{id, text("name", id), text("description")};
        auto keys = files(root, id, visited, addon);
        addon.units = addsUnits(json, keys);
        addon.files = std::move(keys);
        addon.base = type == "dependency";
        out.push_back(std::move(addon));
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return out;
}
} // namespace mc2::mods

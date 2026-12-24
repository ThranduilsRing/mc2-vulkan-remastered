// mclib/mc2x_catalogue.h -- the mc2x.net single-mission catalogue as mod-browser rows (MODDING-07.2).
//
// Input: data/defs/ui/mc2x_catalogue.json, written by tools/mc2x_import/mc2x_catalogue.py from
// https://mc2x.net/Gaming/Single-Missions/ (metadata only). A row is installed when mods/<mod_id> exists: mod_id is
// the folder name tools/mc2_import/import_tool.py gives an extracted installer, so an imported mission matches its
// catalogue row with no extra bookkeeping. The game never downloads or runs an installer; the browser only shows the
// row and opens the wolfman-x.net / mc2x.net link in the player's browser. Header-only (std + nlohmann) so the game
// and the unit tests share it.
#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "../3rdparty/include/nlohmann/json.hpp"

namespace mc2::mc2x_catalogue {

inline constexpr std::string_view kSchema = "mc2x-catalogue/1";

struct Entry {
    std::string title, modId, download, readme, screenshot, status;
    bool installed = false;
};

struct Catalogue {
    std::string fetched, base;   // base ("requires" in the JSON): the compat base every listed mission needs (mc2x-compat)
    std::vector<Entry> missions;
    std::string error;               // non-empty: unreadable file or wrong schema; missions is then empty
    size_t installedCount() const {
        return static_cast<size_t>(std::count_if(missions.begin(), missions.end(), [](const Entry& e) { return e.installed; }));
    }
};

inline std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// Only the two sites the catalogue comes from are ever opened from the browser.
inline bool safeLink(std::string_view url) {
    for (std::string_view prefix : {"http://www.wolfman-x.net/", "https://www.wolfman-x.net/", "https://mc2x.net/", "http://mc2x.net/"})
        if (url.size() > prefix.size() && url.substr(0, prefix.size()) == prefix) return url.find_first_of(" \"<>\\") == std::string_view::npos;
    return false;
}

// Mod ids are folder names; Windows compares them case-insensitively, so the set holds lower-case ids.
inline std::set<std::string> installedMods(const std::filesystem::path& modsRoot) {
    std::set<std::string> ids;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(modsRoot, ec), end; it != end && !ec; it.increment(ec))
        if (it->is_directory(ec)) ids.insert(lower(it->path().filename().string()));
    return ids;
}

// Single Missions list rows for catalogue missions that are not installed: the key carries the vetted download page so the
// browser can open it; text names the catalogue status. Installed missions are listed by the normal pack scan, not here.
inline constexpr std::string_view kRowKeyPrefix = "catalogue:";
inline constexpr std::string_view kRowGroup = "mc2x.net catalogue (not installed)";
inline std::string rowKey(const Entry& e) { return std::string(kRowKeyPrefix) + e.download; }
inline std::string rowText(const Entry& e) { return e.title + " [" + (e.status.empty() ? "listed" : e.status) + ", not installed, opens the web page]"; }
// The one page every catalogue row opens (never the .exe of the row): the mc2x.net Single Missions list.
inline constexpr std::string_view kListPage = "https://mc2x.net/Gaming/Single-Missions/";
// The page behind a row key; empty when the key is not a catalogue row or its download link is not one of the two vetted sites.
inline std::string rowLink(std::string_view key) {
    if (key.substr(0, kRowKeyPrefix.size()) != kRowKeyPrefix) return {};
    key.remove_prefix(kRowKeyPrefix.size());
    return safeLink(key) ? std::string(kListPage) : std::string();
}

inline Catalogue parse(std::string_view text, const std::set<std::string>& installedLower) {
    Catalogue out;
    const auto json = nlohmann::json::parse(text, nullptr, false);
    if (!json.is_object() || json.value("schema", std::string{}) != kSchema || !json.contains("missions") || !json["missions"].is_array()) {
        out.error = "not an mc2x catalogue (schema " + std::string(kSchema) + ")";
        return out;
    }
    out.fetched = json.value("fetched", std::string{});
    out.base = json.value("requires", std::string{});
    for (const auto& m : json["missions"]) {
        if (!m.is_object()) continue;
        Entry e{m.value("title", std::string{}), m.value("mod_id", std::string{}), m.value("download", std::string{}),
                m.value("readme", std::string{}), m.value("screenshot", std::string{}), m.value("status", std::string{})};
        if (e.title.empty() || e.modId.empty() || !safeLink(e.download)) continue;   // a row the browser could not act on
        if (!e.readme.empty() && !safeLink(e.readme)) e.readme.clear();
        if (!e.screenshot.empty() && !safeLink(e.screenshot)) e.screenshot.clear();
        e.installed = installedLower.count(lower(e.modId)) != 0;
        out.missions.push_back(std::move(e));
    }
    return out;
}

}  // namespace mc2::mc2x_catalogue

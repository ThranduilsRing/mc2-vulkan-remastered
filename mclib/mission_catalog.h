// mclib/mission_catalog.h -- what missions and campaigns an install holds, found by CONTENT.
//
// A mission is any data/missions .fit that has a [Terrain] and a [MissionSettings] block; a campaign is any
// data/campaign .fit with a [Campaign] block and GroupCount. File names decide nothing and there is no list of
// known missions. Each layer (the install as the game mounts it, then every mods/<id>) is read through a Source;
// the install layer is fed by mc2::vfs (packs + loose + mounted mods), so packed missions list like loose ones.
// Header-only and std-only so the game, the editor and tests share it.
#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::missions {

inline std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// ---- FIT text -------------------------------------------------------------------------------------------------
// Blocks and keys are lower-cased; values lose their quotes and trailing // comments.
struct Fit {
    std::map<std::string, std::map<std::string, std::string>> blocks;
    bool has(const std::string& block) const { return blocks.count(block) != 0; }
    std::string get(const std::string& block, const std::string& key) const {
        const auto b = blocks.find(block);
        if (b == blocks.end()) return {};
        const auto k = b->second.find(key);
        return k == b->second.end() ? std::string{} : k->second;
    }
};

inline std::string trim(std::string_view v) {
    size_t a = 0, b = v.size();
    while (a < b && std::isspace(static_cast<unsigned char>(v[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(v[b - 1]))) --b;
    return std::string(v.substr(a, b - a));
}

inline Fit parseFit(std::string_view text) {
    Fit fit;
    std::string block;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        const std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || line.starts_with("//")) continue;
        if (line.front() == '[') {
            const auto close = line.find(']');
            if (close != std::string::npos) { block = lower(line.substr(1, close - 1)); fit.blocks[block]; }
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos || block.empty()) continue;
        const std::string left = trim(std::string_view(line).substr(0, eq));
        const auto space = left.find_last_of(" \t");
        const std::string key = lower(space == std::string::npos ? left : left.substr(space + 1));
        std::string value = trim(std::string_view(line).substr(eq + 1));
        if (!value.empty() && value.front() == '"') {
            const auto quote = value.find('"', 1);
            value = value.substr(1, quote == std::string::npos ? std::string::npos : quote - 1);
        } else if (const auto comment = value.find("//"); comment != std::string::npos) {
            value = trim(std::string_view(value).substr(0, comment));
        }
        fit.blocks[block].emplace(key, std::move(value));
    }
    return fit;
}

// A mission .fit carries [Terrain] near the top (after [Cameras] and [Water]) and [MissionSettings] later. Detection reads only
// a prefix, so scanning an install never opens whole mission files; the settings block is read for the title of a listed mission.
inline constexpr size_t kMissionPrefix = 16384;
inline bool isMissionPrefix(std::string_view prefix) {
    return lower(prefix).find("[terrain]") != std::string::npos;
}
// The parsed [MissionSettings] block of a whole mission .fit (empty Fit when absent).
inline Fit missionSettings(std::string_view text) {
    const auto at = lower(text).find("[missionsettings]");
    if (at == std::string::npos) return {};
    const auto next = text.find("\n[", at + 1);
    return parseFit(text.substr(at, next == std::string_view::npos ? std::string_view::npos : next - at));
}
inline bool isCampaignFit(const Fit& fit) { return fit.has("campaign") && !fit.get("campaign", "groupcount").empty(); }

// ---- sources --------------------------------------------------------------------------------------------------
// Keys are logical, lower-case, '/' separated and start at "data/".
struct Source {
    virtual ~Source() = default;
    // Names (relative to dir, '/' separated, physical case) of files under dir ending in ext, subfolders included.
    virtual std::vector<std::string> list(std::string_view dir, std::string_view ext) const = 0;
    // maxBytes 0 = the whole file.
    virtual std::optional<std::string> read(std::string_view key, size_t maxBytes = 0) const = 0;
    virtual bool packed(std::string_view) const { return false; }   // a shipped read-only copy exists
    virtual bool loose(std::string_view) const { return true; }     // a writable loose copy exists
};

// A plain folder holding data/ (a mod folder, or a loose install tree).
struct DirSource : Source {
    std::filesystem::path root;
    explicit DirSource(std::filesystem::path r) : root(std::move(r)) {}
    std::vector<std::string> list(std::string_view dir, std::string_view ext) const override {
        std::vector<std::string> out;
        const auto base = root / std::string(dir);
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code fe;
            if (!it->is_regular_file(fe)) continue;
            const auto name = it->path().filename().string();
            if (lower(name).ends_with(lower(ext))) out.push_back(it->path().lexically_relative(base).generic_string());
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    std::optional<std::string> read(std::string_view key, size_t maxBytes = 0) const override {
        std::ifstream in((root / std::string(key)).lexically_normal(), std::ios::binary); // path-audit: loose-only; DirSource reads this folder, never another mounted layer.
        if (!in) return std::nullopt;
        if (!maxBytes) { std::ostringstream text; text << in.rdbuf(); return text.str(); }
        std::string text(maxBytes, 'x');
        in.read(text.data(), static_cast<std::streamsize>(maxBytes));
        text.resize(static_cast<size_t>(in.gcount()));
        return text;
    }
    bool loose(std::string_view key) const override {
        std::error_code ec;
        return std::filesystem::is_regular_file(root / std::string(key), ec);
    }
};

// ---- catalogue ------------------------------------------------------------------------------------------------
struct Layer {
    std::string modId;              // empty = the install itself (packs + loose files)
    const Source* source = nullptr;
};

struct Mission {
    std::string title;              // shown name
    std::string name;               // path under data/missions without extension ("mc2_01")
    std::string modId;              // empty = install
    std::string fitKey, pakKey;     // logical keys the game opens
    bool hasPak = false;
    bool shipped = false;           // a read-only shipped copy exists (a pack)
    bool overridden = false;        // shipped AND a loose copy shadows it: "Revert to shipped" applies
};

struct Group {
    std::string name;
    std::vector<Mission> missions;
};

inline constexpr const char* kStockGroup = "[Stock] ";
inline constexpr const char* kTrainingGroup = "[Stock] Training/other";
inline constexpr const char* kModGroup = "[Mod] ";
inline constexpr const char* kOtherGroup = "[Install] Other missions";

using NameResolver = std::function<std::string(unsigned long)>;   // resource string id -> text

inline std::string titleOf(const Fit& fit, const std::string& block, const std::string& literalKey,
                           const std::string& flagKey, const std::string& idKey, const NameResolver& names) {
    const auto flag = lower(fit.get(block, flagKey));
    const bool useId = !flagKey.empty() && (flag == "true" || flag == "1");
    const std::string id = fit.get(block, idKey);
    if ((useId || fit.get(block, literalKey).empty()) && !id.empty() && names) {
        try {
            if (auto text = names(std::stoul(id)); !text.empty()) return text;
        } catch (...) {}
    }
    return fit.get(block, literalKey);
}

inline Mission makeMission(const Layer& layer, const std::string& relName) {
    Mission m;
    m.name = relName;
    m.modId = layer.modId;
    m.fitKey = "data/missions/" + relName + ".fit";
    m.pakKey = "data/missions/" + relName + ".pak";
    m.title = relName;
    const bool fit = layer.source->packed(m.fitKey), pak = layer.source->packed(m.pakKey);
    m.shipped = fit || pak;
    m.overridden = (fit && layer.source->loose(m.fitKey)) || (pak && layer.source->loose(m.pakKey));
    return m;
}

// Every mission and campaign of the layers, grouped. The first layer is the install; later layers are mod folders.
inline std::vector<Group> catalogue(const std::vector<Layer>& layers, const NameResolver& names = {}) {
    std::vector<Group> groups;
    std::set<std::string> usedNames;
    const auto group = [&](const std::string& name) -> Group& {
        for (auto& g : groups) if (g.name == name) return g;
        groups.push_back({name, {}});
        return groups.back();
    };
    std::set<std::string> installPaks;
    for (const Layer& layer : layers) {
        if (!layer.source) continue;
        // A mod can replace just the FIT and inherit the install PAK.
        std::map<std::string, Mission> byName;   // lower-case relative name -> mission
        std::set<std::string> paks;
        for (const auto& p : layer.source->list("data/missions", ".pak")) paks.insert(lower(p.substr(0, p.size() - 4)));
        if (layer.modId.empty()) installPaks = paks;
        for (const auto& file : layer.source->list("data/missions", ".fit")) {
            const std::string rel = file.substr(0, file.size() - 4);
            if (!paks.count(lower(rel)) && !installPaks.count(lower(rel))) continue;
            const auto prefix = layer.source->read("data/missions/" + file, kMissionPrefix);
            if (!prefix || !isMissionPrefix(*prefix)) continue;
            Mission m = makeMission(layer, rel);
            m.hasPak = true;
            byName[lower(rel)] = std::move(m);
        }
        const auto retitle = [&](Mission& m) {
            const auto text = layer.source->read(m.fitKey);
            if (!text) return;
            const Fit settings = missionSettings(*text);
            const std::string title = titleOf(settings, "missionsettings", "missionname", "missionnameuseresourcestring", "missionnameresourcestringid", names);
            if (!title.empty()) m.title = title;
        };
        // Campaigns by content, in file order; each lists the missions it names that exist.
        std::set<std::string> referenced;
        for (const auto& file : layer.source->list("data/campaign", ".fit")) {
            const std::string stem = file.substr(0, file.size() - 4);
            if (lower(stem) == "stock_campaign") continue;   // the vfs alias of the base campaign.fit
            if (lower(stem) == "mc2career") continue;        // the career's home campaign (code/career_content.h): placeholders, nothing to edit
            const auto text = layer.source->read("data/campaign/" + file);
            if (!text) continue;
            const Fit fit = parseFit(*text);
            if (!isCampaignFit(fit)) continue;
            std::string title = titleOf(fit, "campaign", "campaignname", "nameuseresourcestring", "nameid", names);
            if (title.empty()) title = stem;
            std::string groupName;
            if (layer.modId.empty()) {
                const bool isMain = lower(stem) == "campaign";
                const bool shipped = layer.source->packed("data/campaign/" + file);
                groupName = isMain ? kStockGroup + title : shipped ? std::string(kTrainingGroup) : "[Install] " + title;
            } else {
                groupName = kModGroup + title;
                if (!usedNames.insert(groupName).second) groupName += " [" + layer.modId + "]";
            }
            const long groupCount = std::strtol(fit.get("campaign", "groupcount").c_str(), nullptr, 10);
            std::vector<Mission> listed;
            for (long g = 0; g < groupCount && g < 512; ++g) {
                const std::string prefix = "group" + std::to_string(g);
                const long count = std::strtol(fit.get(prefix, "missioncount").c_str(), nullptr, 10);
                for (long i = 0; i < count && i < 512; ++i) {
                    const std::string name = lower(fit.get(prefix + "mission" + std::to_string(i), "filename"));
                    const auto found = byName.find(name);
                    if (found == byName.end()) continue;
                    if (referenced.insert(name).second) retitle(found->second);
                    listed.push_back(found->second);
                }
            }
            if (!listed.empty()) {
                Group& target = group(groupName);
                for (auto& m : listed) target.missions.push_back(std::move(m));
            }
        }
        // Everything else the layer holds goes to the catch-all group.
        for (auto& [name, mission] : byName) {
            if (referenced.count(name)) continue;
            if (!layer.modId.empty()) mission.title += " (" + layer.modId + ")";
            group(kOtherGroup).missions.push_back(mission);
        }
    }
    // Stable group order: stock campaign, training, install other, mods A-Z.
    const auto rank = [](const std::string& n) {
        if (n.starts_with(kStockGroup) && n != kTrainingGroup) return 0;
        if (n == kTrainingGroup) return 1;
        if (n.starts_with(kModGroup)) return 2;
        return 3;
    };
    std::stable_sort(groups.begin(), groups.end(), [&](const Group& a, const Group& b) {
        const int ra = rank(a.name), rb = rank(b.name);
        return ra != rb ? ra < rb : (ra == 2 ? a.name < b.name : false);
    });
    return groups;
}

// ---- save rule ------------------------------------------------------------------------------------------------
// A pack is never rewritten. A save lands as a loose file the game's mount order prefers over the pack: for the
// install under <install>/data/missions, for a mod mission in that mod's own folder.
inline std::filesystem::path overridePath(const std::filesystem::path& install, const Mission& m, std::string_view ext) {
    const auto base = m.modId.empty() ? install : install / "mods" / m.modId;
    return base / "data" / "missions" / (m.name + std::string(ext));
}

}  // namespace mc2::missions

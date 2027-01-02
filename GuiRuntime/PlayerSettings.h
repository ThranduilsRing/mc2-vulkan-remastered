#pragma once
#include "Gates/gate_cold.h"
#include "../code/game_rules.h"
#include "../mclib/campaign_mods.h"
#include "Gates/render_options_cfg.h"
#include "Gates/render_options_legacy_env.h"
#include "../3rdparty/include/nlohmann/json.hpp"
#include "Platform/DataPath.hpp"
#include <charconv>
#include <cctype>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace PlayerFrontEnd {
inline bool contains(std::string_view list, std::string_view id) {
    std::size_t start = 0;
    while (start < list.size()) {
        const auto end = list.find_first_of(",;", start);
        if (list.substr(start, end - start) == id) return true;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return false;
}
// The layers a relaunch mounts for `campaign`: enabled add-ons, the texture pack, the base, and every dependency they name.
template<class Packs>
std::string pickerDependencies(const Packs& packs, std::string_view campaign, std::string_view base, std::string_view texture) {
    std::string deps;
    auto append = [&](std::string_view id) { if (id.empty() || contains(deps, id)) return; if (!deps.empty()) deps += ','; deps += id; };
    for (const auto& pack : packs)
        if (pack.enabled && pack.id != campaign && pack.kind != "campaign" && pack.kind != "dependency" && pack.group != "texture-quality") append(pack.id);
    append(texture);
    append(base);
    for (const auto& pack : packs) if (pack.enabled || pack.id == campaign)
        for (const auto& dependency : pack.dependencies) append(dependency);
    return deps;
}
inline std::string savedDependencies(const nlohmann::json& settings) {
    auto deps = settings.value("last_addons", std::string{});
    for (const auto* key : {"tex_pack_mod", "last_base"}) {
        const auto id = settings.value(key, std::string{});
        if (id.empty() || contains(deps, id)) continue;
        if (!deps.empty()) deps += ',';
        deps += id;
    }
    return deps;
}
struct CampaignInfo {
    std::string title;
    int missions = 0;
    std::size_t hash = 0, size = 0;   // of the whole FIT: the same campaign data in two mod folders
};
inline CampaignInfo campaignInfo(std::string_view source) {
    CampaignInfo result;
    result.hash = std::hash<std::string_view>{}(source);
    result.size = source.size();
    bool campaignSection = false;
    while (!source.empty()) {
        const auto end = source.find('\n');
        auto line = source.substr(0, end);
        source = end == std::string_view::npos ? std::string_view{} : source.substr(end + 1);
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string_view::npos) continue;
        line.remove_prefix(first);
        if (line.front() == '[') {
            campaignSection = line.substr(0, 10) == "[Campaign]";
            if (line.starts_with("[Group") && line.find("Mission") != std::string_view::npos) ++result.missions;
        }
        if (!campaignSection || !line.starts_with("st CampaignName")) continue;
        line.remove_prefix(15);
        const auto equal = line.find_first_not_of(" \t");
        if (equal == std::string_view::npos || line[equal] != '=') continue;
        const auto quote = line.find_first_not_of(" \t", equal + 1);
        if (quote == std::string_view::npos || line[quote] != '"') continue;
        const auto close = line.find('"', quote + 1);
        if (close == std::string_view::npos) continue;
        result.title = line.substr(quote + 1, close - quote - 1);
        for (auto at = result.title.find("\\'"); at != std::string_view::npos; at = result.title.find("\\'", at)) result.title.erase(at, 1);
    }
    return result;
}
inline std::string campaignTitle(std::string_view name, std::string_view fitTitle, std::string_view folder) {
    return std::string(!name.empty() ? name : !fitTitle.empty() ? fitTitle : folder);
}
struct CampaignChoice {
    std::string pack, fit, title;
};
template<class Packs>
std::vector<CampaignChoice> campaignChoices(const Packs& packs, const std::vector<std::string>& stockFits = {},
                                           const std::function<bool(std::string_view)>& hidden = {}) {
    std::vector<CampaignChoice> choices{{"", "campaign", "Stock campaign"}};
    for (const auto& fit : stockFits) {
        bool found = false;
        for (const auto& choice : choices) if (choice.fit == fit) found = true;
        if (!found) choices.push_back({"", fit, fit});
    }
    for (const auto& pack : packs) {
        if (pack.kind != "campaign" || (hidden && hidden(pack.id))) continue;
        for (const auto& [fit, info] : pack.campaigns)
            choices.push_back({pack.id, fit, campaignTitle("", info.title, fit)});
    }
    // Identical titles (e.g. three packs shipping "Metropolitan") get the pack title appended; unique titles stay.
    std::vector<std::string> labels;
    for (const auto& choice : choices) labels.push_back(choice.title);
    for (auto& choice : choices) {
        if (choice.pack.empty() || std::count(labels.begin(), labels.end(), choice.title) < 2) continue;
        std::string label = choice.pack;
        for (const auto& pack : packs) if (pack.id == choice.pack) {
            if constexpr (requires { pack.name; }) if (!pack.name.empty()) label = pack.name.substr(0, pack.name.find(" / "));
        }
        if (label != choice.title) choice.title += " (" + label + ")";
    }
    return choices;
}
inline std::string packKind(std::string_view declared, std::string_view id, bool campaign, bool missions) {
    if (!declared.empty()) return std::string(declared);
    if (id.find("-compat") != std::string_view::npos) return "dependency";
    return campaign || missions ? "campaign" : "assets";
}
// The running game's version, set once by code/update_window.cpp; empty = the minGameVersion check is off (tools and tests).
inline std::string runningGameVersion;
// "major.minor.patch" as three plain numbers (as mc2::update::parseVersion); false for anything else.
inline bool parseGameVersion(std::string_view text, int (&out)[3]) {
    for (int k = 0; k < 3; ++k) {
        const auto dot = k < 2 ? text.find('.') : text.size();
        if (dot == std::string_view::npos || dot == 0 || dot > 4) return false;
        const auto part = text.substr(0, dot);
        if (!std::all_of(part.begin(), part.end(), [](char c) { return c >= '0' && c <= '9'; }) || (part.size() > 1 && part[0] == '0')) return false;
        out[k] = std::stoi(std::string(part));
        text.remove_prefix(k < 2 ? dot + 1 : dot);
    }
    return text.empty();
}
// Add-ons are mounted through a list that mods::split reads, which drops a name with a space or bracket. A campaign or mission pack is
// mounted by its plain folder name: any name works ("My Missions", "mcosetup628(1)"), and renaming it would lose its saves.
inline std::string packNameProblem(std::string_view kind, std::string_view id) {
    if (kind == "campaign") {
        // "-" is the saved "no mod" sentinel, and a quote or control character breaks the line-based save and options.cfg fields;
        // ":" (Linux, macOS only) would corrupt the "<mod>::<fit>" campaign key, which is split at its first "::".
        const bool unsafe = id == "-" || std::any_of(id.begin(), id.end(), [](char c) { return c == '"' || c == ':' || static_cast<unsigned char>(c) < 0x20; });
        return unsafe ? "Rename the folder: it cannot be just - or hold quotes or colons." : "";
    }
    return mc2::mods::split(id).size() != 1 ? "Rename the folder: letters, numbers, - and _ only." : "";
}
inline std::string packProblem(const nlohmann::json& manifest, bool manifestExists, bool hasData,
                               bool hasArchives, std::string_view id) {
    if (id.find_first_of(",;") != std::string_view::npos) return "Folder name contains a dependency separator; rename it.";
    if (!hasData) return "No data/ folder; import the extracted campaign folder first.";
    if (manifestExists && !manifest.is_object()) return "Invalid mod.json: expected a JSON object.";
    for (const auto* key : {"id", "name", "type"})
        if (manifest.contains(key) && !manifest[key].is_string()) return std::string("Invalid mod.json: ") + key + " must be text.";
    if (manifest.contains("id") && manifest["id"].get<std::string>() != id)
        return "Manifest id differs from folder name; rename the folder to match its id.";
    if (manifest.contains("type")) {
        const auto type = manifest["type"].get<std::string>();
        if (type != "campaign" && type != "assets" && type != "dependency") return "Unsupported mod.json type; use campaign, assets or dependency.";
    }
    if (manifest.contains("minGameVersion")) {
        int need[3], have[3];
        const auto& value = manifest["minGameVersion"];
        if (!value.is_string() || !parseGameVersion(value.get<std::string>(), need))
            return "Invalid mod.json: minGameVersion must look like 0.2.5.";
        if (parseGameVersion(runningGameVersion, have) && std::lexicographical_compare(have, have + 3, need, need + 3))
            return "Needs game version " + value.get<std::string>() + " or newer; this is " + runningGameVersion + ".";
    }
    if (manifest.contains("dependencies") && (!manifest["dependencies"].is_array() ||
        std::any_of(manifest["dependencies"].begin(), manifest["dependencies"].end(), [](const auto& v) { return !v.is_string(); })))
        return "Invalid mod.json: dependencies must be a list of folder names.";
    if (hasArchives) return "Legacy FST install: import this folder with Import community campaigns before playing.";
    return {};
}
// Drop retired/unknown environment names even when their old value is invalid.
inline void migrateLegacySettings(nlohmann::json& settings, std::string& cfg) {
    for (const auto& key : mc2::options::legacy::kLegacyKeys) {
        const auto it = settings.find(key.envName);
        if (it == settings.end()) continue;
        const auto* option = mc2::options::find(key.option);
        const auto named = settings.find(key.option);
        const auto& source = named != settings.end() ? *named : *it;
        if (source.is_string()) {
            const auto value = mc2::options::legacy::translate(*option, source.get<std::string>());
            if (value && !mc2::options::cfg::get(cfg, option->key)) cfg = mc2::options::cfg::set(std::move(cfg), *option, *value);
        }
        settings.erase(key.envName);
    }
    for (const auto& option : mc2::options::kOptions) {
        const auto it = settings.find(option.key);
        if (it == settings.end()) continue;
        if (it->is_string()) {
            auto value = it->get<std::string>();
            if (value.empty() && option.kind == mc2::options::Kind::Bool) value = "FALSE";
            const auto translated = mc2::options::legacy::translate(option, value);
            if (translated && !mc2::options::cfg::get(cfg, option.key)) cfg = mc2::options::cfg::set(std::move(cfg), option, *translated);
        }
        settings.erase(option.key);
    }
    for (auto it = settings.begin(); it != settings.end();) {
        if (it.key().starts_with("MC2_") && !mc2::gate::lookupName(it.key())) it = settings.erase(it);
        else ++it;
    }
}

// The retired launcher's launcher_env.json, migrated once: its MC2_* gate keys and dead option names are dropped. What the player
// actually chose survives: the cheat gates and Faster weapons become their rule toggles (GameRulesMods in options.cfg) and
// MC2_FPS_CAP becomes FrameRateLimit.
inline void retireEnvKeys(nlohmann::json& settings, std::string& cfg, const std::vector<mc2::mods::Addon>& addons = {}) {
    static constexpr std::pair<const char*, const char*> kCheats[] = {{"MC2_CHEAT_INFINITE_MONEY", "@infinite-money"},
        {"MC2_CHEAT_SALVAGE_ALL", "@salvage-all"}, {"MC2_PURCHASE_ALL", "@purchase-all"}, {"MC2_JUMPJETS_ALL", "@jumpjets-all"},
        {"last_faster_weapons", "@faster-weapons"}};
    const auto on = [&](const char* key) {
        const auto it = settings.find(key);
        return it != settings.end() && it->is_string() && !it->get<std::string>().empty() && it->get<std::string>() != "0";
    };
    const auto stored = mc2::options::cfg::get(cfg, "GameRulesMods");
    std::string selected = stored.value_or("");
    if (selected.size() >= 2 && selected.front() == '"' && selected.back() == '"')
        selected = selected.substr(1, selected.size() - 2);
    if (!stored) {
        auto deps = mc2::options::cfg::get(cfg, "ModDeps").value_or(savedDependencies(settings));
        if (deps.size() >= 2 && deps.front() == '"' && deps.back() == '"') deps = deps.substr(1, deps.size() - 2);
        selected = mc2::mods::rememberedAddons(deps, addons);
        for (const auto& id : mc2::mods::split(mc2::rules::newCampaignDefaults().mods))
            if (!contains(selected, id)) mc2::mods::toggle(selected, id);
    }
    bool changed = false;
    for (const auto& [gate, addon] : kCheats)
        if (on(gate) && !contains(selected, addon)) {
            mc2::mods::toggle(selected, addon);
            changed = true;
        }
    if (changed)
        cfg = mc2::options::cfg::setRaw(std::move(cfg), "MechCommander2", "GameRulesMods", 's', "\"" + selected + "\"");
    if (const auto it = settings.find("MC2_FPS_CAP"); it != settings.end() && it->is_string()) {
        const std::string cap = it->get<std::string>();
        constexpr const char* caps[] = {"", "60", "120", "144", "165", "240"};
        for (int i = 1; i < 6; ++i)
            if (cap == caps[i] && !mc2::options::cfg::get(cfg, "FrameRateLimit"))
                cfg = mc2::options::cfg::set(std::move(cfg), *mc2::options::find("FrameRateLimit"), std::to_string(i));
    }
    for (auto it = settings.begin(); it != settings.end();) {
        if (it.key().starts_with("MC2_") || it.key() == "ShadowCSM" || it.key() == "ShadowBoundedNearFit") it = settings.erase(it);
        else ++it;
    }
}

// ---- New Campaign menu: every installed campaign, stock + each mod (owner 11-23). ----
// A list entry's hidden text is the plain FIT name for a campaign the running content already serves, and "<mod>::<fit>"
// for one that needs a different mod layer ("::campaign" = stock with NO mod layer): picking it relaunches the game into that mod.
inline std::string campaignKey(std::string_view mod, std::string_view fit) {
    return std::string(mod) + "::" + std::string(fit);
}
inline bool splitCampaignKey(std::string_view key, std::string& mod, std::string& fit) {
    const auto at = key.find("::");
    if (at == std::string_view::npos) return false;
    mod = key.substr(0, at);
    fit = key.substr(at + 2);
    return !fit.empty();
}
struct ModCampaigns {
    std::string id, name, kind, problem;
    std::string unavailable;   // why a campaign whose declared content packs are not all installed cannot start; empty when complete
    std::map<std::string, CampaignInfo> campaigns;
    std::vector<std::string> missions;   // playable mission FIT stems ([MissionSettings]) of a pack with no campaign FIT
    std::map<std::string, std::string> missionTitles;   // stem (as in `missions`) -> title from mod.json mission_titles; only accepted ones
    std::string tag, group, author;
    bool manifest = false, bundled = false;
};
inline bool isMc2xCampaign(const std::vector<ModCampaigns>& mods, std::string_view activePack) {
    return !activePack.empty() && std::any_of(mods.begin(), mods.end(), [&](const auto& mod) {
        return mod.id == activePack && mod.group == "MC2X";
    });
}

inline std::string loadingLogoPath(bool mc2x, bool wolfmanArt, std::string_view packLogo) {
    if (mc2x && wolfmanArt) return "data/art/mc2x_loadlogo.tga";
    return std::string(packLogo);
}

// A release campaign declares the packs it needs in .release-packs (its own mod*.mc2pak beside it, shared and sound packs under
// <install>/paks). A partial install (a missing campaign ZIP part) lacks some of them: the campaign must show as unavailable.
// A declared path or content directory as it is spelled on disk (a Linux install may hold Mod.MC2PAK or Data/Campaign); a path that does not
// exist stays as written. Extensions are compared folded; iteration yields the physical spelling, which is what gets opened.
inline std::filesystem::path onDisk(const std::filesystem::path& path) {
    return std::filesystem::path(mc2::platform::ResolveDataPath(path.generic_string()));
}
inline bool hasExtension(const std::filesystem::path& path, std::string_view wanted) {
    auto ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == wanted;
}
inline std::string missingDeclaredPacks(const std::filesystem::path& modDir, std::filesystem::path modsRoot) {
    namespace fs = std::filesystem;
    if (!modsRoot.has_filename()) modsRoot = modsRoot.parent_path();
    const auto installRoot = modsRoot.parent_path();
    std::ifstream list(modDir / ".release-packs");
    std::vector<std::string> missing;
    for (std::string name; list >> name; ) {
        if (!hasExtension(name, ".mc2pak")) continue;
        std::error_code ec;
        if (!fs::is_regular_file(onDisk(name.starts_with("paks/") ? installRoot / name : modDir / name), ec)) missing.push_back(name);
    }
    if (missing.empty()) return {};
    return "missing content pack " + missing.front() + (missing.size() > 1 ? " and " + std::to_string(missing.size() - 1) + " more" : std::string()) +
           "; install the remaining campaign ZIP parts";
}

// Reads mods/<id>/mod.json, data/campaign/*.fit and data/missions/*.fit. Plain folders only; FST archives are the importer's job.
inline std::vector<ModCampaigns> scanModCampaigns(const std::filesystem::path& modsRoot, bool includeCampaignMissions = false,
                                                   std::string_view onlyPack = {}) {
    namespace fs = std::filesystem;
    std::vector<ModCampaigns> result;
    std::error_code ec;
    std::vector<fs::path> dirs;
    for (fs::directory_iterator i(modsRoot, ec), end; !ec && i != end; i.increment(ec))
        if (i->is_directory(ec)) dirs.push_back(i->path());
    std::sort(dirs.begin(), dirs.end());
    for (const auto& dir : dirs) {
        const auto id = dir.filename().string();
        if (id.empty() || id[0] == '.' || (!onlyPack.empty() && id != onlyPack)) continue;
        std::ifstream manifest(dir / "mod.json");
        const bool manifestExists = manifest.is_open();
        // The parser keeps only the last of a repeated key, so the title entries are seen here, as they are read.
        struct TitleEntry { std::string stem, title; bool text = true; };
        std::vector<TitleEntry> titleEntries;
        std::string topKey;
        int titleFields = 0;
        bool titlesAmbiguous = false;
        const auto seeTitles = [&](int depth, nlohmann::json::parse_event_t event, nlohmann::json& parsed) {
            using Event = nlohmann::json::parse_event_t;
            if (event == Event::key && depth == 1) {
                topKey = parsed.get<std::string>();
                if (topKey == "mission_titles" && ++titleFields > 1) titlesAmbiguous = true;   // which one the parser keeps is not the manifest's say
            } else if (topKey == "mission_titles" && depth == 2) {
                if (event == Event::key) titleEntries.push_back({parsed.get<std::string>(), {}, true});
                else if (!titleEntries.empty() && (event == Event::value || event == Event::object_start || event == Event::array_start)) {
                    titleEntries.back().text = event == Event::value && parsed.is_string();
                    if (titleEntries.back().text) titleEntries.back().title = parsed.get<std::string>();
                }
            }
            return true;
        };
        const auto json = manifestExists ? nlohmann::json::parse(manifest, seeTitles, false) : nlohmann::json::object();
        ModCampaigns mod;
        mod.id = id;
        mod.manifest = manifestExists;
        mod.bundled = json.is_object() && json.contains("bundled") && json["bundled"] == true;
        bool archives = false;
        for (fs::directory_iterator i(dir, ec), end; !ec && i != end; i.increment(ec)) archives |= hasExtension(i->path(), ".fst");
        mod.problem = packProblem(json.is_discarded() ? nlohmann::json(1) : json, manifestExists, fs::is_directory(onDisk(dir / "data"), ec), archives, id);
        mod.unavailable = missingDeclaredPacks(dir, modsRoot);
        for (fs::directory_iterator i(onDisk(dir / "data" / "campaign"), ec), end; !ec && i != end; i.increment(ec)) {
            if (!hasExtension(i->path(), ".fit")) continue;
            std::ifstream input(i->path());
            mod.campaigns.emplace(i->path().stem().string(), campaignInfo(std::string(std::istreambuf_iterator<char>(input), {})));
        }
        ec.clear();
        if (includeCampaignMissions || mod.campaigns.empty()) {
            for (fs::directory_iterator i(onDisk(dir / "data" / "missions"), ec), end; !ec && i != end; i.increment(ec)) {
                if (!hasExtension(i->path(), ".fit")) continue;
                std::ifstream input(i->path());
                for (std::string line; std::getline(input, line); ) {
                    if (line.find("[MissionSettings]") == std::string::npos) continue;
                    mod.missions.push_back(i->path().stem().string());
                    break;
                }
            }
            std::sort(mod.missions.begin(), mod.missions.end());
            ec.clear();
            // Read from the manifest already parsed: no mission file or pak is opened for a title.
            if (json.is_object() && json.contains("mission_titles") && json["mission_titles"].is_object()
                && !titlesAmbiguous && titleEntries.size() <= 512
                && std::all_of(titleEntries.begin(), titleEntries.end(), [](const TitleEntry& e) { return e.text; })) {
                const auto fold = [](std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a'); return s; };
                std::map<std::string, std::pair<std::string, int>> byFolded;   // folded stem -> title, times named
                for (const auto& entry : titleEntries) {
                    auto& slot = byFolded[fold(entry.stem)];
                    slot.first = entry.title;
                    ++slot.second;
                }
                for (const auto& stem : mod.missions) {
                    const auto found = byFolded.find(fold(stem));
                    if (found == byFolded.end() || found->second.second != 1) continue;
                    const auto& title = found->second.first;
                    size_t length = 0;
                    bool clean = true;
                    for (size_t i = 0; i < title.size(); ++i) {
                        const auto c = static_cast<unsigned char>(title[i]);
                        clean &= c >= 0x20 && c != 0x7f;
                        // U+0080..U+009F is C2 80..C2 9F in UTF-8
                        clean &= !(c == 0xC2 && i + 1 < title.size() && static_cast<unsigned char>(title[i + 1]) >= 0x80 && static_cast<unsigned char>(title[i + 1]) <= 0x9F);
                        length += (c & 0xC0) != 0x80;   // UTF-8 characters, not bytes
                    }
                    if (clean && length >= 1 && length <= 64) mod.missionTitles[stem] = title;
                }
            }
        }
        const auto text = [&](std::string_view key) { return json.is_object() && json.contains(key) && json[key].is_string() ? json[key].get<std::string>() : std::string(); };
        std::string fitTitle;
        if (!mod.campaigns.empty()) {
            const auto& [fit, info] = *mod.campaigns.begin();
            fitTitle = info.title;
        }
        mod.name = campaignTitle(text("name"), fitTitle, id);
        const auto description = text("description");
        mod.author = text("author");
        const auto by = description.find("By:");
        if (mod.author.empty() && by != std::string::npos) mod.author = description.substr(by + 3);
        // These legacy manifests omit the credit supplied in the original pack readmes.
        if (mod.author.empty() && (id == "DarkRain" || id == "TangoMaster")) mod.author = "Wolfman";
        const auto first = mod.author.find_first_not_of(" \t");
        mod.author = first == std::string::npos ? "Unknown (credits not supplied)" : mod.author.substr(first);
        mod.group = text("campaign_group");
        const auto deps = json.is_object() ? json.value("dependencies", nlohmann::json::array()) : nlohmann::json::array();
        // Magic's own: an older import carries tag "Magic" or the stock campaign/tutorial layout beside its own campaign; the Omnitech
        // package (raw folder or its import) ships its MW2 Mercs FIT beside Exodus.
        const bool omni = std::find(deps.begin(), deps.end(), "mco-compat") != deps.end();
        const bool magic = !id.starts_with("MC2X-") && (text("tag") == "Magic" || omni)
                           && ((mod.campaigns.contains("tutorial") && mod.campaigns.contains("campaign")) || mod.campaigns.contains("mw2mercs"));
        if (magic) { mod.group = "MechCommander Omnitech"; mod.author = "Magic"; }
        else if (mod.group.empty() && (id.starts_with("MC2X-") || std::find(deps.begin(), deps.end(), "mc2x-compat") != deps.end())) mod.group = "MC2X";
        else if (mod.group.empty() && (id.starts_with("MCO-") || omni)) mod.group = "MechCommander Omnitech";
        if (id == "MechCommanderOmnitech" && !manifestExists) { mod.group = "MechCommander Omnitech"; mod.author = "Magic"; }   // MCO itself: Magic's
        if (id == "keid-v") {
            // Keid V is a standalone campaign, not an MC2X pack: it lists at top level beside the stock campaigns (owner 12-03).
            mod.tag = "Keid-V";
            mod.group.clear();
        }
        const auto dash = description.find(" - ");
        if (dash != std::string::npos && by != std::string::npos) {
            mod.name = description.substr(dash + 3, by - dash - 3);
            const auto end = mod.name.find(" campaign");
            if (end != std::string::npos) mod.name.resize(end);
        }
        mod.kind = packKind(text("type"), id, !mod.campaigns.empty(), !mod.missions.empty());
        if (mod.problem.empty()) mod.problem = packNameProblem(mod.kind, id);
        result.push_back(std::move(mod));
    }
    return result;
}
struct MenuCampaign {
    std::string key, text, group, author;
    std::size_t hash = 0, size = 0;
    int missions = 0;
    bool manifest = false;
    std::string unavailable;   // non-empty: listed but cannot start; the reason
};
// The Omnitech FIT misspells its MW2 campaign ("MechWarriror2Mercs"); the list and the importer write MechWarrior 2 Mercenaries.
inline std::string campaignSpelling(std::string title) {
    for (const auto& [typo, name] : {std::pair{"MechWarriror2Mercs", "MechWarrior 2 Mercenaries"}, std::pair{"MechWarriror", "MechWarrior"}})
        for (auto at = title.find(typo); at != std::string::npos; at = title.find(typo)) title.replace(at, std::string_view(typo).size(), name);
    return title;
}
// Campaigns of installed mods other than the one that is mounted. Mods with a manifest problem or in `hidden` (import sources) are left out.
inline std::vector<MenuCampaign> modCampaignEntries(const std::vector<ModCampaigns>& mods, std::string_view activeMod,
                                                  const std::function<bool(std::string_view)>& hidden = {}) {
    std::vector<MenuCampaign> result;
    const auto unusable = [&](std::string_view id) {
        for (const auto& mod : mods) if (mod.id == id && !mod.problem.empty()) return true;
        return hidden && hidden(id);
    };
    for (const auto& mod : mods) {
        if (mod.kind != "campaign" || mod.id == activeMod || unusable(mod.id)) continue;
        // The untitled stock campaign and tutorial shipped in a mod folder repeat the plain stock rows: beside campaigns of the
        // mod's own (Magic's Omnitech original) they are left out; alone (Magic Expansion) the mod is the campaign and keeps its name.
        const bool stockPair = mod.campaigns.contains("campaign") && mod.campaigns.contains("tutorial")
                               && mod.campaigns.at("campaign").title.empty() && mod.campaigns.at("tutorial").title.empty();
        // Outside a family an untitled campaign.fit beside other campaigns is the stock layout; a titled one is the mod's own (the Omnitech
        // original ships Exodus and MechWarriror2Mercs): then every row names its own FIT, and each loads exactly the file it names.
        const bool stockCampaign = mod.campaigns.contains("campaign") && mod.campaigns.at("campaign").title.empty()
                                   && mod.campaigns.size() > (mod.campaigns.contains("tutorial") ? 2u : 1u);
        const auto own = mod.campaigns.size() - (mod.campaigns.contains("tutorial") ? 1u : 0u) - (stockCampaign ? 1u : 0u);
        for (const auto& [fit, info] : mod.campaigns) {
            if (fit == "tutorial" && (mod.group.empty() || stockPair)) continue;
            const bool whole = stockPair && fit == "campaign" && mod.campaigns.size() == 2;
            std::string title = info.title.empty() || whole ? mod.name : info.title;
            if (mod.group.empty()) {
                if (fit == "campaign" && stockCampaign) continue;
            } else if (stockPair && fit == "campaign" && !whole) continue;
            if (!mod.bundled) {
                if (own == 1 && (mod.group.empty() || !mod.tag.empty())) title = mod.name;
                const auto suffix = title.find(" (MC2X");
                if (suffix != std::string::npos) title.resize(suffix);
            }
            if (title == "Metropolitan" || title == "Test Mission Collection") title = "Metropolitan - " + mod.name.substr(0, mod.name.find(" ("));
            result.push_back({campaignKey(mod.id, fit), campaignSpelling(mod.tag.empty() ? title : "[" + mod.tag + "] " + title) +
                              (mod.unavailable.empty() ? "" : " (unavailable: " + mod.unavailable.substr(0, mod.unavailable.find(';')) + ")"), mod.group, mod.author,
                              info.hash, info.size, info.missions, mod.manifest, mod.unavailable});
        }
    }
    // One campaign installed from several folders (the raw Omnitech folder and its import) is one row: the import's, the edition the game
    // makes of that folder.
    std::vector<MenuCampaign> one;
    for (auto& entry : result) {
        const auto same = [&](const MenuCampaign& other) { return other.text == entry.text && other.size == entry.size && other.hash == entry.hash; };
        const auto prior = std::find_if(one.begin(), one.end(), same);
        if (prior == one.end()) { one.push_back(std::move(entry)); continue; }
        if (!prior->manifest && entry.manifest) *prior = std::move(entry);   // the import (with its manifest) supersedes a raw folder's row
    }
    result = std::move(one);
    // Rows of one title whose campaign data differs are editions (the two builds of Exodus): each names the real difference, its mission
    // count where the editions differ there, else its mod's name.
    std::vector<std::string> titles;
    for (const auto& entry : result) titles.push_back(entry.text);
    for (std::size_t i = 0; i < result.size(); ++i) {
        std::size_t same = 0;
        bool counted = false;
        for (std::size_t j = 0; j < result.size(); ++j)
            if (titles[j] == titles[i]) { ++same; counted |= result[j].missions != result[i].missions; }
        if (same < 2) continue;
        const auto mod = std::find_if(mods.begin(), mods.end(), [&](const ModCampaigns& m) { return result[i].key.starts_with(m.id + "::"); });
        const auto name = mod != mods.end() ? campaignSpelling(mod->name) : std::string();
        result[i].text += " (" + (counted ? std::to_string(result[i].missions) + (result[i].missions == 1 ? " mission" : " missions") : name) + ")";
    }
    std::stable_sort(result.begin(), result.end(), [](const MenuCampaign& a, const MenuCampaign& b) { return a.text < b.text; });   // the list reads by title
    return result;
}
// Solo Missions screen: the missions of every installed single-mission pack (campaign packs with playable missions but no campaign
// FIT), mounted or not. Picking one plays it in this session with the pack layered over the session's mods (mainmenu.cpp).
inline constexpr std::string_view kMissionKeyPrefix = "mission:";
inline std::vector<MenuCampaign> modMissionEntries(const std::vector<ModCampaigns>& mods,
                                                   const std::function<bool(std::string_view)>& hidden = {}) {
    std::vector<MenuCampaign> result;
    struct Source { std::string title, stem, id; bool titled; };
    std::vector<Source> source;   // parallel to result
    for (const auto& mod : mods) {
        if (mod.kind != "campaign" || !mod.problem.empty() || !mod.unavailable.empty() || (hidden && hidden(mod.id))) continue;
        for (const auto& mission : mod.missions) {
            const auto title = mod.missionTitles.find(mission);
            source.push_back({title == mod.missionTitles.end() ? std::string() : title->second, mission, mod.id, title != mod.missionTitles.end()});
            result.push_back({campaignKey(mod.id, std::string(kMissionKeyPrefix) + mission),
                              (title == mod.missionTitles.end() ? mission : title->second) + " [" + mod.id + "]",
                              mod.group.empty() || mod.group == mod.name ? mod.name : mod.group + ": " + mod.name});   // one Solo Missions entry per campaign (owner 12-03)
        }
    }
    // Every line of a group must differ. A line nobody else shows is kept first; of the rest, file-name lines keep their text
    // before titled ones get their stem added, and what still meets a taken line gets a number.
    std::map<std::pair<std::string, std::string>, int> shown;
    std::set<std::pair<std::string, std::string>> taken;
    for (const auto& row : result) ++shown[{row.group, row.text}];
    for (const auto& row : result)
        if (shown[{row.group, row.text}] == 1) taken.insert({row.group, row.text});
    const auto claim = [&](size_t i, const std::string& wanted) {
        auto label = wanted;
        for (int n = 2; taken.contains({result[i].group, label}); ++n) label = wanted + " (" + std::to_string(n) + ")";
        taken.insert({result[i].group, label});
        result[i].text = label;
    };
    for (const bool titledPass : {false, true})
        for (size_t i = 0; i < result.size(); ++i) {
            if (source[i].titled != titledPass || shown[{result[i].group, result[i].text}] == 1) continue;
            claim(i, titledPass ? source[i].title + " [" + source[i].stem + "] [" + source[i].id + "]" : result[i].text);
        }
    return result;
}
// The MC2_* settings the mounted layers' mod.json "env" blocks ask for: the add-ons in MC2_MOD_DEPS order, then the campaign mod
// (a later layer wins a key). Applied at start-up and again on every in-session layer switch (PlayerFrontEnd::mountLayers).
// A mod may set only these: each takes a number, a switch or a name, never a path, and none changes which files are written or which
// mods are loaded (the examples of docs/modding-guide.md).
inline bool modMaySet(std::string_view key) {
    constexpr std::string_view allowed[] = {"MC2_UNIT_PROFILE_DATA", "MC2_EQUIPMENT_ADD", "MC2_EQUIPMENT_DEFINITION_SOURCE",
                                            "MC2_UNIT_DEFINITION_SOURCE"};
    return std::find(std::begin(allowed), std::end(allowed), key) != std::end(allowed);
}
// A key a mod asked for that is not on the list is left out and named once in `refused` (when given).
inline std::vector<std::pair<std::string, std::string>> layerEnv(const std::filesystem::path& modsRoot, std::string_view mod,
                                                                 std::string_view deps, std::vector<std::string>* refused = nullptr) {
    std::vector<std::string> layers;
    for (std::size_t first = 0; first <= deps.size();) {
        const auto end = std::min(deps.find_first_of(",;", first), deps.size());
        const std::string id(deps.substr(first, end - first));
        if (!id.empty() && std::find(layers.begin(), layers.end(), id) == layers.end()) layers.push_back(id);
        first = end + 1;
    }
    if (!mod.empty()) layers.emplace_back(mod);
    std::vector<std::pair<std::string, std::string>> result;
    for (const auto& id : layers) {
        std::ifstream manifest(modsRoot / id / "mod.json");
        const auto json = manifest ? nlohmann::json::parse(manifest, nullptr, false) : nlohmann::json();
        if (!json.is_object() || !json.contains("env") || !json["env"].is_object()) continue;
        for (const auto& [key, value] : json["env"].items()) {
            if (!key.starts_with("MC2_") || !value.is_string()) continue;
            if (!modMaySet(key)) {
                if (refused && std::find(refused->begin(), refused->end(), key) == refused->end()) refused->push_back(key);
                continue;
            }
            std::erase_if(result, [&](const auto& kv) { const auto& [name, text] = kv; return name == key; });
            result.emplace_back(key, value.get<std::string>());
        }
    }
    return result;
}

inline bool hasHighObjectNumber(std::string_view source) {
    for (std::size_t at = source.find("objectnumber"); at != std::string_view::npos;
         at = source.find("objectnumber", at + 12)) {
        const auto lineStart = source.rfind('\n', at);
        const auto start = lineStart == std::string_view::npos ? 0 : lineStart + 1;
        const auto prefix = source.substr(start, at - start);
        if (prefix.find_first_of(";/") != std::string_view::npos ||
            (!prefix.empty() && (std::isalnum(static_cast<unsigned char>(prefix.back())) || prefix.back() == '_'))) continue;
        auto value = source.substr(at + 12, source.find_first_of("\r\n", at) - (at + 12));
        const auto equal = value.find_first_not_of(" \t");
        if (equal == std::string_view::npos || value[equal] != '=') continue;
        value.remove_prefix(equal + 1);
        const auto number = value.find_first_not_of(" \t");
        if (number == std::string_view::npos) continue;
        value.remove_prefix(number);
        int id = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), id);
        if (parsed.ec == std::errc{} && id > 1188) return true;
    }
    return false;
}

// Both hints are line-local. Read past large terrain sections without keeping a copy
// of the whole FIT. Magic takes priority even when a high object ID was found first.
inline bool usesMagicAttack(std::istream& input, bool& high) {
    std::string line;
    while (std::getline(input, line)) {
        std::transform(line.begin(), line.end(), line.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (line.find("magicattack") != std::string::npos) return true;
        if (!high) high = hasHighObjectNumber(line);
    }
    return false;
}
}

#pragma once
#include "Gates/render_options.h"
#include "../code/game_rules.h"
#include <algorithm>
#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace PlayerFrontEnd {
// The game owns CPrefs; the shared UI also links into tools without CPrefs.
extern bool (*saveRenderOptions)(const mc2::options::RenderOptions&);
// The game writes string keys into options.cfg through CPrefs (key, value; "" is stored as "-"), so a later CPrefs save keeps them.
extern bool (*saveContentSettings)(const std::vector<std::pair<std::string, std::string>>& values);
// Start-up: mount the content options.cfg names (ActiveMod / ModDeps) with its layers' mod.json settings, and migrate the retired
// launcher's launcher_env.json once.
void loadSettings();
void drawMainMenu(bool showCredits);
// Why campaigns in mods/ were not converted; empty text = nothing to tell.
struct ImportNotice { std::string text; bool python = false; };
// Pillow has to be installed for the interpreter that runs auto-import.
inline const char* importInstallHelp(std::string_view launcher) {
    if (launcher == "py") return "In a Command Prompt, run py -3 -m pip install Pillow";
    return "Install Pillow for the python3 on the game's PATH. In a virtual environment, run python3 -m pip install Pillow and start the game from that environment.";
}
inline ImportNotice importLaunchNotice(int code) {   // the program could not be started at all
    if (code == 0) return {};
    if (code == 5)   // access denied: the log beside the game cannot be made
        return {"The campaigns in your mods folder were not converted, because the converter could not be started: the game folder cannot be written.\nMove the game out of Program Files or run it as administrator.", false};
    return {std::string("The campaigns in your mods folder were not converted, because ") +
            (code == 2 ? "Python was not found: the game's own Python (modkit\\python) is missing" : "the converter could not be started") +   // 2 = file not found, Windows and POSIX
            ".\nExtract the update zip again into the game folder (or install Python 3.14 or newer with Pillow), then start the game again.", true};
}
inline ImportNotice importRunNotice(int code, std::string_view log) {   // it ran and gave up: the importer names the reason in its log
    if (code == 0) return {};
    constexpr std::string_view mark = "Import failed: ";
    const auto at = log.rfind(mark);
    if (at == std::string_view::npos)
        return {"The campaigns in your mods folder were not converted. The converter needs Python 3.14 or newer with Pillow; campaign-auto.log beside the game says more.", true};
    const auto line = log.substr(at + mark.size());
    std::string why(line.substr(0, (std::min)(line.find_first_of("\r\n"), std::size_t{400})));
    const bool python = why.find("Python") != std::string::npos || why.find("Pillow") != std::string::npos;
    return {"The campaigns in your mods folder were not converted.\n" + why, python};
}
// A mods/ folder the automatic importer converts: an unimported folder with an FST, a campaign FIT, or a known installer name and no missions.
inline bool importSourceCandidate(const std::filesystem::path& source) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::string name = source.filename().string();
    if (!fs::is_directory(source, ec) || name.empty() || name.front() == '.' || name.front() == '_') return false;   // '_converting_*' is another importer's work folder
    if (fs::exists(source / "mod.json", ec) || fs::exists(source / ".campaign-import.json", ec)) return false;
    std::vector<fs::path> roots{source};
    for (fs::directory_iterator i(source, ec), end; !ec && i != end; i.increment(ec))
        if (i->is_directory(ec)) roots.push_back(i->path());
    const auto extIs = [](const fs::path& p, std::string_view want) {
        std::string ext = p.extension().string();
        for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return ext == want;
    };
    bool archives = false, campaigns = false;
    for (const auto& root : roots) {
        std::error_code scan;
        for (fs::directory_iterator i(root, scan), end; !scan && i != end; i.increment(scan))
            archives |= extIs(i->path(), ".fst");
        for (const auto& rel : {fs::path("data/campaign"), fs::path("Data/campaign"), fs::path("campaign")}) {
            std::error_code fits;
            for (fs::directory_iterator i(root / rel, fits), end; !fits && i != end; i.increment(fits))
                campaigns |= extIs(i->path(), ".fit");
        }
    }
    if (archives || campaigns) return true;
    std::string lower = name;
    for (char& c : lower) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    const auto nameNear = [&](std::string_view a, std::string_view b) {
        const std::string_view text = lower;
        for (auto at = text.find(a); at != std::string_view::npos; at = text.find(a, at + 1)) {
            const auto rest = text.substr(at + a.size());
            if (rest.starts_with(b) || (rest.size() > 1 && rest.substr(1).starts_with(b))) return true;
        }
        return false;
    };
    const bool known = lower.find("mcosetup") != std::string::npos || lower.find("omnitech") != std::string::npos ||
                       lower.find("carver") != std::string::npos || lower.find("exodus") != std::string::npos ||
                       nameNear("desert", "fox") || nameNear("mw2", "merc");
    return known && !fs::is_directory(source / "data/missions", ec);
}
inline bool importSourcesPresent(const std::filesystem::path& mods) {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (fs::directory_iterator i(mods, ec), end; !ec && i != end; i.increment(ec))
        if (importSourceCandidate(i->path())) return true;
    return false;
}
const ImportNotice& importNotice();
void dismissImportNotice();
void retryImport();
void drawOptions();
void requestCampaignStart(std::string fit);
std::string takeCampaignStart();

// New Campaign menu: every installed campaign (stock + each mod), not only the mounted layer's.
struct CampaignMenuEntry { std::string key, text, group, author, unavailable; };
std::vector<CampaignMenuEntry> otherModCampaigns();   // all installed campaigns with manifest labels and families; key = "<mod>::<fit>"
std::future<std::vector<CampaignMenuEntry>> scanPackMissions();
inline constexpr std::string_view kStockNoModKey = "::campaign";   // stock campaign with no mod layer mounted
inline bool isCrossModKey(std::string_view key) { return key.find("::") != std::string_view::npos; }
// A packed mission key -> its pack and mission stem; false for stock and loose rows.
inline bool splitPackMission(std::string_view key, std::string& pack, std::string& stem) {
    constexpr std::string_view sep = "::mission:";
    const auto at = key.find(sep);
    pack.clear(); stem.clear();
    if (at == 0 || at == std::string_view::npos || at + sep.size() >= key.size()) return false;
    pack = key.substr(0, at);
    stem = key.substr(at + sep.size());
    return true;
}
// A campaign save's General block records the mounted layers as ActiveMod / ModDeps ("-" = none, an empty quoted string reads back as absent).
inline std::string saveModField(std::string_view value) { return value.empty() ? std::string("-") : std::string(value); }
inline std::string loadModField(std::string_view value) { return value == "-" ? std::string() : std::string(value); }
// The mod a save loads under: its recorded ActiveMod; a save from before the layer keys ran under the mounted mod, so only its packs can differ.
inline std::string saveLoadMod(bool recorded, std::string_view modField, std::string_view activeMod) {
    return recorded ? loadModField(modField) : std::string(activeMod);
}
std::string activeModId();                           // the mounted campaign mod ("" = stock)
bool isMc2xCampaign();
std::string activeModDeps();                           // the mounted add-on layers (MC2_MOD_DEPS)
std::string activeBase();                              // the mounted compatibility base ("" = none), shown read-only in Game Rules
// The mod layers a game runs under: the campaign mod (MC2_ACTIVE_MOD, "" = stock) and the add-ons over it (MC2_MOD_DEPS).
struct ModLayers {
    std::string mod, deps;
    bool operator==(const ModLayers&) const = default;
};
ModLayers sessionLayers();                             // the layers this session started with (Solo Missions' stock rows play on them)
// Mount other layers in this session (owner 11-28: no relaunch): the environment, the previous layers' mod.json settings reverted and
// the new ones applied, gates re-read. false = already mounted. The game rebuilds what it read from the old layers (code/mainmenu.cpp).
bool mountLayers(const ModLayers& layers);
// A otherModCampaigns() key (or "::campaign" = stock with no mod layer) -> the layers its campaign runs under and its campaign FIT.
bool campaignLayers(std::string_view key, ModLayers& layers, std::string& fit);
// Player-readable reason the last campaignLayers refusal gave (an installed campaign whose declared packs are missing); empty otherwise.
const std::string& campaignRefusal();
// One Game List row: a campaign key, a stock key or a family header; `text` is what the row shows.
struct CampaignListRow { std::string key, text; };
constexpr std::string_view kGroupRow = "group:";   // a family header's key: every campaign key carries "::", so it never collides
// Stock campaigns and collapsible pack groups, including packs with no declared family.
template<class Entries>
inline std::vector<CampaignListRow> campaignListRows(const Entries& entries, const std::vector<std::string>& openGroups) {
    std::vector<CampaignListRow> rows{{std::string(kStockNoModKey), "Carver V"}, {"::tutorial", "Training Sims"}};
    const auto family = [](const auto& entry) -> std::string_view { return entry.group; };
    const auto open = [&](std::string_view group) { return std::find(openGroups.begin(), openGroups.end(), group) != openGroups.end(); };
    // A campaign of no family (Keid V, a loose campaign mod) is a top-level row beside the stock ones (owner 12-03).
    for (const auto& entry : entries)
        if (entry.group.empty()) rows.push_back({entry.key, entry.text});
    std::vector<std::string> groups;
    for (const auto& entry : entries)
        if (!entry.group.empty() && std::find(groups.begin(), groups.end(), family(entry)) == groups.end()) groups.emplace_back(family(entry));
    std::sort(groups.begin(), groups.end());   // MC2X above MechCommander Omnitech, whatever campaign sorts first
    for (const auto& group : groups) {
        const long count = std::count_if(entries.begin(), entries.end(), [&](const auto& entry) { return family(entry) == group; });
        if (count == 1) {   // a family of one is a plain top-level row, not a folder (owner 12-03)
            const auto only = std::find_if(entries.begin(), entries.end(), [&](const auto& entry) { return family(entry) == group; });
            rows.push_back({only->key, only->text});
            continue;
        }
        rows.push_back({std::string(kGroupRow) + group, (open(group) ? "- " : "+ ") + group + " (" + std::to_string(count) + ")"});
        if (open(group))
            for (const auto& entry : entries)
                if (family(entry) == group) rows.push_back({entry.key, "    " + entry.text});
    }
    return rows;
}
// `from` (the picked campaign's layers) with the add-ons a new campaign's Game Rules MODS rows ask for, and that campaign mod's own base.
ModLayers rulesLayers(const mc2::rules::GameRules& rules, const ModLayers& from);
// A cross-mod row starts from the layers it mounted; a row of the session's own campaign from the session's layers (not a solo pack's).
// The layers a Solo Missions pack plays under: the pack over the session's mods plus the compat base the pack asks for (baseFor), as a
// campaign pick gets; a stock row (empty pack) or the session's own mod plays on the session's layers.
ModLayers soloLayers(std::string_view pack, const ModLayers& session);
// The layers a career company of the campaign order starts on: the mounted ones when the player started or loaded a campaign on them in this
// session, else the session's own (a Solo Missions pack mounted since the start does not stay).
inline ModLayers careerStart(bool campaignChosen, const ModLayers& mounted, const ModLayers& session) { return campaignChosen ? mounted : session; }
inline ModLayers rulesStart(bool crossModKey, const ModLayers& mounted, const ModLayers& session) { return crossModKey ? mounted : session; }
// A cross-mod campaign pick is only STAGED while its Game Rules dialog is open: nothing is mounted and no roster is rebuilt until ACCEPT.
// cancel() discards it; commit(switchFn) mounts the staged layers (no Rules dialog) and says whether anything was staged.
struct StagedCampaign {
    std::optional<ModLayers> layers;
    void stage(ModLayers l) { layers = std::move(l); }
    void cancel() { layers.reset(); }
    template<class Switch> bool commit(Switch&& switchLayers) { if (!layers) return false; switchLayers(*layers); layers.reset(); return true; }
};
// The compatibility base a campaign mod asks for ("" = none), for the Game Rules dialog's read-only row before the mod is mounted.
std::string baseOfCampaign(std::string_view mod);
}

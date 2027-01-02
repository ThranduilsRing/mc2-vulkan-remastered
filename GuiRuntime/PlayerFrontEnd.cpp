#include "Platform/Clock.hpp"
#include "Platform/NativeFile.hpp"
#include "Platform/Process.hpp"
#include "Platform/DataPath.hpp"
#include "../mclib/campaign_mod_catalogue.h"
#include "../mclib/mc2x_catalogue.h"
#include "PlayerFrontEnd.h"
#include "GuiRuntime_internal.h"
#include "PlayerSettings.h"
#include "ModsModel.h"
#include "QualityPresets.h"
#include "../mclib/ui_chrome_sheets.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../GameOS/gameos/MC2Strings.h"
#include "../code/net/user_paths.h"
#include "../code/atomic_text_write.h"
#include "GraphicsOptionsWindow.h"
#include "imgui.h"
#include "gameos.hpp"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "Gates/render_options_cfg.h"
#include "../3rdparty/include/nlohmann/json.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <chrono>
#include <iterator>
#include <optional>
#include <utility>
#include "Platform/Process.hpp"

namespace PlayerFrontEnd {
namespace fs = std::filesystem;
using Json = nlohmann::json;
bool (*saveRenderOptions)(const mc2::options::RenderOptions&) = nullptr;
bool (*saveContentSettings)(const std::vector<std::pair<std::string, std::string>>&) = nullptr;
namespace {
// options.cfg keys the game owns for its content: the mod layers it mounts at start, the one-shot start a relaunch hands its child,
// and the generated unit/equipment definitions choice. Empty values are stored as "-" (an empty quoted string reads back as absent).
constexpr const char* kActiveModKey = "ActiveMod";
constexpr const char* kModDepsKey = "ModDeps";
constexpr const char* kStartKey = "StartOnBoot";
constexpr const char* kGeneratedKey = "GeneratedDefinitions";
constexpr const char* kBlankCfg = "FITini \r\n\r\n[MechCommander2]\r\n\r\nFITend \r\n";
struct Pack {
    std::string id, kind, group;
    std::vector<std::string> dependencies;
    bool enabled = false;
};
std::vector<Pack> packs;
std::string campaign, base, texture, pendingStart, error;
std::map<std::string, std::optional<std::string>> inheritedEnv;
std::optional<ModLayers> session;
// The mod.json settings the mounted layers set, with the value each key had before (restored by the next layer switch).
std::map<std::string, std::optional<std::string>> layerEnvPrior;

using ImportLaunchResult = mc2::platform::ChildProcess;
struct ImportJob : ImportLaunchResult {
    std::future<ImportLaunchResult> launch;
    template<class Start> void start(Start work) { launch = std::async(std::launch::async, std::move(work)); }
    std::optional<int> launchResult() {
        if (!launch.valid() || launch.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return {};
        try { static_cast<ImportLaunchResult&>(*this) = launch.get(); return errorCode; } catch (...) { return 1; }
    }
    bool valid() const { return launch.valid() || process; }
    std::optional<int> poll() { return launch.valid() ? std::nullopt : mc2::platform::PollProcess(*this); }
    ~ImportJob() {
        if (launch.valid()) { launch.wait(); launchResult(); }
        mc2::platform::CancelProcess(*this);
    }
} importJob;
bool importStarted = false;
std::string importError;
ImportNotice notice;
Json importStatus = Json::object();

void startImport() {
    if (importJob.valid()) return;
    importStarted = true;
    importError.clear();
    notice = {};
    importStatus = Json::object();
    // File creation and process/job setup can block too; publish through the future.
    try { importJob.start([]() -> ImportLaunchResult {
        std::error_code ec;
        if (!fs::is_regular_file("tools/import_campaign.py", ec)) return {};
        if (!importSourcesPresent("mods")) return {};
        auto args = mc2::platform::PythonWords({}, mc2::platform::PythonCommand());
        args.insert(args.end(), {"tools/import_campaign.py", "--auto", "--deploy", "."});
        return mc2::platform::SpawnBackground(args, "campaign-auto.log", true, true);
    }); } catch (const std::exception& e) { importError = std::string("Could not start campaign importer: ") + e.what(); notice = {importError, false}; }
}

std::optional<std::string> env(std::string_view key) {
    const char* value = mc2::gate::envText(std::string(key).c_str());
    return value ? std::optional<std::string>(value) : std::nullopt;
}
void setEnv(std::string_view key, std::string_view value) {
    inheritedEnv.try_emplace(std::string(key), env(key));
    mc2::platform::SetProcessEnvironment(std::string(key).c_str(), std::string(value).c_str());
}
// The mounted layers' mod.json "env" settings; a key the player's shell set before start-up keeps the shell's value.
void applyLayerEnv() {
    std::vector<std::string> refused;
    const auto settings = layerEnv("mods", activeModId(), activeModDeps(), &refused);
    for (const auto& key : refused) std::printf("[mod] setting %s ignored: a mod may not set it (the MODS window names it)\n", key.c_str());
    for (const auto& [key, value] : settings) {
        if (const auto inherited = inheritedEnv.find(key); inherited != inheritedEnv.end()) {
            if (const auto& [name, saved] = *inherited; saved) continue;
        } else if (env(key)) continue;
        layerEnvPrior.try_emplace(key, env(key));
        setEnv(key, value);
    }
}
Json readJson(const fs::path& path) {
    auto result = Json::parse(mc2::platform::ReadReplaceableFile(path), nullptr, false);
    return result.is_object() ? result : Json::object();
}
std::string text(const Json& json, std::string_view key, std::string_view fallback = {}) {
    const auto it = json.find(key);
    return it != json.end() && it->is_string() ? it->get<std::string>() : std::string(fallback);
}
ImportNotice sourceNotice(const Json& status) {
    if (!status.contains("sources") || !status["sources"].is_object()) return {};
    for (const auto& [name, entry] : status["sources"].items()) {
        if (name.starts_with('_')) continue;   // an import work folder, no source (status left by an older build)
        const std::string why = entry.is_object() ? text(entry, "error") : std::string();
        if (!why.empty()) return {"mods/" + name + " could not be converted:\n" + why.substr(0, (std::min)(why.find('\n'), std::size_t{400})) + "\nMore in campaign-auto.log beside the game.", false};
    }
    return {};
}
std::string cfgPath() { return mc2::net::userFile("options.cfg"); }
// A content key's value in options.cfg text ("" when absent or "-").
std::string cfgValue(std::string_view cfg, std::string_view key) {
    auto value = mc2::options::cfg::get(cfg, key).value_or("");
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
    return loadModField(value);
}
std::string setCfgValue(std::string cfg, std::string_view key, std::string_view value) {
    if (cfg.empty()) cfg = kBlankCfg;
    return mc2::options::cfg::setRaw(std::move(cfg), "MechCommander2", key, 's', "\"" + saveModField(value) + "\"");
}
std::vector<fs::path> files(const fs::path& path) {
    std::vector<fs::path> result;
    std::error_code ec;
    for (fs::directory_iterator i(path, ec), end; !ec && i != end; i.increment(ec))
        result.push_back(i->path());
    std::sort(result.begin(), result.end());
    return result;
}
bool importSourceHidden(std::string_view view) {
    const std::string id(view);
    return importStatus.contains("sources") && importStatus["sources"].contains(id) && !importStatus["sources"][id].contains("error");
}
// The installed packs and which of them the mounted layers enable: what a relaunch needs to pick a campaign's base and keep
// the mounted texture pack and add-ons.
void scan() {
    packs.clear();
    campaign = activeModId();
    base.clear();
    texture.clear();
    const auto deps = activeModDeps();
    for (const auto& dir : files("mods")) {
        if (mc2::load::checkpoint) mc2::load::checkpoint();   // inside a mod switch (Rules ACCEPT): pump per pack
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        const auto id = dir.filename().string();
        if (id.empty() || id[0] == '.') continue;
        std::ifstream manifest(dir / "mod.json");
        const auto json = manifest.is_open() ? Json::parse(manifest, nullptr, false) : Json::object();
        const auto object = json.is_object() ? json : Json::object();
        bool campaigns = false, missions = false;
        for (const auto& file : files(dir / "data" / "campaign")) campaigns |= file.extension() == ".fit" || file.extension() == ".FIT";
        for (const auto& file : files(dir / "data" / "missions")) missions |= file.extension() == ".fit" || file.extension() == ".FIT";
        Pack pack;
        pack.id = id;
        pack.kind = packKind(text(object, "type"), id, campaigns, missions);
        pack.group = text(object, "radioGroup");
        if (object.contains("dependencies") && object["dependencies"].is_array())
            for (const auto& dep : object["dependencies"]) if (dep.is_string()) pack.dependencies.push_back(dep.get<std::string>());
        pack.enabled = contains(deps, id);
        if (pack.enabled && pack.kind == "dependency") base = id;
        if (pack.enabled && pack.group == "texture-quality") texture = id;
        packs.push_back(std::move(pack));
    }
}
// The compatibility base a campaign mod asks for: its declared compat dependency, else what its mission scripts need.
std::string baseFor(std::string_view mod) {
    if (mod.empty()) return {};
    for (const auto& pack : packs) if (pack.id == mod && !pack.dependencies.empty()) {
        for (const auto& dep : pack.dependencies) if (dep == "mco-compat" || dep == "mc2x-compat") return dep;
    }
    for (const auto& pack : packs) if (pack.id == mod && pack.kind == "assets") return {};
    bool high = false;
    const auto missions = fs::path("mods") / mod / "data" / "missions";
    for (const auto& dir : {missions, missions / "warriors"}) {
        for (const auto& file : files(dir)) {
            auto ext = file.extension().string();
            for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (ext != ".fit" && ext != ".abl" && ext != ".abi") continue;
            std::ifstream input(file, std::ios::binary);
            if (usesMagicAttack(input, high)) return "mco-compat";
        }
    }
    return high ? "mc2x-compat" : "";
}
void autoBase() { base = baseFor(campaign); }
std::string dependencies() {
    return pickerDependencies(packs, campaign, base, texture);
}
// One-time migration from the retired launcher's launcher_env.json (left on disk untouched): its option rows and cheats go into
// options.cfg, its content choice becomes ActiveMod/ModDeps, and the generated-definitions choice becomes GeneratedDefinitions.
void migrateLauncherFile(std::string& cfg) {
    auto settings = readJson("launcher_env.json");
    if (settings.empty()) return;
    if (cfg.empty()) cfg = kBlankCfg;
    migrateLegacySettings(settings, cfg);
    retireEnvKeys(settings, cfg, mc2::mods::catalogue("mods"));
    if (!mc2::options::cfg::get(cfg, kActiveModKey))
        cfg = setCfgValue(std::move(cfg), kActiveModKey, text(settings, "last_campaign"));
    if (!mc2::options::cfg::get(cfg, kModDepsKey))
        cfg = setCfgValue(std::move(cfg), kModDepsKey, savedDependencies(settings));
    if (!mc2::options::cfg::get(cfg, kGeneratedKey) && text(settings, "last_data_driven") == "1")
        cfg = setCfgValue(std::move(cfg), kGeneratedKey, "1");
    std::printf("[PLAYER_SETTINGS] migrated launcher_env.json into options.cfg\n");
}
}

const ImportNotice& importNotice() { return notice; }
void dismissImportNotice() { notice = {}; }
void retryImport() { notice = {}; startImport(); }

void loadSettings() {
    // Harness runs (MC2_LAUNCHER_ENV_JSON=0) mount what their environment names and never read the player's saved content.
    if (!mc2::gate::get<"MC2_LAUNCHER_ENV_JSON">()) return;
    const auto path = cfgPath();
    const auto original = mc2::options::cfg::readForUpdate(path.c_str());
    if (!original) { error = "Could not read options.cfg."; return; }
    auto cfg = *original;
    if (!mc2::options::cfg::get(cfg, kActiveModKey)) migrateLauncherFile(cfg);
    // A one-shot start an older build's mod relaunch left behind: content switches in-session now, so it is only cleared.
    if (!cfgValue(cfg, kStartKey).empty()) cfg = setCfgValue(std::move(cfg), kStartKey, "");
    if (cfg != *original && mc2::io::writeTextFileAtomic(path, cfg)) error = "Could not update options.cfg.";
    if (!env(mc2::gate::name<"MC2_ACTIVE_MOD">())) {
        setEnv(mc2::gate::name<"MC2_ACTIVE_MOD">(), cfgValue(cfg, kActiveModKey));
        if (!env(mc2::gate::name<"MC2_MOD_DEPS">())) setEnv(mc2::gate::name<"MC2_MOD_DEPS">(), cfgValue(cfg, kModDepsKey));
    }
    const bool generated = cfgValue(cfg, kGeneratedKey) == "1";
    for (const auto& [key, value] : {std::pair{mc2::gate::name<"MC2_UNIT_PROFILE_DATA">(), generated ? "1" : ""},
         {mc2::gate::name<"MC2_UNIT_DEFINITION_SOURCE">(), generated ? "generated" : ""}, {mc2::gate::name<"MC2_EQUIPMENT_DEFINITION_SOURCE">(), generated ? "generated" : ""}})
        if (!env(key)) setEnv(key, value);
    applyLayerEnv();
    mc2::gate::invalidateAll();
}

void requestCampaignStart(std::string fit) { pendingStart = std::move(fit); }
std::string takeCampaignStart() { return std::exchange(pendingStart, {}); }

std::string activeModId() { return env(mc2::gate::name<"MC2_ACTIVE_MOD">()).value_or(""); }
std::string activeModDeps() { return env(mc2::gate::name<"MC2_MOD_DEPS">()).value_or(""); }

ModLayers sessionLayers() {
    if (!session) session = ModLayers{activeModId(), activeModDeps()};
    return *session;
}

bool mountLayers(const ModLayers& layers) {
    (void)sessionLayers();   // the layers the session started with, before the first switch replaces them
    if (layers.mod == activeModId() && layers.deps == activeModDeps()) return false;
    // The previous layers' mod.json settings go back to what they were before those layers set them.
    for (const auto& [key, prior] : std::exchange(layerEnvPrior, {})) setEnv(key, prior.value_or(""));
    setEnv(mc2::gate::name<"MC2_ACTIVE_MOD">(), layers.mod);
    setEnv(mc2::gate::name<"MC2_MOD_DEPS">(), layers.deps);
    applyLayerEnv();
    mc2::gate::invalidateAll();
    return true;
}

std::vector<CampaignMenuEntry> otherModCampaigns() {
    // Rescanned on every menu open (cheap: a few small FITs); import sources stay hidden while the importer reports them.
    std::vector<CampaignMenuEntry> result;
    for (auto& entry : modCampaignEntries(scanModCampaigns("mods"), "", importSourceHidden))
        result.push_back({std::move(entry.key), std::move(entry.text), std::move(entry.group), std::move(entry.author), std::move(entry.unavailable)});
    return result;
}

std::future<std::vector<CampaignMenuEntry>> scanPackMissions() {
    return std::async(std::launch::async, [status = importStatus] {
        std::vector<CampaignMenuEntry> result;
        auto hidden = [&](std::string_view id) {
            return status.contains("sources") && status["sources"].contains(std::string(id)) &&
                   !status["sources"][std::string(id)].contains("error");
        };
        for (auto& entry : modMissionEntries(scanModCampaigns("mods", true), hidden))
            result.push_back({std::move(entry.key), std::move(entry.text), std::move(entry.group)});
        // MODDING-07.2: catalogue missions not installed; a missing or malformed catalogue adds nothing.
        auto file = mc2::platform::OpenDataStream("data/defs/ui/mc2x_catalogue.json", std::ios::binary);
        if (file) {
            const auto catalogue = mc2::mc2x_catalogue::parse(std::string(std::istreambuf_iterator<char>(file), {}),
                                                              mc2::mc2x_catalogue::installedMods("mods"));
            for (const auto& mission : catalogue.missions)
                if (!mission.installed)
                    result.push_back({mc2::mc2x_catalogue::rowKey(mission), mc2::mc2x_catalogue::rowText(mission),
                                      std::string(mc2::mc2x_catalogue::kRowGroup), "", mission.status});
        }
        return result;
    });
}

bool isMc2xCampaign() {
    const auto active = activeModId();
    if (active.empty()) return false;
    const auto mods = scanModCampaigns("mods", false, active);
    return isMc2xCampaign(mods, active);
}

// A dependency mod layer (mc2x-compat) keeps its own texts only in a campaign of its family: the text catalog asks this.
static const bool mc2xFamilyProbeSet = (MC2Strings::SetCampaignFamilyProbe(&isMc2xCampaign), true);

static std::string campaignRefusalText;
const std::string& campaignRefusal() { return campaignRefusalText; }

bool campaignLayers(std::string_view key, ModLayers& layers, std::string& fit) {
    std::string mod;
    campaignRefusalText.clear();
    if (!splitCampaignKey(key, mod, fit)) return false;
    // A partial install lists the campaign as unavailable; picking it must not start it with content missing. The stock campaign needs no
    // pack (an empty pack name scans them all): one incomplete pack must not refuse it.
    if (!mod.empty()) for (const auto& installed : scanModCampaigns("mods", false, mod)) {
        if (installed.unavailable.empty()) continue;
        campaignRefusalText = "This campaign is unavailable: " + installed.unavailable + ".";
        return false;
    }
    if (!mod.empty())
        if (const auto missing = mc2::mods::missingNeed("mods", mod); !missing.empty()) {
            campaignRefusalText = "This campaign needs the pack folder '" + missing + "', which is not installed.";
            return false;
        }
    // The mounted texture pack and add-ons stay; the campaign's compatibility base replaces the mounted one.
    scan();
    campaign = mod;
    autoBase();
    layers = {mod, dependencies()};
    return true;
}

std::string baseOfCampaign(std::string_view mod) {
    scan();
    return baseFor(mod);
}

std::string activeBase() {
    scan();
    return base;
}

ModLayers rulesLayers(const mc2::rules::GameRules& rules, const ModLayers& from) {
    // A campaign's own MC2X/MCO base is not a stock-campaign pick: it stays mounted and replaces any other compat base. The base is
    // the one that campaign mod asks for (baseFor), not whichever base happens to be mounted; the front end's own picks are left as they are.
    scan();
    return {from.mod, mc2::mods::withCampaignBase(mc2::mods::dependencies(from.deps, rules.mods, mc2::mods::catalogue("mods")), baseFor(from.mod))};
}

ModLayers soloLayers(std::string_view pack, const ModLayers& session) {
    if (pack.empty() || pack == session.mod) return session;
    scan();
    const std::string deps = session.mod.empty() ? session.deps : session.deps.empty() ? session.mod : session.mod + "," + session.deps;
    return {std::string(pack), mc2::mods::withCampaignBase(deps, baseFor(pack))};
}

static void drawCommunityCredits() {
    const auto* vp = ImGui::GetMainViewport();
    int bx = 0, by = 0, bw = static_cast<int>(vp->Size.x), bh = static_cast<int>(vp->Size.y);
    gos_ComputeUiCanvasBox(bw, bh, &bx, &by, &bw, &bh);
    const auto bay = mc2::ui_chrome::menuCreditsBay(static_cast<float>(bw), static_cast<float>(bh));
    const float scale = static_cast<float>(bh) / 1080.0f;
    ImGui::PushFont(gui_runtime_detail::findUiFont("roboto", static_cast<int>(18 * scale)));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.09f, 0.10f, 0.11f, 1));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.94f, 0.78f, 0.24f, 1));
    ImGui::PushStyleColor(ImGuiCol_TextLink, ImVec4(1, 0.84f, 0.32f, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * scale, 12 * scale));
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + bx + bay[0], vp->Pos.y + by + bay[1]), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(bay[2], bay[3]), ImGuiCond_Always);
    if (ImGui::Begin("##menu_community", nullptr, ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse)) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted("Celebrating 25 years of MechCommander 2");
        ImGui::Separator();
        ImGui::TextUnformatted("For a quarter of a century, players and creators have kept the dropships flying. "
            "Every mission shared, tool built and helping hand has given this game another home. Thank you for keeping MC2 alive.");
        ImGui::Spacing();
        ImGui::TextUnformatted("Two individuals in particular have kept this game alive for 25+ years:");
        const auto openURL = ImGui::GetPlatformIO().Platform_OpenInShellFn;
        ImGui::GetPlatformIO().Platform_OpenInShellFn = [](ImGuiContext*, auto url) { return mc2::platform::OpenUrl(url) == 0; };
        ImGui::TextLinkOpenURL("Wolfman", "https://mc2x.net/");
        ImGui::SameLine(); ImGui::TextUnformatted("and Magic,");
        ImGui::TextUnformatted("supported by many, many others.");
        ImGui::Spacing();
        ImGui::TextUnformatted("A special thank-you to alariq for the OpenGL/Linux port that this project builds on.");
        ImGui::TextLinkOpenURL("alariq's OpenGL/Linux port", "https://github.com/alariq/mc2");
        ImGui::GetPlatformIO().Platform_OpenInShellFn = openURL;
        ImGui::Spacing();
        ImGui::SeparatorText("Credits");
        ImGui::TextUnformatted("MC2X campaigns: Wolfman, et al");
        {
            // Owner 11-15/12-03: one collapsible header per credits group, collapsed by default. The file's preamble
            // (title and provenance note) is for readers of CREDITS.txt, not the menu.
            static const mc2::ui_chrome::CreditsDoc credits = [] {
                std::ifstream stream("CREDITS.txt", std::ios::binary);
                return mc2::ui_chrome::parseCredits(stream ? std::string(std::istreambuf_iterator<char>(stream), {})
                                                           : std::string("CREDITS.txt is missing from this installation."));
            }();
            for (size_t i = 0; i < credits.sections.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::CollapsingHeader(credits.sections[i].title.c_str()))
                    ImGui::TextUnformatted(credits.sections[i].body.c_str());
                ImGui::PopID();
            }
        }
        ImGui::TextUnformatted("Free forever.");
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(3);
    ImGui::PopFont();
}

void drawMainMenu(bool showCredits) {
    if (!ImGui::GetCurrentContext()) return;
    if (showCredits) drawCommunityCredits();
    // Community campaigns dropped into mods/ are converted in the background; the New Campaign list shows them once done.
    if (!importStarted) {
        std::error_code ec;
        if (fs::is_regular_file("mods/.release-campaigns.json", ec)) {
            for (const auto& entry : otherModCampaigns())
                std::printf("[release-campaign] %s %s\n", entry.key.c_str(), entry.text.c_str());
        }
        startImport();
    }
    if (const auto result = importJob.launchResult(); result && *result) {
        std::printf("Campaign importer did not start (code %d); Python 3.14 or newer with Pillow is required\n", *result);
        notice = importLaunchNotice(*result);
    }
    static Uint64 nextImportRead = 0;
    if (importJob.valid() && mc2::platform::TicksMilliseconds() >= nextImportRead) {
        nextImportRead = mc2::platform::TicksMilliseconds() + 250;
        importStatus = readJson("mods/.campaign-auto.json");
        if (const auto result = importJob.poll()) {
            if (*result) {
                std::printf("Automatic campaign import failed (code %d); see campaign-auto.log\n", *result);
                notice = importRunNotice(*result, mc2::platform::ReadReplaceableFile("campaign-auto.log"));
            }
            importStatus = readJson("mods/.campaign-auto.json");
            if (!*result) notice = sourceNotice(importStatus);
        }
    }
}

void drawOptions() {
    if (!ImGui::CollapsingHeader("Player settings", ImGuiTreeNodeFlags_DefaultOpen)) return;
    static mc2::options::RenderOptions draft;
    static std::optional<mc2::options::RenderOptions> seen;
    static bool dirty = false;
    static bool wasEditing = false;
    static std::string savedCfg;
    if (!seen || (!dirty && *seen != mc2::options::current())) {
        draft = {};
        savedCfg = mc2::options::cfg::readTextFile(cfgPath().c_str());
        mc2::options::cfg::loadFromText(draft, savedCfg);
        seen = mc2::options::current();
    }
    bool changed = false;
    for (const auto& preset : k_gfxPresets) {
        if (ImGui::Button(preset.label)) {
            preset.apply(draft);
            changed = true;
        }
        ImGui::SameLine();
    }
    ImGui::NewLine();
    static constexpr int shadowMB[] = {27, 107, 164};
    ImGui::Text("Approximate fixed VRAM: %d MB (excludes mission textures/geometry)",
        256 + 96 + 8 + shadowMB[std::clamp(draft.shadowQuality, 0, 2)]);
    for (const auto& option : mc2::options::kOptions) {
        const char* label = std::string_view(option.key) == "RemasteredBuildings" ? "Remastered buildings (off: Classic)" : std::string_view(option.key) == "MechLabLocations" ? "Mech lab: Locations view (off: Classic grid)" : std::string_view(option.key) == "OmniMechRules" ? "OMNIMECH RULES" : option.key;
        if (option.kind == mc2::options::Kind::Bool) {
            changed |= ImGui::Checkbox(label, &(draft.*option.b));
            if (std::string_view(option.key) == "OmniMechRules" && ImGui::IsItemHovered())
                ImGui::SetTooltip("Only in the experimental hardpoint lab: OmniMechs have fixed armor and free weapon places. Off: they follow the same rules as every other 'Mech.");
        }
        else if (option.kind == mc2::options::Kind::Long) {
            if (std::string_view(option.key) == "WaterReflections") {
                continue; // Legacy material/profile switch; player budget controls follow.
            } else if (std::string_view(option.key) == "CameraView") {
                const char* labels[] = {"Stock", "Closer", "Wide"};
                changed |= ImGui::Combo("Camera view (next mission)", &(draft.*option.l), labels, IM_ARRAYSIZE(labels));
            } else if (std::string_view(option.key) == "AtmosphereQuality") {
                const char* labels[] = {"Off", "Low", "High"};
                changed |= ImGui::Combo("Atmosphere (fog and sun haze)", &(draft.*option.l), labels, IM_ARRAYSIZE(labels));
            } else if (std::string_view(option.key) == "ValleyFog") {
                const char* labels[] = {"Off", "Low", "High"};
                changed |= ImGui::Combo("Valley fog banks", &(draft.*option.l), labels, IM_ARRAYSIZE(labels));
            } else if (std::string_view(option.key) == "DrawDistance") {
                continue; // DrawDistance GUI row is a later lane
            } else if (std::string_view(option.key) == "SpatialAA") {
                const char* labels[] = {"Off", "SMAA 1x", "FXAA", "CMAA2", "FSR 3.1 native AA"};
                changed |= ImGui::Combo("Anti-aliasing", &(draft.*option.l), labels, IM_ARRAYSIZE(labels));
            } else changed |= ImGui::SliderInt(label, &(draft.*option.l), static_cast<int>(option.lo), static_cast<int>(option.hi));
        } else changed |= ImGui::SliderFloat(label, &(draft.*option.f), static_cast<float>(option.lo), static_cast<float>(option.hi));
    }
    dirty |= changed;
    const bool committed = mc2::options::cfg::editCommitted(changed, ImGui::IsAnyItemActive(), wasEditing);
    if (ImGui::Button("Save player settings") || (dirty && committed)) {
        if (!saveRenderOptions || !saveRenderOptions(draft)) error = "Could not save options.cfg.";
        else {
            mc2::options::publish(draft);
            seen = mc2::options::current();
            dirty = false;
            error.clear();
        }
    }
    ImGui::TextWrapped("SMAA 1x is the default, without history or jitter. FSR 3.1 native AA is an optional temporal mode.");
    // Content choices the game reads at start: the texture pack layer and the generated unit/equipment definitions.
    ImGui::SeparatorText("Next start");
    const auto savedDeps = mc2::options::cfg::get(savedCfg, kModDepsKey) ? cfgValue(savedCfg, kModDepsKey) : activeModDeps();
    static std::vector<modsmodel::PackRow> rows;   // rescanned only when the saved layers change, not per frame
    static std::optional<std::string> rowsDeps;
    if (rowsDeps != savedDeps) { rows = modsmodel::listPacks("mods", savedDeps); rowsDeps = savedDeps; }
    const auto pack = modsmodel::texturePackIn(rows, savedDeps);
    if (ImGui::BeginCombo("Texture pack", pack.empty() ? "None" : pack.c_str())) {
        std::optional<std::string> picked;
        if (ImGui::Selectable("None", pack.empty())) picked = std::string();
        for (const auto& p : rows) if (p.texture() && ImGui::Selectable(p.id.c_str(), p.id == pack)) picked = p.id;
        ImGui::EndCombo();
        if (picked && *picked != pack) {
            const auto mod = mc2::options::cfg::get(savedCfg, kActiveModKey) ? cfgValue(savedCfg, kActiveModKey) : activeModId();
            if (modsmodel::saveTexturePack(saveContentSettings, rows, mod, savedDeps, *picked)) seen.reset();
            else error = "Could not save options.cfg.";
        }
    }
    bool generated = cfgValue(savedCfg, kGeneratedKey) == "1";
    if (ImGui::Checkbox("Generated unit/equipment definitions", &generated)) {
        if (modsmodel::saveGeneratedDefinitions(saveContentSettings, generated)) seen.reset();
        else error = "Could not save options.cfg.";
    }
    if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
}
}

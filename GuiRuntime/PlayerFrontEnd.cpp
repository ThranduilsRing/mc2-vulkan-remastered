#include "../mclib/campaign_mod_catalogue.h"
#include "PlayerFrontEnd.h"
#include "GuiRuntime_internal.h"
#include "PlayerSettings.h"
#include "QualityPresets.h"
#include "../mclib/ui_chrome_sheets.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "../code/net/user_paths.h"
#include "GraphicsOptionsWindow.h"
#include "imgui.h"
#include "gameos.hpp"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "Gates/render_options_cfg.h"
#include "../3rdparty/include/nlohmann/json.hpp"
#include <SDL.h>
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
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#include <spawn.h>
extern char** environ;
#include <sys/wait.h>
#include <signal.h>
#endif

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
struct Pack {
    std::string id, kind, group;
    std::vector<std::string> dependencies;
    bool enabled = false;
};
std::vector<Pack> packs;
std::string campaign, base, texture, pendingStart, pendingLaunch, pendingLoad, error;
bool restart = false;
std::map<std::string, std::optional<std::string>> inheritedEnv;

struct ImportLaunchResult {
#ifdef _WIN32
    struct Handle {
        HANDLE value;
        explicit Handle(HANDLE handle) noexcept : value(handle) {}
        Handle(const Handle&) = delete;
        Handle& operator=(const Handle&) = delete;
        ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
        HANDLE release() noexcept { const auto handle = value; value = nullptr; return handle; }
    };
    HANDLE process = nullptr, job = nullptr;
#else
    pid_t process = -1;
#endif
    int errorCode = 0;
};
struct ImportJob {
    std::future<ImportLaunchResult> launch;
    template<class Start> void start(Start work) { launch = std::async(std::launch::async, std::move(work)); }
    std::optional<int> launchResult() {
        if (!launch.valid() || launch.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return {};
        try {
            const auto result = launch.get();
            process = result.process;
#ifdef _WIN32
            job = result.job;
#endif
            return result.errorCode;
        } catch (...) { return 1; }
    }
#ifdef _WIN32
    HANDLE process = nullptr, job = nullptr;
    bool valid() const { return launch.valid() || process != nullptr; }
    std::optional<int> poll() {
        if (launch.valid()) return {};
        if (!process || WaitForSingleObject(process, 0) != WAIT_OBJECT_0) return {};
        DWORD code = 1;
        GetExitCodeProcess(process, &code);
        CloseHandle(process); process = nullptr;
        CloseHandle(job); job = nullptr;
        return static_cast<int>(code);
    }
    ~ImportJob() {
        if (launch.valid()) { launch.wait(); launchResult(); }
        // Closing the job cancels the converter without waiting during game exit.
        if (job) CloseHandle(job);
        if (process) CloseHandle(process);
    }
#else
    pid_t process = -1;
    bool valid() const { return launch.valid() || process > 0; }
    std::optional<int> poll() {
        if (launch.valid()) return {};
        int status = 0;
        if (process <= 0 || waitpid(process, &status, WNOHANG) != process) return {};
        process = -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    ~ImportJob() { if (launch.valid()) { launch.wait(); launchResult(); } if (process > 0) kill(process, SIGTERM); }
#endif
} importJob;
bool importStarted = false;
std::string importError;
Json importStatus = Json::object();

void startImport() {
    if (importJob.valid()) return;
    importStarted = true;
    importError.clear();
    importStatus = Json::object();
    // File creation and process/job setup can block too; publish through the future.
    try { importJob.start([]() -> ImportLaunchResult {
#ifdef _WIN32
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        const ImportLaunchResult::Handle log(CreateFileW(L"campaign-auto.log", GENERIC_WRITE, FILE_SHARE_READ, &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (log.value == INVALID_HANDLE_VALUE) return {nullptr, nullptr, static_cast<int>(GetLastError())};
        const ImportLaunchResult::Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = log.value;
        startup.hStdError = log.value;
        startup.hStdInput = input.value;
        PROCESS_INFORMATION process{};
        ImportLaunchResult::Handle job(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        const bool managed = job.value && SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        std::wstring command = L"py -3 tools/import_campaign.py --auto --deploy .";
        // background-launch: trusted campaign converter, no installer execution or window.
        const bool launched = managed && CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | IDLE_PRIORITY_CLASS | CREATE_SUSPENDED, nullptr, nullptr, &startup, &process) != 0;
        const auto launchError = GetLastError();
        if (!launched) return {nullptr, nullptr, static_cast<int>(launchError)};
        if (!AssignProcessToJobObject(job.value, process.hProcess)) {
            const auto code = GetLastError();
            TerminateProcess(process.hProcess, code);
            CloseHandle(process.hThread); CloseHandle(process.hProcess);
            return {nullptr, nullptr, static_cast<int>(code)};
        }
        ResumeThread(process.hThread);
        CloseHandle(process.hThread);
        return {process.hProcess, job.release(), 0};
#else
        pid_t child = -1;
        char* const args[] = {const_cast<char*>("python3"), const_cast<char*>("tools/import_campaign.py"),
            const_cast<char*>("--auto"), const_cast<char*>("--deploy"), const_cast<char*>("."), nullptr};
        const int code = posix_spawnp(&child, args[0], nullptr, nullptr, args, environ);
        return {code == 0 ? child : -1, code};
#endif
    }); } catch (const std::exception& e) { importError = std::string("Could not start campaign importer: ") + e.what(); }
}

std::optional<std::string> env(std::string_view key) {
    const char* value = mc2::gate::envText(std::string(key).c_str());
    return value ? std::optional<std::string>(value) : std::nullopt;
}
void setEnv(std::string_view key, std::string_view value) {
    inheritedEnv.try_emplace(std::string(key), env(key));
#ifdef _WIN32
    _putenv_s(std::string(key).c_str(), std::string(value).c_str());
#else
    if (value.empty()) unsetenv(std::string(key).c_str());
    else setenv(std::string(key).c_str(), std::string(value).c_str(), 1);
#endif
}
Json readJson(const fs::path& path) {
#ifdef _WIN32
    // Read once and close, sharing delete/write: the campaign importer replaces mods/.campaign-auto.json while we poll it,
    // and an ifstream held open without FILE_SHARE_DELETE makes that replace fail with Access denied.
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Json::object();
    std::string bytes;
    char chunk[4096];
    DWORD got = 0;
    while (ReadFile(file, chunk, sizeof(chunk), &got, nullptr) && got) bytes.append(chunk, got);
    CloseHandle(file);
    auto result = Json::parse(bytes, nullptr, false);
#else
    std::ifstream stream(path);
    if (!stream) return Json::object();
    auto result = Json::parse(stream, nullptr, false);
#endif
    return result.is_object() ? result : Json::object();
}
std::string text(const Json& json, std::string_view key, std::string_view fallback = {}) {
    const auto it = json.find(key);
    return it != json.end() && it->is_string() ? it->get<std::string>() : std::string(fallback);
}
std::string cfgPath() { return mc2::net::userFile("options.cfg"); }
// A content key's value in options.cfg text ("" when absent or "-").
std::string cfgValue(std::string_view cfg, std::string_view key) {
    auto value = mc2::options::cfg::get(cfg, key).value_or("");
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
    return loadModField(value);
}
std::string setCfgValue(std::string cfg, std::string_view key, std::string_view value) {
    if (cfg.empty()) cfg = "FITini \r\n\r\n[MechCommander2]\r\n\r\nFITend \r\n";
    return mc2::options::cfg::setRaw(std::move(cfg), "MechCommander2", key, 's', "\"" + saveModField(value) + "\"");
}
// Start-up only, before CPrefs reads options.cfg; later writes go through saveContentSettings so CPrefs keeps them.
bool writeCfg(std::string_view target, std::string_view cfg) {
    const std::string path(target);
    const auto temporary = path + ".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream << cfg;
        if (!stream.flush()) return false;
    }
#ifdef _WIN32
    return MoveFileExA(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code ec;
    fs::rename(temporary, path, ec);
    return !ec;
#endif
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
void autoBase() {
    if (campaign.empty()) { base.clear(); return; }
    for (const auto& pack : packs) if (pack.id == campaign && !pack.dependencies.empty()) {
        for (const auto& dep : pack.dependencies) if (dep == "mco-compat" || dep == "mc2x-compat") { base = dep; return; }
    }
    for (const auto& pack : packs) if (pack.id == campaign && pack.kind == "assets") { base.clear(); return; }
    bool high = false, magic = false;
    const auto missions = fs::path("mods") / campaign / "data" / "missions";
    for (const auto& dir : {missions, missions / "warriors"}) {
        for (const auto& file : files(dir)) {
            const auto ext = file.extension().string();
            if (ext != ".fit" && ext != ".abl" && ext != ".abi") continue;
            std::ifstream input(file, std::ios::binary);
            std::string source(262144, '\0');
            input.read(source.data(), source.size());
            source.resize(static_cast<std::size_t>(input.gcount()));
            std::transform(source.begin(), source.end(), source.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            magic |= source.find("magicattack") != std::string::npos;
            high |= hasHighObjectNumber(source);
        }
    }
    base = magic ? "mco-compat" : high ? "mc2x-compat" : "";
}
std::string dependencies() {
    return pickerDependencies(packs, campaign, base, texture);
}
// One-time migration from the retired launcher's launcher_env.json (left on disk untouched): its option rows and cheats go into
// options.cfg, its content choice becomes ActiveMod/ModDeps, and the generated-definitions choice becomes GeneratedDefinitions.
void migrateLauncherFile(std::string& cfg) {
    auto settings = readJson("launcher_env.json");
    if (settings.empty() || cfg.empty()) return;
    migrateLegacySettings(settings, cfg);
    retireEnvKeys(settings, cfg);
    cfg = setCfgValue(std::move(cfg), kActiveModKey, text(settings, "last_campaign"));
    cfg = setCfgValue(std::move(cfg), kModDepsKey, savedDependencies(settings));
    if (text(settings, "last_data_driven") == "1") cfg = setCfgValue(std::move(cfg), kGeneratedKey, "1");
    std::printf("[PLAYER_SETTINGS] migrated launcher_env.json into options.cfg\n");
}
}

void loadSettings() {
    // Harness runs (MC2_LAUNCHER_ENV_JSON=0) mount what their environment names and never read the player's saved content.
    if (!mc2::gate::get<"MC2_LAUNCHER_ENV_JSON">()) return;
    const auto path = cfgPath();
    auto cfg = mc2::options::cfg::readTextFile(path.c_str());
    const auto original = cfg;
    if (!mc2::options::cfg::get(cfg, kActiveModKey)) migrateLauncherFile(cfg);
    const auto start = cfgValue(cfg, kStartKey);
    if (!start.empty()) cfg = setCfgValue(std::move(cfg), kStartKey, "");
    if (cfg != original && !writeCfg(path, cfg)) error = "Could not update options.cfg.";
    if (!env(mc2::gate::name<"MC2_ACTIVE_MOD">())) {
        setEnv(mc2::gate::name<"MC2_ACTIVE_MOD">(), cfgValue(cfg, kActiveModKey));
        if (!env(mc2::gate::name<"MC2_MOD_DEPS">())) setEnv(mc2::gate::name<"MC2_MOD_DEPS">(), cfgValue(cfg, kModDepsKey));
    }
    const bool generated = cfgValue(cfg, kGeneratedKey) == "1";
    for (const auto& [key, value] : {std::pair{mc2::gate::name<"MC2_UNIT_PROFILE_DATA">(), generated ? "1" : ""},
         {mc2::gate::name<"MC2_UNIT_DEFINITION_SOURCE">(), generated ? "generated" : ""}, {mc2::gate::name<"MC2_EQUIPMENT_DEFINITION_SOURCE">(), generated ? "generated" : ""}})
        if (!env(key)) setEnv(key, value);
    // Apply packs in VFS precedence order; only original shell overrides survive.
    std::vector<std::string> activePacks;
    const auto deps = activeModDeps();
    for (std::size_t first = 0; first < deps.size();) {
        const auto end = deps.find_first_of(",;", first);
        const auto id = deps.substr(first, end - first);
        if (std::find(activePacks.begin(), activePacks.end(), id) == activePacks.end()) activePacks.push_back(id);
        if (end == std::string::npos) break;
        first = end + 1;
    }
    activePacks.push_back(activeModId());
    for (const auto& id : activePacks) {
        if (id.empty() || (id != activePacks.back() && !contains(deps, id))) continue;
        const auto json = readJson(fs::path("mods") / id / "mod.json");
        if (!json.contains("env") || !json["env"].is_object()) continue;
        for (const auto& [key, value] : json["env"].items()) {
            bool shellOverride = env(key).has_value();
            if (const auto inherited = inheritedEnv.find(key); inherited != inheritedEnv.end()) {
                const auto& [name, saved] = *inherited;
                shellOverride = saved.has_value();
            }
            if (key.starts_with("MC2_") && value.is_string() && !shellOverride) setEnv(key, value.get<std::string>());
        }
    }
    // The one-shot start a relaunch asked for: "<kind>:<value>".
    const auto colon = start.find(':');
    const auto kind = start.substr(0, colon), value = colon == std::string::npos ? std::string() : start.substr(colon + 1);
    if (kind == "campaign") pendingStart = value;
    else if (kind == "launch") pendingLaunch = value;
    else if (kind == "load") pendingLoad = value;
    mc2::gate::invalidateAll();
}

void requestCampaignStart(std::string fit) { pendingStart = std::move(fit); }
std::string takeCampaignStart() { return std::exchange(pendingStart, {}); }
std::string takeCampaignLaunch() { return std::exchange(pendingLaunch, {}); }
std::string takeSaveLoad() { return std::exchange(pendingLoad, {}); }

std::string activeModId() { return env(mc2::gate::name<"MC2_ACTIVE_MOD">()).value_or(""); }
std::string activeModDeps() { return env(mc2::gate::name<"MC2_MOD_DEPS">()).value_or(""); }

std::vector<CampaignMenuEntry> otherModCampaigns() {
    // Rescanned on every menu open (cheap: a few small FITs); import sources stay hidden while the importer reports them.
    std::vector<CampaignMenuEntry> result;
    for (auto& entry : modCampaignEntries(scanModCampaigns("mods"), activeModId(), importSourceHidden))
        result.push_back({std::move(entry.key), std::move(entry.text)});
    return result;
}

std::vector<CampaignMenuEntry> packMissions() {
    std::vector<CampaignMenuEntry> result;
    for (auto& entry : modMissionEntries(scanModCampaigns("mods"), importSourceHidden))
        result.push_back({std::move(entry.key), std::move(entry.text)});
    return result;
}

// Record the content choice in options.cfg and relaunch; the child mounts it before the menu and runs the one-shot start.
static bool commitRelaunch(std::string_view mod, std::string_view deps, std::string_view startKind, std::string_view startValue) {
    if (!mc2::gate::get<"MC2_LAUNCHER_ENV_JSON">()) return false; // the child would never read the choice and would relaunch again
    if (!saveContentSettings || !saveContentSettings({{kActiveModKey, std::string(mod)}, {kModDepsKey, std::string(deps)},
                                                      {kStartKey, std::string(startKind) + ":" + std::string(startValue)}})) return false;
    // The saved choice supersedes a startup mod override.
    inheritedEnv[mc2::gate::name<"MC2_ACTIVE_MOD">()] = std::nullopt;
    inheritedEnv[mc2::gate::name<"MC2_MOD_DEPS">()] = std::nullopt;
    restart = true;
    if (mc2_diag::tagRequested("CAMPAIGN_PICKER")) std::printf("[CAMPAIGN_PICKER] relaunch mod=%s deps=%s %s=%s\n", std::string(mod).c_str(), std::string(deps).c_str(),
                std::string(startKind).c_str(), std::string(startValue).c_str());
    gos_TerminateApplication();
    return true;
}

bool relaunchForCampaign(std::string_view key) {
    std::string mod, fit;
    if (!splitCampaignKey(key, mod, fit)) return false;
    scan();
    campaign = mod;
    autoBase();
    return commitRelaunch(mod, dependencies(), "campaign", fit);
}

std::string activeBase() {
    scan();
    return base;
}

bool prepareCampaignRules(mc2::rules::GameRules& rules, std::string_view fit) {
    auto deps = mc2::mods::dependencies(activeModDeps(), rules.mods, mc2::mods::catalogue("mods"));
    // A campaign's own MC2X/MCO base is not a stock-campaign pick: keep it mounted.
    if (!activeModId().empty())
        for (const auto* base : {"mc2x-compat", "mco-compat"})
            if (mc2::mods::selected(activeModDeps(), base) && !mc2::mods::selected(deps, base)) deps += (deps.empty() ? "" : ",") + std::string(base);
    if (deps == activeModDeps()) return true;
    // Without the saved content (harness runs) the child cannot mount other layers and would relaunch forever: start on the mounted
    // ones, with no pack selection so the campaign's saves name the layers it really runs under.
    if (!mc2::gate::get<"MC2_LAUNCHER_ENV_JSON">()) { rules.mods.clear(); return true; }
    commitRelaunch(activeModId(), deps, "launch", fit);
    return false; // also refuse starting with stale layers when saving/relaunching failed
}

bool relaunchForSave(bool recorded, std::string_view savedMod, std::string_view savedDeps, std::string_view saveFile) {
    if (!saveNeedsRelaunch(recorded, savedMod, savedDeps, activeModId(), activeModDeps())) return false;
    return commitRelaunch(savedMod, savedDeps, "load", saveFile);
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
        ImGui::GetPlatformIO().Platform_OpenInShellFn = [](ImGuiContext*, auto url) { return SDL_OpenURL(url) == 0; };
        ImGui::TextLinkOpenURL("Wolfman", "https://mc2x.net/");
        ImGui::SameLine(); ImGui::TextUnformatted("and Magic,");
        ImGui::TextUnformatted("supported by many, many others.");
        ImGui::Spacing();
        ImGui::TextUnformatted("A special thank-you to alariq for the OpenGL/Linux port that this project builds on.");
        ImGui::TextLinkOpenURL("alariq's OpenGL/Linux port", "https://github.com/alariq/mc2");
        ImGui::GetPlatformIO().Platform_OpenInShellFn = openURL;
        ImGui::Spacing();
        ImGui::SeparatorText("Credits");
        {
            // Owner 11-15: one collapsible header per credits source, collapsed by default.
            static const mc2::ui_chrome::CreditsDoc credits = [] {
                std::ifstream stream("CREDITS.txt", std::ios::binary);
                return mc2::ui_chrome::parseCredits(stream ? std::string(std::istreambuf_iterator<char>(stream), {})
                                                           : std::string("CREDITS.txt is missing from this installation."));
            }();
            ImGui::TextUnformatted(credits.preamble.c_str());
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
    if (!importStarted) startImport();
    if (const auto result = importJob.launchResult(); result && *result)
        std::printf("Campaign importer did not start (code %d); Python 3.12 or newer is required\n", *result);
    static Uint32 nextImportRead = 0;
    if (importJob.valid() && SDL_GetTicks() >= nextImportRead) {
        nextImportRead = SDL_GetTicks() + 250;
        importStatus = readJson("mods/.campaign-auto.json");
        if (const auto result = importJob.poll()) {
            if (*result) std::printf("Automatic campaign import failed (code %d); see campaign-auto.log\n", *result);
            importStatus = readJson("mods/.campaign-auto.json");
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
        const char* label = std::string_view(option.key) == "RemasteredBuildings" ? "Remastered buildings (off: Classic)" : std::string_view(option.key) == "MechLabLocations" ? "Mech lab: Locations view (off: Classic grid)" : option.key;
        if (option.kind == mc2::options::Kind::Bool) changed |= ImGui::Checkbox(label, &(draft.*option.b));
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
    if (packs.empty()) scan();
    const auto savedDeps = mc2::options::cfg::get(savedCfg, kModDepsKey) ? cfgValue(savedCfg, kModDepsKey) : activeModDeps();
    std::string pack;
    for (const auto& p : packs) if (p.group == "texture-quality" && contains(savedDeps, p.id)) pack = p.id;
    if (ImGui::BeginCombo("Texture pack", pack.empty() ? "None" : pack.c_str())) {
        std::optional<std::string> picked;
        if (ImGui::Selectable("None", pack.empty())) picked = std::string();
        for (const auto& p : packs) if (p.group == "texture-quality" && ImGui::Selectable(p.id.c_str(), p.id == pack)) picked = p.id;
        ImGui::EndCombo();
        if (picked && *picked != pack) {
            std::string deps;
            for (const auto& id : mc2::mods::split(savedDeps)) {
                const bool texturePack = std::any_of(packs.begin(), packs.end(), [&](const Pack& p) { return p.id == id && p.group == "texture-quality"; });
                if (!texturePack) { if (!deps.empty()) deps += ','; deps += id; }
            }
            if (!picked->empty()) { if (!deps.empty()) deps += ','; deps += *picked; }
            const auto mod = mc2::options::cfg::get(savedCfg, kActiveModKey) ? cfgValue(savedCfg, kActiveModKey) : activeModId();
            if (saveContentSettings && saveContentSettings({{kActiveModKey, mod}, {kModDepsKey, deps}})) seen.reset();
            else error = "Could not save options.cfg.";
        }
    }
    bool generated = cfgValue(savedCfg, kGeneratedKey) == "1";
    if (ImGui::Checkbox("Generated unit/equipment definitions", &generated)) {
        if (saveContentSettings && saveContentSettings({{kGeneratedKey, generated ? "1" : "0"}})) seen.reset();
        else error = "Could not save options.cfg.";
    }
    if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
}

int restartIfRequested(int argc, char** argv) {
    if (!restart) return 0;
    // A child must reload saved choices, not mistake our injected values for shell overrides.
    const auto original = std::move(inheritedEnv);
    for (const auto& [key, value] : original) setEnv(key, value.value_or(""));
#ifdef _WIN32
    STARTUPINFOA si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::string command = GetCommandLineA();
    // A player's relaunch keeps the parent's priority (NORMAL); a harness parent started below normal stays below normal.
    const DWORD priority = relaunchPriorityClass(GetPriorityClass(GetCurrentProcess()), NORMAL_PRIORITY_CLASS);
    // A harness reading this process's stdout/stderr pipe keeps reading the child: pass the standard handles on (a player's launch has none).
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE), err = GetStdHandle(STD_ERROR_HANDLE);
    const bool pipes = out && out != INVALID_HANDLE_VALUE && GetFileType(out) == FILE_TYPE_PIPE;
    if (pipes) {
        SetHandleInformation(out, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        if (err && err != INVALID_HANDLE_VALUE) SetHandleInformation(err, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        si.dwFlags |= STARTF_USESTDHANDLES;
        si.hStdOutput = out;
        si.hStdError = err && err != INVALID_HANDLE_VALUE ? err : out;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    }
    input::scriptCheckpointForRelaunch();   // a scripted child continues the input script where this process stopped
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, pipes ? TRUE : FALSE, priority, nullptr, nullptr, &si, &pi)) return 1;
    if (mc2_diag::tagRequested("CAMPAIGN_PICKER")) std::printf("[CAMPAIGN_PICKER] relaunch child pid=%lu priority_class=0x%lx\n", static_cast<unsigned long>(pi.dwProcessId), static_cast<unsigned long>(priority));
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
#else
    (void)argc;
    execv("/proc/self/exe", argv);
    return 1;
#endif
    return 0;
}
}

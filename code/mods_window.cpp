#include "mods_window.h"
#include "menu_window.h"
#include "imgui.h"
#include "gameos.hpp"
#include "Platform/Process.hpp"
#include "Platform/Dialog.hpp"
#include "net/user_paths.h"
#include "../GuiRuntime/ModsModel.h"
#include "../GuiRuntime/ImportModel.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace mc2::modsmenu {
namespace {
bool windowOpen = false;
std::vector<PlayerFrontEnd::modsmodel::PackRow> rows;
PlayerFrontEnd::modsmodel::Saved saved;
bool loaded = false;
std::string error;

#ifdef _WIN32
// "Import from another game": each row finds the old game, then runs one hidden import_game.py command. The children are
// managed (job object, kill on close), so quitting the game ends a running import; the importer renames its work folder
// only at the end. A work folder left by a killed run is hidden from the pack list (reload) and not swept at open: it may belong to a run by hand. Our own Cancel sweeps its marked folder.
namespace importpage {
namespace im = PlayerFrontEnd::importmodel;
struct Row {
    std::string folder, last;
    int percent = 0;
    mc2::platform::ChildProcess child, finder;
    bool running = false, finding = false, asked = false, cleaning = false;
    double nextRead = 0, cleanUntil = 0, startedAt = 0;
    // The quick check of the chosen folder (import_game.py --check): IMPORT waits for its DONE line.
    mc2::platform::ChildProcess checker;
    bool checking = false, checkOk = false;
    int paint = 0;   // MechWarrior 5 row: 0 = camouflage (default), 1 = the chassis' own colours
    std::string checkedFolder, checkLine;
};
std::vector<Row> state;   // sized when the page is first drawn, from the kit's game table
bool tableLoaded = false;
std::mutex pickMutex;
std::string pickedFolder;
int pickedFor = -1;

// Only the last 4 KB: the importer's newest line is all the page shows.
std::string readTail(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto size = static_cast<std::streamoff>(in.tellg());
    const auto take = std::min<std::streamoff>(size, 4096);
    std::string text(static_cast<size_t>(take), '\0');
    in.seekg(size - take);
    in.read(text.data(), take);
    text.resize(static_cast<size_t>(in.gcount()));
    return text;
}
std::string logOf(const std::string& key, const char* what) { return mc2::net::userFile((std::string("import_") + what + "_" + key + ".log").c_str()); }
std::string gameFolder() {
    std::error_code ec;
    return std::filesystem::absolute(".", ec).lexically_normal().string();
}
// The importer writes into mods/; say at once when that folder cannot be written (Program Files).
bool gameFolderWritable() {
    std::error_code ec;
    std::filesystem::create_directories("mods", ec);
    const auto probe = std::filesystem::path("mods") / ".import_write_probe";
    { std::ofstream out(probe, std::ios::binary); if (!out) return false; }
    std::filesystem::remove(probe, ec);
    return true;
}

void start(size_t i, bool find) {
    auto& r = state[i];
    const auto& g = im::games()[i];
    if (!gameFolderWritable()) { r.last = "The game folder cannot be written, so nothing can be imported. Move the game out of Program Files or run it as administrator."; return; }
    const auto log = logOf(g.key, find ? "find" : "run");
    auto& child = find ? r.finder : r.child;
    auto python = mc2::platform::PythonWords({}, mc2::platform::PythonCommand());
    python.insert(python.end(), {"-u", "-X", "utf8"});   // -u: each progress line reaches the log at once; utf8: folder names are not the ANSI page
    child = mc2::platform::SpawnBackground(im::command(python, "modkit/tools/import_game.py", g.key, r.folder, gameFolder(), find, r.paint == 1 ? "mw5" : ""), log.c_str(), true, true);
    if (child.process) { (find ? r.finding : r.running) = true; r.nextRead = 0; if (!find) r.startedAt = ImGui::GetTime(); }
    else if (!find) r.last = "Could not start the importer. An import may already be running in another game window; if not, run it by hand: see modkit\\tools\\README-CONVERT.md";
}
// Quick check of the chosen folder, in the background; a newer choice replaces the one still running.
void startCheck(size_t i) {
    auto& r = state[i];
    if (r.checking) mc2::platform::CancelProcess(r.checker);
    r.checkedFolder = r.folder;
    r.checkOk = r.checking = false;
    r.checkLine.clear();
    auto python = mc2::platform::PythonWords({}, mc2::platform::PythonCommand());
    python.insert(python.end(), {"-u", "-X", "utf8"});
    auto args = im::command(python, "modkit/tools/import_game.py", im::games()[i].key, r.folder, gameFolder(), false);
    args.emplace_back("--check");
    r.checker = mc2::platform::SpawnBackground(args, logOf(im::games()[i].key, "check").c_str(), true, true);
    if (r.checker.process) r.checking = true;
    else r.checkLine = "The folder could not be checked.";
}
void poll(size_t i) {
    auto& r = state[i];
    const auto& g = im::games()[i];
    if (r.finding) if (auto code = mc2::platform::PollProcess(r.finder, 0)) {
        r.finding = false;
        const auto found = im::lastLine(readTail(logOf(g.key, "find")));   // one folder per line
        if (*code == 0 && r.folder.empty() && !found.empty()) r.folder = found;
    }
    if (r.checking) if (auto code = mc2::platform::PollProcess(r.checker, 0)) {
        r.checking = false;
        const auto line = im::parseLine(im::lastLine(readTail(logOf(g.key, "check"))));
        r.checkOk = *code == 0 && line.done;
        r.checkLine = !line.text.empty() ? line.text : r.checkOk ? "The folders are right." : "These folders do not fit.";
    }
    if (!r.running) return;
    const auto exited = mc2::platform::PollProcess(r.child, 0);
    const double now = ImGui::GetTime();
    if (exited || now >= r.nextRead) {   // at most four reads a second
        r.nextRead = now + 0.25;
        const auto line = im::parseLine(im::lastLine(readTail(logOf(g.key, "run"))));
        if (line.percent >= 0) r.percent = line.percent;
        if (!line.text.empty()) r.last = line.text;
        if (line.error) r.last = "Import failed: " + line.text;
    }
    if (exited) {
        r.running = false;
        if (*exited != 0 && r.last.rfind("Import failed", 0) != 0) r.last = "Import failed: " + r.last;
        else if (*exited == 0) r.last = im::finishText(g, static_cast<int>((now - r.startedAt) / 60), r.last);
        loaded = false;   // the new mods show in the list above
    }
}
void cancel(size_t i) {
    auto& r = state[i];
    const auto& game = im::games()[i].key;
    if (im::games()[i].brings == "campaign") {   // Cancel and the replacing step race for this folder; only its creator goes on
        namespace fs = std::filesystem;
        std::error_code ec;
        const auto work = fs::path("mods") / ("_converting_" + game);
        if (fs::symlink_status(work, ec).type() != fs::file_type::directory ||
            !fs::is_regular_file(fs::symlink_status(work / "made-by-convert_game.txt", ec)) ||
            !fs::create_directory(work / ".finish", ec)) {
            r.last = "Cannot cancel at this stage. Please wait.";
            return;
        }
    }
    mc2::platform::CancelProcess(r.child);   // the job object ends the whole tree, but not at once
    r.running = false;
    r.cleaning = true;
    r.cleanUntil = ImGui::GetTime() + 15;
    r.last = "Cancelling...";
    loaded = false;
}
// Retries the guarded sweep every frame for 15 s after Cancel; the message names what is true.
void pollClean(size_t i) {
    auto& r = state[i];
    if (!r.cleaning) return;
    const auto result = im::sweepWork("mods", im::games()[i].key);
    // the killed import never reached its own cleanup: remove its mc2-import-mechs-* folder, only directly inside the temp folder and never a link;
    // a handle of the dying child can make this fail, so it is retried with the sweep until cleanUntil
    std::string tempLeft;
    {
        std::ifstream in(logOf(im::games()[i].key, "run"));
        for (std::string l; std::getline(in, l);) {
            const auto at = l.find("Work/logs: ");
            if (at == std::string::npos) continue;
            if (!l.empty() && l.back() == '\r') l.pop_back();
            std::error_code ec;
            const auto w = std::filesystem::u8path(l.substr(at + 11));
            const auto tmp = std::filesystem::temp_directory_path(ec);
            if (w.filename().string().rfind("mc2-import-mechs-", 0) != 0) continue;
            // only a confirmed "not there" counts as removed: a failed lookup keeps the path and is retried until cleanUntil
            const auto gone = [&w] { std::error_code e; return std::filesystem::symlink_status(w, e).type() == std::filesystem::file_type::not_found; };
            if (ec) { tempLeft = w.string(); continue; }
            const bool inTemp = std::filesystem::equivalent(w.parent_path(), tmp, ec);
            if (ec) { tempLeft = w.string(); continue; }
            if (!inTemp || gone()) continue;
            const auto status = std::filesystem::symlink_status(w, ec);
            if (std::filesystem::is_symlink(status)) continue;   // never a link
            if (ec || !std::filesystem::is_directory(status)) { tempLeft = w.string(); continue; }
            std::filesystem::remove_all(w, ec);
            if (!gone()) tempLeft = w.string();
        }
    }
    if ((result == im::Sweep::Busy || !tempLeft.empty()) && ImGui::GetTime() <= r.cleanUntil) return;
    r.cleaning = false;
    loaded = false;
    if (!tempLeft.empty()) r.last = "Cancelled, but " + tempLeft + " is still there. Delete that folder by hand.";
    else if (result == im::Sweep::Gone) r.last = "Cancelled. The unfinished work was removed.";
    else if (result == im::Sweep::NotOurs) r.last = "Cancelled.";
    else r.last = std::string("Cancelled, but mods\\_converting_") + im::games()[i].key + " is still there. Delete that folder by hand.";
}
void draw(float uiScale) {
    if (!tableLoaded) {
        im::loadGames(std::filesystem::path(gameFolder()) / "modkit" / "tools" / "games.json");
        state = std::vector<Row>(im::games().size());
        tableLoaded = true;
    }
    const bool imported = std::any_of(rows.begin(), rows.end(), [](const auto& row) {
        return std::any_of(im::games().begin(), im::games().end(), [&](const im::Game& g) { return (std::string(",") + g.mods + ",").find("," + row.id + ",") != std::string::npos; });
    });
    if (!ImGui::CollapsingHeader("Import from another game", imported ? 0 : ImGuiTreeNodeFlags_DefaultOpen)) return;   // open while nothing was imported yet
    if (im::damaged()) {
        ImGui::TextDisabled("The import kit is damaged. Install the update again.");
        return;
    }
    ImGui::TextWrapped("Use your own copy of an older game; it is only read. Needs 10 GB free (MechWarrior 4: 12 GB) and takes 20 to 60 minutes for campaigns; all MechWarrior 5 mechs take one to several hours, and a new import does not redo finished mechs. MechWarrior 5 needs KTX-Software 4.4+, the .NET 8 SDK and UE Viewer installed first. MechCommander 1 also needs the campaigns download and, once, the internet. Keep the game open; do not start a mission.");
    bool dialogOpen;   // one folder dialog at a time: its answer must reach the row that asked
    {
        std::lock_guard<std::mutex> lock(pickMutex);
        if (pickedFor >= 0 && !pickedFolder.empty()) { im::chooseFolder(state[pickedFor].folder, state[pickedFor].checkedFolder, pickedFolder); pickedFolder.clear(); pickedFor = -1; }
        dialogOpen = pickedFor >= 0;
    }
    const bool anyRunning = std::any_of(state.begin(), state.end(), [](const Row& r) { return r.running || r.cleaning; });
    for (size_t i = 0; i < im::games().size(); ++i) {
        auto& r = state[i];
        const auto& g = im::games()[i];
        if (!g.shown) continue;
        if (!r.asked) { r.asked = true; start(i, true); }   // look in the usual places once, in the background
        pollClean(i);
        poll(i);
        if (!r.running && !r.cleaning && !r.finding && im::checkDue(r.folder, r.checkedFolder)) startCheck(i);
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("%s", g.title.c_str());
        ImGui::Indent();
        if (r.folder.empty()) ImGui::TextUnformatted(r.finding ? "Looking for it..." : "Not found. Choose its folder:");
        else ImGui::TextWrapped("%s", r.folder.c_str());
        if (!r.running) {
            ImGui::BeginDisabled(anyRunning || dialogOpen);
            if (mcui::menuButton("Folder...")) {
                { std::lock_guard<std::mutex> lock(pickMutex); pickedFor = static_cast<int>(i); }
                mc2::platform::PickFolder(r.folder.empty() ? nullptr : r.folder.c_str(), [](const char* p) {
                    std::lock_guard<std::mutex> lock(pickMutex);
                    if (p && *p) pickedFolder = p; else pickedFor = -1;
                });
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(r.folder.empty() || r.finding || r.checking || !r.checkOk || r.checkedFolder != r.folder);
            if (mcui::menuButton("IMPORT")) { r.percent = 0; r.last.clear(); start(i, false); }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            if (g.key == "mw5") {
                ImGui::RadioButton("Camo", &r.paint, 0);
                ImGui::SameLine();
                ImGui::RadioButton("MW5 colours", &r.paint, 1);
            }
            if (r.checking) ImGui::TextUnformatted("Checking the folders...");
            else if (!r.checkLine.empty()) ImGui::TextWrapped("%s", r.checkLine.c_str());
        } else {
            const std::string clock = "running " + std::to_string(static_cast<int>((ImGui::GetTime() - r.startedAt) / 60)) + " min";
            const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Cancel").x - ImGui::CalcTextSize(clock.c_str()).x -
                4 * ImGui::GetStyle().FramePadding.x - 2 * ImGui::GetStyle().ItemSpacing.x;
            ImGui::ProgressBar(r.percent / 100.0f, ImVec2(std::clamp(room, 1.f, 260 * uiScale), 0));
            ImGui::SameLine();
            ImGui::TextUnformatted(clock.c_str());
            ImGui::SameLine();
            if (mcui::menuButton("Cancel")) cancel(i);
        }
        if (!r.last.empty()) ImGui::TextWrapped("%s", r.last.c_str());
        ImGui::Unindent();
        ImGui::PopID();
    }
}
// Under a row the import wrote: add-ons can be switched on here; a campaign is chosen in New Campaign.
void drawRowSwitch(const PlayerFrontEnd::modsmodel::PackRow& row) {
    namespace im2 = PlayerFrontEnd::importmodel;
    const bool ours = std::any_of(im2::games().begin(), im2::games().end(), [&](const im2::Game& g) {
        const std::string mods = std::string(",") + g.mods + ",";
        return mods.find("," + row.id + ",") != std::string::npos;
    });
    if (!ours) return;
    if (row.kind == "campaign") { ImGui::TextUnformatted("Choose it in New Campaign"); return; }
    bool on = row.enabled;
    if (ImGui::Checkbox(("Switch on at the next start##imp_" + row.id).c_str(), &on)) {
        if (PlayerFrontEnd::saveContentSettings &&
            PlayerFrontEnd::saveContentSettings({{"ActiveMod", saved.activeMod}, {"ModDeps", im2::depsToggled(saved.deps, row.id, on)}})) { error.clear(); loaded = false; }
        else error = "Could not save options.cfg.";
    }
}
}
#endif

void reload() {
    saved = PlayerFrontEnd::modsmodel::readSaved(mc2::options::cfg::readTextFile(mc2::net::userFile("options.cfg").c_str()),
        PlayerFrontEnd::activeModId(), PlayerFrontEnd::activeModDeps());
    rows = PlayerFrontEnd::modsmodel::listPacks("mods", saved.deps);
    rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto& row) { return row.id.rfind("_converting_", 0) == 0; }), rows.end());   // an import's work folder is no pack
    loaded = true;
}
}

void openWindow() { windowOpen = true; loaded = false; }
bool isOpen() { return windowOpen; }
void closeWindow() { windowOpen = loaded = false; }

void drawWindow() {
    if (!ImGui::GetCurrentContext()) return;
    using namespace PlayerFrontEnd;
    if (const auto& n = importNotice(); !windowOpen && !n.text.empty()) {
        mcui::MenuWindow notice("Campaigns not converted", 420);
        ImGui::TextWrapped("%s", n.text.c_str());
        if (n.python) {
            if (ImGui::TextLink("Get Python (python.org)")) mc2::platform::OpenUrl("https://www.python.org/downloads/");
            ImGui::TextWrapped("%s", importInstallHelp(mc2::platform::PythonCommand().front()));
        }
        const bool again = mcui::menuButton("Try again");
        ImGui::SameLine();
        const bool close = mcui::menuButton("Close");
        if (again) retryImport(); else if (close) dismissImportNotice();   // after the last use of n
    }
    if (!windowOpen) return;
    if (gos_GetKeyStatus(KEY_ESCAPE) == KEY_RELEASED) { windowOpen = false; return; }
    if (!loaded) reload();
    const auto* viewport = ImGui::GetMainViewport();
    const float layoutScale = std::max(1.f, viewport->WorkSize.y / 1080.f);
    mcui::MenuWindow window("Mods");
    ImGui::SameLine();
    if (mcui::menuButton("Close")) windowOpen = false;
    ImGui::Separator();
    ImGui::TextWrapped("Choices apply the next time the game starts.");
#ifdef _WIN32
    importpage::draw(layoutScale);
#else
    if (ImGui::CollapsingHeader("Import from another game"))
        ImGui::TextWrapped("Importing your own MechCommander 1, MechWarrior 4 or BattleTech mechs works on Windows only for now (the importer looks for mc2.exe).");
#endif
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
        if (!row.note.empty()) ImGui::TextWrapped("%s", row.note.c_str());
#ifdef _WIN32
        importpage::drawRowSwitch(row);
#endif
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
    if (mcui::menuButton("Open mods folder")) {
        std::error_code ec;
        const auto folder = std::filesystem::absolute("mods", ec);
        if (!ec) mc2::platform::OpenFolder(folder.wstring().c_str());
    }
    if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
}
}

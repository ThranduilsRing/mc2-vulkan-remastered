#include "mods_window.h"
#include "imgui.h"
#include "gameos.hpp"
#include "Platform/Process.hpp"
#include "Platform/Dialog.hpp"
#include "net/user_paths.h"
#include "../GuiRuntime/ModsModel.h"
#include "../GuiRuntime/ImportModel.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "coop_page.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace mc2::modsmenu {
namespace {
bool windowOpen = false, windowDrawn = false, windowFocus = false;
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
    double nextRead = 0, cleanUntil = 0;
};
std::vector<Row> state(im::games().size());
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
std::string logOf(const char* key, const char* what) { return mc2::net::userFile((std::string("import_") + what + "_" + key + ".log").c_str()); }
std::vector<std::string> pythonWords() {
    std::error_code ec;
    if (std::filesystem::is_regular_file("modkit/python/python.exe", ec)) return {"modkit/python/python.exe"};
    return mc2::platform::PythonCommand();
}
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
    if (!find && !gameFolderWritable()) { r.last = "The game folder cannot be written, so nothing can be imported. Move the game out of Program Files or run it as administrator."; return; }
    const auto log = logOf(g.key, find ? "find" : "run");
    auto& child = find ? r.finder : r.child;
    auto python = pythonWords();
    python.insert(python.end(), {"-u", "-X", "utf8"});   // -u: each progress line reaches the log at once; utf8: folder names are not the ANSI page
    child = mc2::platform::SpawnBackground(im::command(python, "modkit/tools/import_game.py", g.key, r.folder, gameFolder(), find), log.c_str(), true, true);
    if (child.process) { (find ? r.finding : r.running) = true; r.nextRead = 0; }
    else if (!find) r.last = "Could not start the importer. Run it by hand: see modkit\\tools\\README-CONVERT.md";
}
void poll(size_t i) {
    auto& r = state[i];
    const auto& g = im::games()[i];
    if (r.finding) if (auto code = mc2::platform::PollProcess(r.finder, 0)) {
        r.finding = false;
        const auto found = im::lastLine(readTail(logOf(g.key, "find")));   // one folder per line
        if (*code == 0 && r.folder.empty() && !found.empty()) r.folder = found;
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
        loaded = false;   // the new mods show in the list above
    }
}
void cancel(size_t i) {
    auto& r = state[i];
    const std::string game = im::games()[i].key;
    if (game == "mc1" || game == "mw4") {   // Cancel and the replacing step race for this folder; only its creator goes on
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
    if (result == im::Sweep::Busy && ImGui::GetTime() <= r.cleanUntil) return;
    r.cleaning = false;
    loaded = false;
    if (result == im::Sweep::Gone) r.last = "Cancelled. The unfinished work was removed.";
    else if (result == im::Sweep::NotOurs) r.last = "Cancelled.";
    else r.last = std::string("Cancelled, but mods\\_converting_") + im::games()[i].key + " is still there. Delete that folder by hand.";
}
void draw(float uiScale) {
    if (!ImGui::CollapsingHeader("Import from another game")) return;
    ImGui::TextWrapped("Use your own copy of an older game. It is only read; the new mods are for you alone and take 10 to 60 minutes. Do not start a mission meanwhile.");
    bool dialogOpen;   // one folder dialog at a time: its answer must reach the row that asked
    {
        std::lock_guard<std::mutex> lock(pickMutex);
        if (pickedFor >= 0 && !pickedFolder.empty()) { state[pickedFor].folder = pickedFolder; pickedFolder.clear(); pickedFor = -1; }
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
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("%s", g.title);
        ImGui::Indent();
        if (r.folder.empty()) ImGui::TextUnformatted(r.finding ? "Looking for it..." : "Not found. Choose its folder:");
        else ImGui::TextWrapped("%s", r.folder.c_str());
        if (!r.running) {
            ImGui::BeginDisabled(anyRunning || dialogOpen);
            if (ImGui::Button("Folder...")) {
                { std::lock_guard<std::mutex> lock(pickMutex); pickedFor = static_cast<int>(i); }
                mc2::platform::PickFolder(r.folder.empty() ? nullptr : r.folder.c_str(), [](const char* p) {
                    std::lock_guard<std::mutex> lock(pickMutex);
                    if (p && *p) pickedFolder = p; else pickedFor = -1;
                });
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(r.folder.empty() || r.finding);
            if (ImGui::Button("IMPORT")) { r.percent = 0; r.last.clear(); start(i, false); }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
        } else {
            ImGui::ProgressBar(r.percent / 100.0f, ImVec2(260 * uiScale, 0));
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) cancel(i);
        }
        if (!r.last.empty()) ImGui::TextWrapped("%s", r.last.c_str());
        ImGui::Unindent();
        ImGui::PopID();
    }
}
// The state at the right of a pack's line. A pack the import wrote can be switched on here (a click on its state); a campaign is chosen in New Campaign.
void drawRowState(const PlayerFrontEnd::modsmodel::PackRow& row, const char* state, float right) {
    namespace im2 = PlayerFrontEnd::importmodel;
    const bool ours = std::any_of(im2::games().begin(), im2::games().end(), [&](const im2::Game& g) {
        const std::string mods = std::string(",") + g.mods + ",";
        return mods.find("," + row.id + ",") != std::string::npos;
    });
    if (ours && row.kind == "campaign") state = "choose it in New Campaign";
    ImGui::SameLine(right - ImGui::CalcTextSize(state).x);
    if (!ours || row.kind == "campaign") { ImGui::TextUnformatted(state); return; }
    if (ImGui::TextLink((std::string(state) + "##imp_" + row.id).c_str())) {
        if (PlayerFrontEnd::saveContentSettings &&
            PlayerFrontEnd::saveContentSettings({{"ActiveMod", saved.activeMod}, {"ModDeps", im2::depsToggled(saved.deps, row.id, !row.enabled)}})) { error.clear(); loaded = false; }
        else error = "Could not save options.cfg.";
    }
}
}
#endif

// The pack list is read by players: a plain name for our own packs, the pack's own title for every other.
std::string plainName(const std::string& title) {
    static const std::pair<const char*, const char*> ours[] = {
        {"Core Unlocks - dormant stock gear, clean enable wire", "Core Unlocks"},
        {"Remade stock vehicles r3b", "Remade stock vehicles"},
        {"Approved building remakes", "Building remakes"}};
    for (const auto& [from, to] : ours) if (title == from) return to;
    return title;
}

void reload() {
    saved = PlayerFrontEnd::modsmodel::readSaved(mc2::options::cfg::readTextFile(mc2::net::userFile("options.cfg").c_str()),
        PlayerFrontEnd::sessionLayers().mod, PlayerFrontEnd::sessionLayers().deps);   // a cfg without the keys: what the session started with, not the layers a campaign mounted since
    rows = PlayerFrontEnd::modsmodel::listPacks("mods", saved.deps);
    rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto& row) { return row.id.rfind("_converting_", 0) == 0; }), rows.end());   // an import's work folder is no pack
    loaded = true;
}
}

bool suppressMenuUpdate() {
    if (!windowOpen) return false;
    if (!windowDrawn) { windowOpen = windowFocus = false; return false; }   // a window that stopped being drawn can never soft-lock the menu
    windowDrawn = false;
    return true;   // the open window owns every key and click, also when the mouse is outside it
}
bool isOpen() { return windowOpen; }
void openWindow() { windowOpen = true; windowFocus = true; loaded = false; }
void closeWindow() { windowOpen = windowDrawn = windowFocus = loaded = false; }

void drawWindow() {
    if (!ImGui::GetCurrentContext()) return;
    using namespace PlayerFrontEnd;
    const auto* viewport = ImGui::GetMainViewport();
    const ImVec4 amber(1.f, 0.54f, 0.f, 1.f), amberDim(1.f, 0.54f, 0.f, 0.45f);
    const ImVec4 field(0.055f, 0.08f, 0.13f, 1.f), hoverBrown(0.3f, 0.17f, 0.f, 1.f), pressBrown(0.5f, 0.28f, 0.f, 1.f);
    // The colours of the other new pages (Multiplayer, Options); the amber ImGui focus frame is 2 px and above 3:1 on every button.
    const auto pushLook = [&] {
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.f, 0.f, 0.f, 1.f));
        ImGui::PushStyleColor(ImGuiCol_Text, amber);
        ImGui::PushStyleColor(ImGuiCol_TextDisabled, amberDim);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, field);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.1f, 0.14f, 0.22f, 1.f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.12f, 0.17f, 0.26f, 1.f));
        ImGui::PushStyleColor(ImGuiCol_Border, amberDim);
        ImGui::PushStyleColor(ImGuiCol_Button, field);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hoverBrown);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, pressBrown);
        ImGui::PushStyleColor(ImGuiCol_Header, hoverBrown);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.45f, 0.25f, 0.f, 1.f));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, pressBrown);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.03f, 0.04f, 0.07f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_CheckMark, amber);
        ImGui::PushStyleColor(ImGuiCol_Separator, amberDim);
        ImGui::PushStyleColor(ImGuiCol_TitleBg, field);
        ImGui::PushStyleColor(ImGuiCol_TitleBgActive, hoverBrown);
        ImGui::PushStyleColor(ImGuiCol_TitleBgCollapsed, field);
        ImGui::PushStyleColor(ImGuiCol_NavCursor, amber);
    };
    const auto popLook = [] { ImGui::PopStyleColor(20); };
    if (const auto& n = importNotice(); !n.text.empty()) {
        ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 12, viewport->WorkPos.y + 100), ImGuiCond_Always, ImVec2(1, 0));
        ImGui::SetNextWindowSize(ImVec2(420, 0), ImGuiCond_Always);
        pushLook();
        ImGui::Begin("Campaigns not converted", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove |
            (windowOpen ? ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavInputs : 0));
        ImGui::TextWrapped("%s", n.text.c_str());
        if (n.python) {
            if (ImGui::TextLink("Get Python (python.org)")) mc2::platform::OpenUrl("https://www.python.org/downloads/");
            ImGui::TextWrapped("%s", importInstallHelp(mc2::platform::PythonCommand().front()));
        }
        const bool again = ImGui::Button("Try again");
        ImGui::SameLine();
        const bool close = ImGui::Button("Close");
        ImGui::End();
        popLook();
        if (again) retryImport(); else if (close) dismissImportNotice();   // after the last use of n
    }
    if (!windowOpen) return;
    {   // A list popup or field takes the Escape that ends it; that press does not also close the window.
        static bool escapeOwned = false, itemOwnsEscape = false;
        const bool escapeDown = ImGui::IsKeyDown(ImGuiKey_Escape) || gos_GetKeyStatus(KEY_ESCAPE) != KEY_FREE;
        if (!escapeDown) escapeOwned = false;
        else if (itemOwnsEscape) escapeOwned = true;
        itemOwnsEscape = ImGui::IsAnyItemActive() || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        if (escapeDown && !escapeOwned) { windowOpen = windowFocus = false; return; }
    }
    windowDrawn = true;
    if (!loaded) reload();
    const float s = std::max(0.3f, viewport->WorkSize.y / 1080.0f);
    const float width = std::min(1180 * s, viewport->WorkSize.x * 0.94f);
    const float maxHeight = std::min(820 * s, viewport->WorkSize.y * 0.94f);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    // As high as its content, up to the screen: no empty quarter, and the pack list keeps a whole number of rows.
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.f), ImVec2(width, maxHeight));
    if (windowFocus) ImGui::SetNextWindowFocus();
    mc2::coop_page::pushPageStyle(s);   // the frame, font, sizes and buttons of the Multiplayer page
    ImGui::Begin("##mods_window", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_AlwaysAutoResize);
    if (windowFocus) { ImGui::SetNavCursorVisible(true); windowFocus = false; }
    ImGui::PushFont(static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", 24)));
    ImGui::SetWindowFontScale(s);
    mc2::coop_page::drawPageFrame(s);
    ImGui::PushFont(static_cast<ImFont*>(GuiRuntime::FindUiFont("agency_bold", 48)));
    ImGui::TextUnformatted("MODS");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 2 * s));
    ImGui::TextWrapped("Choices apply the next time the game starts.");
#ifdef _WIN32
    importpage::draw(s);
#else
    if (ImGui::CollapsingHeader("Import from another game"))
        ImGui::TextWrapped("Importing your own MechCommander 1, MechWarrior 4 or BattleTech mechs works on Windows only for now (the importer looks for mc2.exe).");
#endif
    ImGui::SeparatorText("Installed packs");
    const auto nameShared = [&](const std::string& name) {
        return std::count_if(rows.begin(), rows.end(), [&](const auto& row) { return row.name == name; }) > 1;
    };
    if (rows.empty()) {
        ImGui::TextUnformatted("No packs found in the mods folder.");
    } else {   // one line per pack, the state at the right; the list is a whole number of rows high and scrolls by whole rows
        const float rowH = ImGui::GetTextLineHeightWithSpacing();
        const float spacing = ImGui::GetStyle().ItemSpacing.y;
        const float frameH = ImGui::GetFrameHeight();
        const float buttonH = 40 * s;
        const float below = (ImGui::GetTextLineHeight() + spacing) + (frameH + spacing) * 2 + (buttonH + spacing);
        const float footerH = buttonH + spacing + (!error.empty() ? 2 * rowH : 0.f);
        const float avail = maxHeight - ImGui::GetCursorPosY() - ImGui::GetStyle().WindowPadding.y - below - footerH - 2 * spacing;
        const int shownRows = mc2::modsmenu::packRowsShown(avail, rowH, static_cast<int>(rows.size()));
        if (ImGui::BeginChild("##mods_rows", ImVec2(-1, shownRows * rowH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar)) {
            if (ImGui::GetIO().MouseWheel == 0.f) ImGui::SetScrollY(std::min(ImGui::GetScrollMaxY(), std::round(ImGui::GetScrollY() / rowH) * rowH));   // snapped when the wheel rests
            const float right = ImGui::GetContentRegionAvail().x;
            const auto session = sessionLayers();   // what the game started with: the saved choice differs from it only after a change here
            for (const auto& row : rows) {
                const std::string name = nameShared(row.name) ? row.name + " [" + row.id + "]" : plainName(row.name);
                const bool problem = !row.status.empty(), pending = modsmodel::restartPending(row, saved.activeMod, saved.deps, session.mod, session.deps), on = row.enabled || row.id == saved.activeMod;
                const auto look = mc2::modsmenu::packStateLook(problem, pending, on);
                const char* state = look.word;
                const ImVec4 color(look.r, look.g, look.b, look.a);
                const float stateW = ImGui::CalcTextSize("choose it in New Campaign").x;
                const ImVec2 at = ImGui::GetCursorScreenPos();
                ImGui::PushClipRect(at, ImVec2(at.x + std::max(10.f, right - stateW - 20 * s), at.y + rowH), true);
                ImGui::TextUnformatted(name.c_str());
                ImGui::PopClipRect();
                ImGui::PushStyleColor(ImGuiCol_Text, color);
#ifdef _WIN32
                importpage::drawRowState(row, state, right);
#else
                ImGui::SameLine(right - ImGui::CalcTextSize(state).x);
                ImGui::TextUnformatted(state);
#endif
                ImGui::PopStyleColor();
                if (problem && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", row.status.c_str());
            }
        }
        ImGui::EndChild();
    }
    ImGui::SeparatorText("Next start");
    const auto pack = modsmodel::texturePackIn(rows, saved.deps);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Texture pack");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.f);
    if (ImGui::BeginCombo("##texture_pack", pack.empty() ? "None" : pack.c_str())) {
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
    if (mc2::coop_page::pageButton("OPEN MODS FOLDER", 0.f, s)) {
        std::error_code ec;
        const auto folder = std::filesystem::absolute("mods", ec);
        if (!ec) mc2::platform::OpenFolder(folder.wstring().c_str());
    }
    if (!error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.25f, 0.18f, 1.f));
        ImGui::TextWrapped("%s", error.c_str());
        ImGui::PopStyleColor();
    }
    if (mc2::coop_page::pageButton("BACK  (ESC)", 220 * s, s)) windowOpen = false;
    ImGui::PopFont();
    ImGui::End();
    mc2::coop_page::popPageStyle();
    if (!windowOpen) windowFocus = false;
}
}

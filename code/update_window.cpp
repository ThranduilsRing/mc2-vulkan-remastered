// The update box on the main menu (1559). See update_check.h.
#include "update_check.h"
#include "menu_window.h"
#include "imgui.h"
#include "gameos.hpp"
#include "Platform/Process.hpp"
#include "Platform/ContractProcess.hpp"
#include "net/user_paths.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // str<>()
#include "Gates/render_options_cfg.h"
#include "../GameOS/gameos/gos_render.h"
#include <cstring>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>

#ifndef MC2_RELEASE_VERSION
#define MC2_RELEASE_VERSION "0.0.0"
#endif

namespace mc2::update::menu {
namespace fs = std::filesystem;
namespace {
std::unique_ptr<Updater> updater;
bool asked = false, startRead = false, closing = false, started = false, pageOpened = false, hidden = false;
State lastState;   // what the helper left at the last start; word empty = nothing to say
std::atomic<bool> cleaning{false};   // a background delete of .mc2-update runs: no new download into it meanwhile
std::atomic<int> helperJob{0};       // the helper copy and start: 0 not yet, 1 running, 2 started, 3 no helper
bool quiet = false;                  // the newest version is the one put off: nothing to draw, nothing to ask
bool windowOpen = false;
std::string entryLabel;

fs::path gameFolder() {
    std::error_code ec;
    return fs::absolute(".", ec).lexically_normal();
}
std::string readText(const fs::path& path, std::size_t limit) {
    std::ifstream in(path, std::ios::binary);
    std::string text(limit, '\0');
    in.read(text.data(), static_cast<std::streamsize>(limit));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return text;
}
// LATER: quiet until a newer version than the one put off.
fs::path laterFile() { return mc2::net::userFile("update_later.txt"); }
bool putOff(const Version& v) {
    static std::optional<Version> later;   // read once: the box asks every frame
    static bool read = false;
    if (!read) {
        read = true;
        const std::string text = readText(laterFile(), 32);
        later = parseVersion(std::string_view(text).substr(0, text.find_first_of("\r\n")));
    }
    return later && !(v > *later);
}
void remember(const Version& v) {
    std::ofstream out(laterFile(), std::ios::binary | std::ios::trunc);
    out << versionText(v) << "\n";
}

void begin() {
    if (asked) return;
    asked = true;
    const bool smoke = mc2::gate::get<"MC2_SMOKE_MODE">();
    const bool scripted = !mc2::gate::str<"MC2_INPUT_SCRIPT">().empty() || gos_NoUserPresentRequested();
    const bool on = updateCheckOn(mc2::options::cfg::readTextFile(mc2::net::userFile("options.cfg").c_str()));
    const bool dev = mc2::gate::get<"MC2_DEV">();
    const char* testUrl = dev ? std::getenv("MC2_UPDATE_URL") : nullptr;
    const bool testServer = testUrl && *testUrl;
    if (!checkAllowed(on, smoke, scripted && !(testServer && scriptedCheckAllowed(dev, testUrl)))) return;
    const auto current = parseVersion(MC2_RELEASE_VERSION);
    if (!current) return;
    std::string address = releaseApi;
    bool devLocal = false;
    if (testServer) { address = testUrl; devLocal = true; }   // the test source: a small server on 127.0.0.1; ignored without MC2_DEV
    updater = std::make_unique<Updater>(std::move(address), *current, thisPlatform(), devLocal);
    updater->check();
}

// The helper or its install.sh runs (killing only the script leaves install.sh going). A pid file older than a day is from before a
// reboot or crash: its pids may name strangers now.
bool helperRunning(const fs::path& root) {
    std::error_code ec;
    const auto written = fs::last_write_time(root / "helper.pid", ec);
    if (ec) return false;
    if (fs::file_time_type::clock::now() - written >= std::chrono::hours(24)) return false;
    for (const int pid : parsePids(readText(root / "helper.pid", 64)))
        if (mc2::platform::ProcessAlive(pid)) return true;
    return false;
}

// The helper's state from the last start: done = the new version runs, remove the working folder; rolledback / failed = say so once.
void readLastState() {
    if (startRead) return;
    startRead = true;
    const fs::path root = workRoot(gameFolder());
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(root, ec))) return;
    auto state = parseState(readText(root / "state.txt", 1024));
    if (state && state->word == "applying" && thisPlatform() != Platform::Windows) {   // Linux/Mac: run-mc2 finished the swap, nobody wrote the end
        std::error_code e2;
        state = settleApplying(helperRunning(root), fs::exists(gameFolder() / ".mc2-new" / ".ready", e2),
                               fs::is_directory(root / MC2_RELEASE_VERSION, e2));
    }
    if (!state || state->word == "ready" || state->word == "applying") return;   // the helper's own business (it finishes or undoes at its next start)
    if (state->word == "done") {   // the new version reached its main menu: `old` and its downloads go, a newer download stays
        const auto running = parseVersion(MC2_RELEASE_VERSION);
        if (!running || !doneIsOurs(*state, *running, fs::is_directory(root / MC2_RELEASE_VERSION, ec))) return;   // another copy's done
        // Off the drawing thread (600 MB, thousands of files). Leaving the game cuts it short: state.txt goes with the rest, and what is
        // left is deleted by the same rule at a later start or stays harmlessly inside .mc2-update.
        // A file that could not go (a scanner holds an old ZIP) keeps state.txt, so the next start tries again; noticed.txt then keeps the
        // notice from being shown a second time.
        // The record names the version it was written for, so a later update still shows its notice.
        const std::string noticedText = readText(root / "noticed.txt", 64);
        const bool noticed = noticedText.substr(0, noticedText.find_first_of("\r\n")) ==MC2_RELEASE_VERSION;
        cleaning = true;
        std::thread([root, running = *running] {
            for (const auto& line : repairOwnPackLeftovers(root.parent_path())) std::fprintf(stderr, "[UPDATE] %s\n", line.c_str());   // an older updater's .new files of our tree pack
            std::error_code e1;
            std::vector<fs::path> gone;
            fs::directory_iterator it(root, e1);
            for (; !e1 && it != fs::directory_iterator(); it.increment(e1)) {
                std::error_code e2;
                if (removedWhenDone(it->path().filename().string(), it->is_directory(e2), running)) gone.push_back(it->path());
            }
            bool complete = !e1;
            // Order: old files, then this version's own folder (the retry needs it to know the record is ours), then state.txt last:
            // cut short, the done notice is not shown twice.
            const std::string own = versionText(running);
            const auto rank = [&](const fs::path& p) { return p.filename() == "state.txt" ? 2 : p.filename() == own ? 1 : 0; };
            std::stable_sort(gone.begin(), gone.end(), [&](const fs::path& a, const fs::path& b) { return rank(a) < rank(b); });
            for (const auto& p : gone) {
                if (rank(p) > 0 && !complete) continue;   // the record and its folder stay while an old file does
                std::error_code rc;
                fs::remove_all(p, rc);
                if (rc || fs::exists(fs::symlink_status(p, rc))) complete = false;
            }
            if (!complete) std::ofstream(root / "noticed.txt", std::ios::binary | std::ios::trunc) << MC2_RELEASE_VERSION << "\n";
            cleaning = false;
        }).detach();
        if (noticed) return;   // a retry of a cleanup whose notice was already shown
    }
    lastState = *state;
}
void dismissLastState() {
    if (lastState.word != "done" && !helperRunning(workRoot(gameFolder()))) {   // never under a live installer
        cleaning = true;
        std::thread([root = workRoot(gameFolder())] {   // off the drawing thread; the same one path as before
            std::error_code ec;
            fs::remove_all(root, ec);
            cleaning = false;
        }).detach();
    }
    lastState = {};
}

fs::path appBundle(const fs::path& program) {
    for (fs::path p = program.parent_path(); !p.empty() && p != p.parent_path(); p = p.parent_path())
        if (p.extension() == ".app") return p;
    return {};
}

// Copy the helper into the working folder and start it detached. False = no helper (the window opens the release page).
bool startHelper(const Release& release) {
    const Platform platform = thisPlatform();
    const fs::path game = gameFolder();
    const fs::path program = mc2::platform::CurrentExecutable();
    const fs::path work = workFolder(game, release.version);
    const fs::path source = helperSource(platform, game, program.parent_path());
    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) return false;
    HelperArgs args;
    args.platform = platform;
    args.helper = work / helperName(platform);   // never run from the place it replaces
    args.game = game;
    args.work = work;
    args.version = release.version;
    args.pid = mc2::platform::ProcessId();
    if (platform == Platform::Mac) args.app = appBundle(program);
    if (!helperCanRun(platform, true, args.app)) return false;
    helperJob = 1;
    std::thread([source, args, log = workRoot(game) / "helper-start.log"] {   // the copy off the drawing thread; draw() polls helperJob
        std::error_code e;
        fs::copy_file(source, args.helper, fs::copy_options::overwrite_existing, e);
        bool ok = !e;
        if (ok) ok = mc2::platform::SpawnBackground(helperCommand(args), pathUtf8(log).c_str(), false, false).process != nullptr;   // not managed: it outlives the game, which quits now
        helperJob = ok ? 2 : 3;
    }).detach();
    return true;
}

// The next button goes on the same row while it fits inside the window, else on the next row (enlarged text or a small window).
void nextButtonOnRow(const char* label) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float width = ImGui::CalcTextSize(label).x + 2 * style.FramePadding.x;
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - style.WindowPadding.x;
    if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right) ImGui::SameLine();
}

}   // namespace

const std::string& buttonLabel() { return entryLabel; }
void setWindowOpen(bool open) { windowOpen = open; }

bool draw(bool menuFree) {
    if (!ImGui::GetCurrentContext()) return false;
    if (menuFree) {
        readLastState();
        begin();
    }
    if (!lastState.word.empty()) {
        if (!menuFree) return false;
        mcui::MenuWindow notice("Update", 380);
        bool close = false;
        if (lastState.word == "done") {
            ImGui::TextWrapped("Updated to %s", MC2_RELEASE_VERSION);
            close = mcui::menuButton("OK");
        } else {
            ImGui::TextWrapped("%s", lastState.word == "rolledback" ? "The update was undone. The game is as before." : "The update failed.");
            if (!lastState.reason.empty()) ImGui::TextWrapped("%s", lastState.reason.c_str());
            if (mcui::menuButton("OPEN PAGE")) mc2::platform::OpenUrl(releasesPage);
            nextButtonOnRow("OK");
            close = mcui::menuButton("OK");
        }
        if (close) dismissLastState();
        return false;
    }
    if (!updater || hidden) return false;
    const auto phase = updater->phase();
    if (phase == Updater::Phase::Idle || phase == Updater::Phase::None || phase == Updater::Phase::Checking) return false;
    // One check per start: keep the offered version without copying the release every idle menu frame.
    if (phase == Updater::Phase::Available && (quiet || (!windowOpen && !entryLabel.empty()))) return false;
    const auto s = updater->status();
    if (!s.release) return false;
    const Release& r = *s.release;
    if (s.phase == Updater::Phase::Available && putOff(r.version)) { quiet = true; return false; }
    const std::string version = versionText(r.version);
    const auto bytes = s.checking ? s.checkedBytes : s.doneBytes;
    const float part = s.totalBytes ? static_cast<float>(std::min(1.0, static_cast<double>(bytes) / static_cast<double>(s.totalBytes))) : 0.f;
    if (s.phase == Updater::Phase::Available || s.phase == Updater::Phase::Downloading) {
        entryLabel = s.phase == Updater::Phase::Available ? "UPDATE TO " + version :
            (s.checking ? "CHECKING " : "DOWNLOADING ") + std::to_string(static_cast<int>(part * 100)) + "%";
        if (gos_GetKeyStatus(KEY_ESCAPE) == KEY_RELEASED) windowOpen = false;
        if (!windowOpen) return false;
    } else {
        entryLabel.clear();
        windowOpen = false;   // Failed and Ready still need attention even while the progress box is closed
    }
    if (!menuFree) return false;   // keep progress current behind Mods, but never open a second window
    bool quit = false;
    mcui::MenuWindow box(s.phase == Updater::Phase::Available ? "Update available" : "Update", 380);
    switch (s.phase) {
    case Updater::Phase::Available: {
        ImGui::TextWrapped("Version %s is available", version.c_str());
        std::error_code ec;
        const fs::path program = mc2::platform::CurrentExecutable();
        const bool canInstall = helperCanRun(thisPlatform(), fs::is_regular_file(helperSource(thisPlatform(), gameFolder(), program.parent_path()), ec), appBundle(program));
        if (!canInstall)
            ImGui::TextWrapped("This system cannot run the update helper, so UPDATE opens the release page.");
        ImGui::BeginDisabled(cleaning);   // not while .mc2-update is being cleaned
        const bool update = mcui::menuButton("UPDATE");
        ImGui::EndDisabled();
        if (update) {
            windowOpen = false;
            if (canInstall)
                updater->download(gameFolder());
            else { mc2::platform::OpenUrl(r.page.c_str()); hidden = true; }
        }
        nextButtonOnRow("WHAT IS NEW");
        if (mcui::menuButton("WHAT IS NEW")) mc2::platform::OpenUrl(r.page.c_str());
        nextButtonOnRow("LATER");
        if (mcui::menuButton("LATER")) { remember(r.version); hidden = true; }
        break;
    }
    case Updater::Phase::Downloading: {
        const double mb = 1024.0 * 1024.0;
        char text[64];
        if (s.checking) {   // every byte is here: the files are read once more and checked (about 25 s for 600 MB)
            ImGui::TextWrapped("Checking version %s", version.c_str());
            std::snprintf(text, sizeof text, "Checking files: %.0f of %.0f MB", s.checkedBytes / mb, s.totalBytes / mb);
        } else {
            ImGui::TextWrapped("Downloading version %s", version.c_str());
            std::snprintf(text, sizeof text, "%llu of %llu MB (%d%%)", static_cast<unsigned long long>(s.doneBytes / mb), static_cast<unsigned long long>(s.totalBytes / mb), static_cast<int>(part * 100));
        }
        ImGui::ProgressBar(part, ImVec2(-1, 0), text);
        if (mcui::menuButton("CANCEL")) updater->cancel();
        break;
    }
    case Updater::Phase::Failed:
        ImGui::TextWrapped("%s", s.error.c_str());
        if (s.folderRefused && !pageOpened) { pageOpened = true; mc2::platform::OpenUrl(r.page.c_str()); }   // say so and open the release page, once
        if (!s.folderRefused) {
            ImGui::BeginDisabled(cleaning);
            if (mcui::menuButton("UPDATE")) updater->download(gameFolder());
            ImGui::EndDisabled();
        }
        if (!s.folderRefused) nextButtonOnRow("OPEN PAGE");
        if (mcui::menuButton("OPEN PAGE")) mc2::platform::OpenUrl(r.page.c_str());
        nextButtonOnRow("LATER");
        if (mcui::menuButton("LATER")) hidden = true;
        break;
    case Updater::Phase::Ready:
        ImGui::TextWrapped("The game closes, updates itself and starts again.");
        if (!closing) {   // one frame with the text on screen, then the helper and the normal quit
            closing = true;
        } else if (!started && helperJob == 0 && !startHelper(r)) {
            mc2::platform::OpenUrl(r.page.c_str());
            hidden = true;
        } else if (helperJob == 2) {
            started = true;   // once: the frames until the quit takes effect start nothing more
            quit = true;
        } else if (helperJob == 3) {
            mc2::platform::OpenUrl(r.page.c_str());
            hidden = true;
        }
        break;
    default:
        break;
    }
    if (hidden) { entryLabel.clear(); windowOpen = false; }
    return quit;
}

}   // namespace mc2::update::menu

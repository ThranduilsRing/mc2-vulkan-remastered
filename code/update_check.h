// The update notice (1559): once per start the game asks GitHub for the newest release, shows it on the main menu, downloads and checks
// the files this system needs into <game>/.mc2-update/<version>/, then starts the platform's helper (1560 Windows, 1561 Linux and Mac) and quits.
// The pure rules (version compare, release answer, checksum list, resume, refusals) are free functions for tests/unit/test_update_check.cpp;
// Updater does the network on its own thread. Nothing about the player is sent: the request carries only the program name and version.
#pragma once
#include <atomic>
#include <compare>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace mc2::update {

inline constexpr const char* releaseApi = "https://api.github.com/repos/ThranduilsRing/mc2-vulkan-remastered/releases/latest";
inline constexpr const char* releasesPage = "https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases";
inline constexpr const char* sumsName = "SHA256SUMS.txt";
inline constexpr std::size_t maxReleaseBytes = 1024 * 1024;   // the release answer
inline constexpr std::size_t maxSumsBytes = 64 * 1024;        // SHA256SUMS.txt
inline constexpr std::uint64_t maxAssetBytes = 4ull << 30;    // one download
inline constexpr std::uint64_t spareBytes = 1ull << 30;       // free space beyond 3 times the download

struct Version {
    int major = 0, minor = 0, patch = 0;
    auto operator<=>(const Version&) const = default;
};
// "X.Y.Z": three numbers of 1 to 4 digits, nothing else. Anything strange is no version.
std::optional<Version> parseVersion(std::string_view text);
// "vulkan-X.Y.Z" -> X.Y.Z; any other tag is no version.
std::optional<Version> tagVersion(std::string_view tag);
std::string versionText(const Version& v);

enum class Platform { Windows, Linux, Mac };
Platform thisPlatform();

// The files this system downloads, besides SHA256SUMS.txt. Built by us; a name from the internet is never a path.
std::vector<std::string> wantedFiles(Platform platform, const Version& v);

// A download address or redirect: https to github.com or githubusercontent.com (or a subdomain), no user part, port 443 or none.
// devLocal (MC2_DEV with MC2_UPDATE_URL) also allows http://127.0.0.1:<port>/.
bool allowedUrl(std::string_view url, bool devLocal);

struct Asset {
    std::string name;   // one of wantedFiles() or sumsName
    std::string url;
    std::uint64_t size = 0;
};
struct Release {
    Version version;
    std::string page;            // the release page, built by us from the version
    std::vector<Asset> files;    // in wantedFiles() order, then SHA256SUMS.txt last
    std::uint64_t totalBytes() const;
};
// The release answer: nothing (nullopt) for a draft, a pre-release, a tag that is not newer than `current`, a missing or oversized file
// or an address that is not allowed. A notice is shown only for a complete answer.
std::optional<Release> parseRelease(std::string_view body, const Version& current, Platform platform, bool devLocal);

// SHA256SUMS.txt ("<64 hex>  <name>" or "<64 hex> *<name>", one per line) -> name -> lower-case hex. nullopt for a malformed line or a name
// listed twice with different sums.
std::optional<std::map<std::string, std::string>> parseSums(std::string_view text);

// A partial file of `have` bytes for a file of `want`: start at `from`; restart = throw the partial away first.
struct Resume {
    std::uint64_t from = 0;
    bool restart = false;
    bool complete = false;   // already whole: only check it
};
Resume resumeFrom(std::uint64_t have, std::uint64_t want);
// A query that failed for another reason than "no such file" says nothing about the file: it is kept, never removed or truncated.
inline bool queryFoundNothing(const std::error_code& ec) { return !ec || ec == std::errc::no_such_file_or_directory; }
// The first byte of a "Content-Range: bytes N-M/T" header line; nullopt for any other line. A 206 that does not start where we asked is refused.
std::optional<long long> contentRangeStart(std::string_view line);
// The answer to a request from `from`: append (206), start again from zero (200), already whole (416 with from == want), or refuse.
enum class Answer { Append, Restart, Complete, Refuse };
Answer resumeAnswer(int status, std::uint64_t from, std::uint64_t want);

// 3 times the download plus 1 GB, less what an earlier try already holds on the disk (complete and partial files: they need no new room)
std::uint64_t neededSpace(std::uint64_t downloadBytes, std::uint64_t heldBytes = 0);

// A path as the UTF-8 text the helper and SpawnBackground read (path::string() is the ANSI code page on Windows).
std::string pathUtf8(const std::filesystem::path& p);

// A file that SHA256SUMS.txt does not list or whose sum differs: what to remove. The list always (one of the right size is never fetched
// again otherwise), the file only when the list was fetched in this attempt (an old list may be the damaged one).
std::vector<std::string> removeOnBadSum(const std::string& file, bool listFetchedNow);

std::string hexDigest(const std::uint8_t* digest, std::size_t n);
// The SHA-256 of a file (save::Sha256 stream), lower-case hex; empty when it cannot be read or `cancel` was set.
// `progress`, when given, counts the bytes read so far.
std::string fileSha256(const std::filesystem::path& path, const std::atomic<bool>* cancel = nullptr, std::atomic<std::uint64_t>* progress = nullptr);

// A whole small file, nullopt when it cannot be opened, sized or read to its full length (a local I/O failure, not damaged content).
std::optional<std::string> readWholeFile(const std::filesystem::path& path);

// <game>/.mc2-update/state.txt as the helpers write it: one word, then a reason line.
struct State {
    std::string word;     // ready, applying, done, rolledback, failed
    std::string reason;
};
std::optional<State> parseState(std::string_view text);
// A "done" belongs to this copy only when the working folder of the running version is here and a reason "updated to X.Y.Z" (Windows)
// names that version: a done synced from another copy, or of another version, is not announced and cleans nothing.
bool doneIsOurs(const State& s, const Version& running, bool ownFolderExists);
// What our done removes from <game>/.mc2-update: its files and the folders of the running version and older ones; anything else (the
// download of a newer version) stays.
bool removedWhenDone(const std::string& name, bool folder, const Version& running);
// An older updater put our own tree files beside the old ones (<name>.new, .new2...) when a hand-unpacked game had no factory record.
// Under <game>/mods/remastered-trees ONLY: when the newest of them holds the bytes of .mc2-factory/<name> it replaces <name> by one
// replacing rename, and leftovers equal to the record or to the replaced file go. No record or other bytes: nothing changes. The
// returned lines are for the log (one per file left alone).
std::vector<std::string> repairOwnPackLeftovers(const std::filesystem::path& game);

// The same for system.cfg, hiprefs.cfg, minprefs.cfg and mods/magic-*: a game unpacked by hand has no record, so the 0.2.4 helper laid
// ours aside as .new. Only when the file in place has the exact bytes of a copy an earlier release shipped (tools/mc2_updater/shipped_copies.h)
// AND the newest .new has the bytes of .mc2-factory/<name>. A file the player changed is never touched.
std::vector<std::string> repairSettingsLeftovers(const std::filesystem::path& game);

// The options.cfg switch: b UpdateCheck = FALSE (or 0) turns the check off; missing = on.
bool updateCheckOn(std::string_view optionsText);
// Test runs never ask: smoke mode, a scripted run, an unattended run.
bool checkAllowed(bool optionOn, bool smoke, bool scripted);
// A scripted or hidden start may still ask, but only a test server: MC2_DEV on and MC2_UPDATE_URL = http://127.0.0.1:<port>/...
bool scriptedCheckAllowed(bool dev, std::string_view url);
// A Linux/Mac update stopped at "applying": nothing wrote the end state. A helper still running or a swap still pending stays the
// helper's business (empty); otherwise the new version runs (done) or the update was cut off (failed: the data may be half new,
// so the old version is not claimed whole).
std::vector<int> parsePids(std::string_view text);   // helper.pid: one pid per line (the helper, then its install.sh); junk lines are skipped
std::optional<State> settleApplying(bool helperAlive, bool swapPending, bool newVersionRuns);

std::filesystem::path workRoot(const std::filesystem::path& game);                 // <game>/.mc2-update
std::filesystem::path workFolder(const std::filesystem::path& game, const Version& v);   // <game>/.mc2-update/<version>

// The helper's command line (contract shared with 1560 and 1561). `helper` is the copy in the working folder.
struct HelperArgs {
    Platform platform = Platform::Windows;
    std::filesystem::path helper, game, work;
    Version version;
    int pid = 0;
    std::filesystem::path app;   // Mac: the running "MechCommander 2.app"
};
std::vector<std::string> helperCommand(const HelperArgs& a);
// Where the helper ships: Windows <game>/mc2_updater.exe, Linux and Mac apply_update.sh beside the program.
std::filesystem::path helperSource(Platform platform, const std::filesystem::path& game, const std::filesystem::path& programDir);
std::string helperName(Platform platform);
// The helper can put the update in place: it ships, and on the Mac the game runs from its app (a start from ./run-mc2 has no app to
// swap): otherwise UPDATE opens the release page.
bool helperCanRun(Platform platform, bool helperShipped, const std::filesystem::path& app);

// The network side. One check per start, one download at a time; every call returns at once, the thread is stopped (not waited for) at quit.
class Updater {
public:
    enum class Phase { Idle, Checking, None, Available, Downloading, Ready, Failed };
    struct Status {
        Phase phase = Phase::Idle;
        std::optional<Release> release;
        std::uint64_t doneBytes = 0, totalBytes = 0;
        std::string error;   // a player text when Failed
        bool folderRefused = false;   // the game folder cannot be written: the window opens the release page
        bool checking = false;        // Downloading with every byte here: the files are being checked against the list
        std::uint64_t checkedBytes = 0;   // of the files, while checking
    };
    // address: the release answer to ask (releaseApi, or MC2_UPDATE_URL in developer mode); devLocal allows 127.0.0.1 over http.
    Updater(std::string address, Version current, Platform platform, bool devLocal);
    ~Updater();
    Updater(const Updater&) = delete;
    Updater& operator=(const Updater&) = delete;
    void check();
    void download(const std::filesystem::path& game);
    void cancel();
    Status status() const;
    Phase phase() const;   // cheap: the box asks every frame and must not copy the release
private:
    struct Net;
    void run(int job, std::filesystem::path game);
    void fail(std::string text, bool folderRefused = false);
    std::string address_;
    Version current_;
    Platform platform_;
    bool devLocal_;
    mutable std::mutex m_;
    Status status_;
    std::atomic<bool> stop_{false}, cancel_{false};
    std::atomic<std::uint64_t> checked_{0};
    std::thread thread_;
};

// The main-menu box (code/update_window.cpp). draw() is called each frame from MainMenu::render() where the title menu is up and no other
// window is open (`menuFree`); it returns true once the helper runs and the game must quit the normal way.
namespace menu {
const std::string& buttonLabel();   // empty when there is no offer or download
void setWindowOpen(bool open);
bool draw(bool menuFree);
}

}   // namespace mc2::update

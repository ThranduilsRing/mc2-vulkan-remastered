#include "runtime.h"
#include "../../mclib/content_error.h"
#include "user_paths.h"
#include "Gates/render_options.h"
#include "Gates/gate_cold.h"
#include "Gates/own/MC2_MP_TEST_PROTOCOL.h"
#ifndef MC2_NET_RUNTIME_TESTS
#include "../../mclib/file.h"
#include "../../mclib/inifile.h"
#include "../../GameOS/gameos/gos_render.h"
#include "Gates/gate.h"
#endif
#include "../../mclib/vfs.h"
#include <thread>
#include <set>
#include <algorithm>
#include <chrono>
#include <charconv>
#include <tuple>
#include <deque>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>
#include "../Gates/preferences_values.h"
#ifdef MC2_NET_RUNTIME_TESTS
#include "doctest.h"
#include "Platform/Process.hpp"
#include <enet/enet.h>
#endif

namespace mc2::net {
namespace {
bool enabled = false, hosting = false;
// Like the height and LOS readers, this survives every mission and lobby in this process.
std::optional<bool> missionCpuPhongRetire;
#ifdef MC2_NET_RUNTIME_TESTS
// Test isolation only: other runtime tests may already have begun a solo mission in this process.
std::optional<bool> testSwapCpuPhongRetire(Identity, std::optional<bool> value) {
    return std::exchange(missionCpuPhongRetire, value);
}
#endif
std::uint32_t sessionProtocol = protocolVersion;
bool lobbyConnectionLogged = false;
bool effectiveCpuPhongRetire() {
    return missionCpuPhongRetire ? *missionCpuPhongRetire : mc2::options::current().cpuPhongRetire;
}
void publishJoinOptions(Identity& identity) {
    setCpuPhongRetire(identity, effectiveCpuPhongRetire());
}
std::uint32_t rosterTargetCount = 0;
// The player's own difficulty and ammo values while the match runs on the host's (restored by endMission).
struct SavedSettings { long difficulty; bool unlimitedAmmo; };
std::optional<SavedSettings> savedSettings;
std::uint32_t matchDifficulty = 0, matchUnlimitedAmmo = 0;
void restoreSettings() {
    if (!savedSettings) return;
    auto& prefs = mc2::options::runtimePreferences();
    prefs.GameDifficulty = savedSettings->difficulty;
    prefs.useUnlimitedAmmo = savedSettings->unlimitedAmmo;
    savedSettings.reset();
}
void adoptSettings(std::uint32_t difficulty, std::uint32_t unlimitedAmmo) {
    auto& prefs = mc2::options::runtimePreferences();
    if (!savedSettings) savedSettings = SavedSettings{prefs.GameDifficulty, prefs.useUnlimitedAmmo};
    matchDifficulty = difficulty; matchUnlimitedAmmo = unlimitedAmmo;
    prefs.GameDifficulty = static_cast<long>(difficulty);
    prefs.useUnlimitedAmmo = unlimitedAmmo != 0;
}
// The options screen may rewrite the applied values mid-match; the sim reads only the agreed ones.
void enforceSettings() {
    if (!savedSettings) return;
    auto& prefs = mc2::options::runtimePreferences();
    prefs.GameDifficulty = static_cast<long>(matchDifficulty);
    prefs.useUnlimitedAmmo = matchUnlimitedAmmo != 0;
}
bool skipAgreedNow = false;
[[noreturn]] void fail(std::string_view reason);
// The host's values drive the match on both peers; the joining peer reads them from the host's accepted hello.
void applyMatchSettings(const Identity& own, const Session& transport) {
    auto difficulty = own.difficulty, ammo = own.unlimitedAmmo;
    if (!hosting) {
        const auto host = transport.peerIdentity();
#ifdef MC2_NET_RUNTIME_TESTS
        if (!host) return;
#else
        if (!host) fail("MP host settings were not received");
#endif
        difficulty = host->difficulty; ammo = host->unlimitedAmmo;
    }
    if (!validMatchSettings(difficulty, ammo)) fail("MP match settings out of range");
    adoptSettings(difficulty, ammo);
}
bool explicitUserDirectory = false, ownsUserDirectory = false;
std::filesystem::path previousUserDirectory;
void restoreUserDirectory() {
    if (!ownsUserDirectory) return;
    userDirectory = std::move(previousUserDirectory);
    ownsUserDirectory = false;
}
int status = 0;
std::string endpoint;
std::filesystem::path executable;
std::unique_ptr<Session> session;
std::unique_ptr<Session> lobbyTransport;
LobbyState lobby;
Identity missionIdentity, lobbyIdentity;
bool missionHandshakePending = false, fromLobby = false;
MissionOrigin origin = MissionOrigin::None;
bool missionRunning = false, coopOpen = false;
bool matchDataMounted = false;
std::vector<save::Bytes> lobbyPending;
std::vector<vfs::Entry> lobbyEntries;
SimFiles lobbyFiles;
std::size_t lobbyReadIndex = 0, lobbyReadBytes = 0;
bool lobbyReading = false;
std::chrono::steady_clock::time_point lobbyBegan;
std::unique_ptr<Lockstep> gate;
std::vector<sim::ObjectRef> roster;
std::vector<std::uint32_t> rosterWatchIds;
std::ofstream trace;
void connectionLog(std::string_view event, std::string_view reason = {},
    std::chrono::system_clock::time_point when = std::chrono::system_clock::now()) {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        when.time_since_epoch()).count();
    std::ostringstream line;
    line << "[COOP_UI] " << event << " ms=" << ms;
    if (!reason.empty()) line << ' ' << reason;
    line << '\n';
    const auto text = line.str();
    std::fwrite(text.data(), 1, text.size(), stderr);
    std::fflush(stderr);
    if (trace) { trace << text << std::flush; }
}
void reportRefusal(const Session& transport, std::string& previous) {
    const auto refusal = transport.lastRefusal();
    if (!refusal.reason.empty() && refusal.reason != previous)
        connectionLog("host notice", "handshake refused: " + refusal.reason);
    previous = refusal.reason;
}

sim::TacticalOrderQueue* orderQueue = nullptr;
std::unique_ptr<sim::OrderAdmissionValidator> admission;
PlayerSubmit playerSubmit;
TargetLookup targetLookup;
std::chrono::steady_clock::time_point began;
std::chrono::steady_clock::time_point lastProgress;
struct ScriptOrder { sim::Tick tick; std::uint32_t mover; std::string verb; float x = 0, y = 0; std::uint32_t target = 0; };
std::vector<ScriptOrder> scripted;
GroupLookup groupLookup;
std::size_t nextScript = 0;
std::uint64_t forcedDesyncTick = 0;
std::uint64_t lastHashTick = 0;
bool terminalWritten = false;
std::string lastObjectiveRow;
bool endRowWritten = false;   // survives endMission(): the headless quit check runs after the mission is torn down
std::uint32_t delayMs = 0;
struct DelayedPacket { std::chrono::steady_clock::time_point due; save::Bytes bytes; };
std::deque<DelayedPacket> delayed;
void clearMatchData();
[[noreturn]] void fail(std::string_view reason) {
    std::fprintf(stderr, "Multiplayer stopped: %.*s\n", static_cast<int>(reason.size()), reason.data());
    if (trace) { trace << "STOP " << reason << '\n' << std::flush; }
    std::fflush(nullptr);
    fromLobby = false;
    endMission();
    restoreUserDirectory();
    status = 3;
    throw SessionStopped{};
}
save::Digest executableHash() {
#ifdef MC2_NET_RUNTIME_TESTS
    std::ifstream file(executable, std::ios::binary);  // path-audit: loose-only (hash of the running exe)
    if (!file) fail("cannot hash MP executable");
#endif
    return simCodeHash();
}
std::vector<vfs::Entry> simEntries() {
#ifdef MC2_NET_RUNTIME_TESTS
    vfs::Entry entry; entry.key = "data/missions/gamesys.fit";
    return {entry};
#else
    auto entries = vfs::enumerate("data", {}, true);
    std::set<std::string> imports;
    if (gate::get<"MC2_ASSIMP_MECH_IMPORT">()) {
        for (const auto& entry : entries) {
            if (!entry.key.starts_with("data/tgl/") || !entry.key.ends_with(".ini")) continue;
            if (gate::state<"MC2_ASSIMP_MECH_IMPORT">() != gate::Tri::On &&
                !ModOwnerHasCapability(entry.key.c_str(), "imported_mechs")) continue;
            FitIniFile definition;
            if (definition.open(entry.key.c_str()) != 0) fail("cannot read appearance definition: " + entry.key);
            char source[256] = {};
            if (definition.seekBlock("Import") != 0 || definition.readIdString("Source", source, 255) != 0 || !source[0]) continue;
            std::string base = vfs::join("data/tgl", source);
            const auto dot = base.rfind('.');
            if (dot != base.npos) base.resize(dot);
            imports.insert(base + ".glb");
            imports.insert(base + ".fbx");
        }
    }
    {
        std::vector<std::string> keys;
        for (const auto& entry : entries) {
            if (entry.key.starts_with("data/tgl/") && (entry.key.ends_with(".glb") || entry.key.ends_with(".fbx")) && !imports.contains(entry.key)) continue;
            if (entry.key.starts_with("data/defs/chassis/") && !ModOwnerHasCapability(entry.key.c_str(), "package_chassis")) continue;
            keys.push_back(entry.key);
        }
        // Host and client both stop here, so a name one side would drop can never leave the two peers on different bytes.
        if (const auto error = unsafeSimNamesError(keys); !error.empty()) throw std::runtime_error(error);
    }
    std::erase_if(entries, [&imports](const auto& entry) {
        if (entry.key.starts_with("data/tgl/") && (entry.key.ends_with(".glb") || entry.key.ends_with(".fbx")))
            return !imports.contains(entry.key);
        return !simDataPath(entry.key) || (entry.key.starts_with("data/defs/chassis/") &&
            !ModOwnerHasCapability(entry.key.c_str(), "package_chassis"));
    });
    return entries;
#endif
}
// An explicit --mp-user-dir owns its peer's files, the downloaded match cache included; otherwise the transfer picks the system temp directory.
std::string matchCacheBase() {
    if (!explicitUserDirectory || userDirectory.empty()) return {};
    const auto text = (userDirectory / "cache").generic_u8string();
    return std::string(text.begin(), text.end());
}
#ifdef MC2_NET_RUNTIME_TESTS
// Test-only fault hooks: the mount and mid-batch read catches in pumpLobby cannot be reached with a never-opened Session.
bool testMountThrows = false, testReadThrows = false;
const char* const testHookText = "test hook: simulated failure";
#endif
void readSimFile(const vfs::Entry& entry, SimFiles& files, std::size_t& total) {
#ifdef MC2_NET_RUNTIME_TESTS
    (void)total;
    if (testReadThrows && !files.empty()) throw std::runtime_error(testHookText);
    files.emplace(entry.key, save::Bytes{});
#else
    graphics::pump_loading_events();
    File file;
    if (file.open(entry.key.c_str()) != 0) fail("cannot open simulation data: " + entry.key);
    const auto size = file.fileSize();
    if (localSimAsset(entry.key)) {
        // Local models and clips never travel, only their SHA-256 does: the per-file and total byte caps
        // belong to the bytes that are transferred, so a large model is hashed in chunks instead of loaded whole.
        if (total > maxSimDataBytes || files.size() >= 8192) fail("simulation data exceeds transfer limit");
        save::Sha256 hash;
        std::vector<std::uint8_t> chunk(1u << 20);
        for (std::size_t offset = 0; offset < size;) {
            const auto count = (std::min)(chunk.size(), static_cast<std::size_t>(size) - offset);
            if (file.read(chunk.data(), static_cast<long>(count)) != static_cast<long>(count))
                fail("cannot read simulation data: " + entry.key);
            hash.update({chunk.data(), count});
            offset += count;
        }
        const auto digest = hash.finish();
        total += digest.size();
        files.emplace(entry.key, save::Bytes(digest.begin(), digest.end()));
        return;
    }
    total += size;
    if (size > save::maxFileBytes || total > maxSimDataBytes || files.size() >= 8192)
        fail("simulation data exceeds transfer limit");
    save::Bytes bytes(size);
    if (size && file.read(bytes.data(), static_cast<long>(size)) != static_cast<long>(size))
        fail("cannot read simulation data: " + entry.key);
    files.emplace(entry.key, std::move(bytes));
#endif
}
SimFiles readSimFiles() {
    SimFiles files;
    std::size_t total = 0;
    std::vector<vfs::Entry> entries;
    try { entries = simEntries(); } catch (const std::runtime_error& error) { fail(error.what()); }
    for (const auto& entry : entries) readSimFile(entry, files, total);
    if (files.empty()) fail("simulation manifest is empty");
    return files;
}
void clearMatchData() {
    matchDataMounted = false;
    vfs::clearMatchData();
}
void useMatchData(Session& transport, Identity& identity) {
#ifndef MC2_NET_RUNTIME_TESTS
    // The host content hash was authenticated by the transfer's final manifest.
    identity.content = transport.mountMatchData();
    matchDataMounted = true;
#else
    (void)transport; (void)identity;
    if (testMountThrows) throw std::runtime_error(testHookText);
#endif
    // Keep the exact advertised option across the second hello; do not re-read live preferences here.
    std::erase_if(identity.components, [](const auto& item) { return item.name != "CpuPhongRetire"; });
    identity.components.push_back({"simulation-data", identity.content});
}
void flushOutgoing() {
    const auto now = std::chrono::steady_clock::now();
    for (auto& packet : gate->takeOutgoing()) delayed.push_back({now + std::chrono::milliseconds(delayMs), std::move(packet)});
    while (!delayed.empty() && delayed.front().due <= now) {
        session->send(delayed.front().bytes);
        delayed.pop_front();
    }
}
void checkError() {
    if (!session->error().empty()) gate->stop(session->error());
    if (!gate->error().empty()) {
        if (const auto& d = gate->divergence()) {
            // Deliver our final hash even when the test shim is holding outgoing traffic.
            while (!delayed.empty()) { session->send(delayed.front().bytes); delayed.pop_front(); }
            trace << "[MP_DESYNC] tick=" << d->tick << " local=";
            for (const auto h : d->local) trace << std::hex << h << ' ';
            trace << "remote=";
            for (const auto h : d->remote) trace << std::hex << h << ' ';
            trace << std::dec << '\n' << std::flush;
            std::fprintf(stderr, "Multiplayer desync: tick=%llu trace=%s\n",
                static_cast<unsigned long long>(d->tick), userFile("session.trace").c_str());
        }
        fail(gate->error());
    }
}
void scriptOrders() {
    while (nextScript < scripted.size() && scripted[nextScript].tick <= gate->completed()) {
        const auto& row = scripted[nextScript++];
        if (row.verb == "skip") {   // test-only hook at the ESC call: this peer asks to skip the intro
            if (requestMovieSkip()) trace << "SKIP_REQUEST slot=" << localSlot() << " after=" << gate->completed() << '\n' << std::flush;
            continue;
        }
        if (row.verb == "gmove") {   // group order: the mover column is the commander group; recipients come from the group, not the roster
            if (!groupLookup) fail("script group lookup unavailable");
            sim::OrderEnvelope g;
            g.recipients = groupLookup(row.mover);
            if (g.recipients.empty()) fail("script group is empty");
            g.payload.origin = sim::OrderOrigin::Player;
            g.payload.kind = sim::OrderKind::MoveToPoint;
            auto& move = g.payload.move.emplace();
            move.wayPath.points = {{row.x, row.y, 0}};
            move.wayPath.mode = {sim::TravelMode::Slow};
            if (!submitScriptOrder(std::move(g), playerSubmit)) fail("script group order could not enter mission order path");
            trace << "GROUP slot=" << localSlot() << " group=" << row.mover << " move\n" << std::flush;
            continue;
        }
        if (row.mover >= roster.size()) fail("script mover index out of range");
        sim::OrderEnvelope e;
        e.recipients = {roster[row.mover]};
        e.payload.origin = sim::OrderOrigin::Player;
        e.payload.kind = row.verb == "move" ? sim::OrderKind::MoveToPoint : sim::OrderKind::Stop;
        if (row.verb == "reject") {
            if (owns(roster[row.mover], localSlot()) || submitScriptOrder(e, playerSubmit)) fail("ownership rejection fixture failed");
            trace << "OWNERSHIP slot=" << localSlot() << " mover=" << row.mover << " rejected\n" << std::flush;
            continue;
        }
        if (!owns(roster[row.mover], localSlot())) fail("script commands an unowned mover");
        if (row.verb == "move") {
            auto& move = e.payload.move.emplace();
            move.wayPath.points = {{row.x, row.y, 0}};
            move.wayPath.mode = {sim::TravelMode::Slow};
        }
        // "hunt" is "attack" for a long scripted run: a target already dead (or a mover that cannot take the order) is skipped, not fatal.
        // The sim is identical on both peers, so the owner skips the same row at the same tick.
        const bool hunt = row.verb == "hunt";
        if (row.verb == "attack" || hunt) {
            e.payload.kind = sim::OrderKind::AttackObject;
            if (!targetLookup) fail("script target lookup unavailable");
            e.payload.target = targetLookup(row.target);
            if (!e.payload.target) {
                if (!hunt) fail("script attack target unavailable");
                trace << "HUNT_SKIP " << row.tick << ' ' << row.mover << ' ' << row.target << " target gone\n" << std::flush;
                continue;
            }
            e.payload.attack.emplace().pursue = true;
        }
        if (!submitScriptOrder(std::move(e), playerSubmit)) {
            if (!hunt) fail("script order could not enter mission order path");
            trace << "HUNT_SKIP " << row.tick << ' ' << row.mover << ' ' << row.target << " order refused\n" << std::flush;
        }
    }
}
}
std::string endpointArgument(bool host, std::optional<std::string_view> following) {
    if (following) return std::string(*following);
    // A bare --host listens for LAN peers, like the lobby Host button; only --join needs an address.
    if (!host) throw std::runtime_error("--join requires IP:port");
    return allInterfacesEndpoint({});
}
void configure(int argc, char** argv) {
    sessionProtocol = protocolVersion;
    const auto testProtocol = gate::str<"MC2_MP_TEST_PROTOCOL">();
    if (!testProtocol.empty()) {
        const auto parsed = std::from_chars(testProtocol.data(), testProtocol.data() + testProtocol.size(), sessionProtocol);
        if (parsed.ec != std::errc{} || parsed.ptr != testProtocol.data() + testProtocol.size() || sessionProtocol < 8)
            throw std::runtime_error("MC2_MP_TEST_PROTOCOL must be an integer of at least 8");
    }
    executable = std::filesystem::absolute(argv[0]);
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--host" || arg == "--join") {
            if (enabled) throw std::runtime_error("choose --host or --join");
            enabled = true; hosting = arg == "--host";
            const bool given = i + 1 < argc && argv[i + 1][0] != '-';
            endpoint = endpointArgument(hosting, given ? std::optional<std::string_view>(argv[i + 1]) : std::nullopt);
            if (given) ++i;
        } else if (arg == "--mp-roster") {
            if (i + 1 == argc) throw std::runtime_error("missing MP argument value");
            rosterTargetCount = static_cast<std::uint32_t>(std::clamp(std::atoi(argv[++i]), 0, 16));
        } else if (arg == "--mp-user-dir") {
            if (i + 1 == argc) throw std::runtime_error("missing MP argument value");
            if (!ownsUserDirectory) explicitUserDirectory = true;
            userDirectory = std::filesystem::absolute(argv[++i]);
        }
    }
    if (!enabled && userDirectory.empty()) return;
    if (userDirectory.empty()) throw std::runtime_error("MP requires a unique --mp-user-dir");
    std::filesystem::create_directories(userDirectory);
    // Immutable startup settings are copied once; all subsequent preference writes are private.
    for (const auto* name : {"prefs.cfg", "options.cfg", "orgprefs.cfg"})
        if (std::filesystem::exists(name) && !std::filesystem::exists(userFile(name)))
            std::filesystem::copy_file(name, userFile(name));
    if (std::filesystem::exists(userFile("orders.txt"))) {
        std::ifstream file(userFile("orders.txt"));  // path-audit: loose-only (MP proof user dir)
        if (!file) throw std::runtime_error("cannot open MP orders fixture");
        std::string line;
        while (std::getline(file, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream input(line);
            ScriptOrder row{};
            if (!(input >> row.tick >> row.mover >> row.verb)) throw std::runtime_error("invalid MP script row");
            if (row.verb == "desync") { forcedDesyncTick = row.tick; continue; }
            if (row.verb == "delay") {
                if (!(input >> delayMs) || delayMs > 250) throw std::runtime_error("MP shim delay must be 0..250 ms");
                continue;
            }
            if ((row.verb != "move" && row.verb != "skip" && row.verb != "stop" && row.verb != "reject" && row.verb != "attack" && row.verb != "hunt" && row.verb != "gmove") ||
                ((row.verb == "move" || row.verb == "gmove") && !(input >> row.x >> row.y)) ||
                ((row.verb == "attack" || row.verb == "hunt") && !(input >> row.target)) || (!scripted.empty() && row.tick < scripted.back().tick))
                throw std::runtime_error("invalid MP script (tick mover move x y | skip | stop | attack target-part | hunt target-part)");
            scripted.push_back(row);
        }
    }
}
void redirectLogs() {
    if (userDirectory.empty()) return;
    if (!std::freopen(userFile("stdout.log").c_str(), "w", stdout) ||
        !std::freopen(userFile("stderr.log").c_str(), "w", stderr)) throw std::runtime_error("cannot isolate MP logs");
    setvbuf(stdout, nullptr, _IONBF, 0); setvbuf(stderr, nullptr, _IONBF, 0);
}
bool active() { return enabled; }
MissionOrigin missionOrigin() { return origin; }
bool& lobbyVisible() { return coopOpen; }
void endMission() {
    restoreSettings();
    // takeLobbyStart precedes destruction of the empty front-end Mission object.
    switch (missionOrigin()) {
    case MissionOrigin::None: return;
    case MissionOrigin::Lobby:
        if (fromLobby) return;
        break;
    case MissionOrigin::CommandLine:
    case MissionOrigin::SinglePlayer: break;
    }
    session.reset();
    clearMatchData();
    gate.reset();
    enabled = hosting = false;
    endpoint.clear();
    orderQueue = nullptr;
    delayed.clear();
    admission.reset();
    playerSubmit = {};
    targetLookup = {};
    roster.clear();
    rosterWatchIds.clear();
    missionIdentity = lobbyIdentity = {};
    missionHandshakePending = fromLobby = false;
    closeLobby();
    lobbyBegan = began = lastProgress = {};
    scripted.clear(); groupLookup = nullptr;
    nextScript = forcedDesyncTick = delayMs = 0;
    lastHashTick = 0; terminalWritten = false; lastObjectiveRow.clear();
    skipAgreedNow = false;
    if (trace.is_open()) trace.close();
    trace.clear();
    coopOpen = missionRunning = false;
    origin = MissionOrigin::None;
}
void closeLobby() {
    lobbyConnectionLogged = false;
    lobbyReading = false;
    lobbyEntries.clear(); lobbyFiles.clear();
    lobbyReadIndex = lobbyReadBytes = 0;
    clearMatchData();
    lobbyTransport.reset();
    lobbyPending.clear();
    lobby = {};
    restoreUserDirectory();
}
const LobbyState& lobbyState() { return lobby; }
bool lobbyConnected() { return lobbyTransport && lobbyTransport->connected() && lobby.error.empty(); }
namespace {
void prepareLobbyDirectory() {
    if (!explicitUserDirectory) {
        previousUserDirectory = userDirectory;
        ownsUserDirectory = true;
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        auto directory = std::filesystem::absolute("mp-sessions/" + std::to_string(stamp)).string();
        auto exe = executable.string();
        std::string option = "--mp-user-dir";
        char* args[] = {exe.data(), option.data(), directory.data()};
        configure(3, args);
    }
}
}
void openLobby(bool host, std::string_view address, std::string_view mission) {
    closeLobby();
    lobby.hosting = host;
    lobby.mission = mission;
    try {
        if (enabled) throw std::runtime_error("MP mission already active");
        prepareLobbyDirectory();
        lobbyIdentity = Identity{executableHash(), {}, "lobby", 0};
        lobbyIdentity.syncData = true;
        publishJoinOptions(lobbyIdentity);
        lobbyIdentity.roster = rosterTargetCount;
        lobbyIdentity.difficulty = static_cast<std::uint32_t>(std::clamp<long>(mc2::options::runtimePreferences().GameDifficulty, 0, maxDifficulty));
        lobbyIdentity.unlimitedAmmo = mc2::options::runtimePreferences().useUnlimitedAmmo ? 1u : 0u;
        lobbyEntries = simEntries();
        if (lobbyEntries.empty()) fail("simulation manifest is empty");
        endpoint = address;
        lobbyReading = true;
        lobbyBegan = std::chrono::steady_clock::now();
    } catch (const std::exception& error) { lobby.error = error.what(); }
    catch (const SessionStopped&) { lobby.error = "MP content identity could not be read"; status = 0; }
    if (!lobby.error.empty()) {
        lobbyTransport.reset();
        restoreUserDirectory();
    }
}
// Reads the next lobby files in manifest order: at least 8, then more while the time budget lasts.
void readLobbyBatch(std::chrono::milliseconds budget) {
    const auto began = std::chrono::steady_clock::now();
    const auto minimum = (std::min)(lobbyReadIndex + 8, lobbyEntries.size());
    while (lobbyReadIndex < lobbyEntries.size() &&
           (lobbyReadIndex < minimum || std::chrono::steady_clock::now() - began < budget))
        readSimFile(lobbyEntries[lobbyReadIndex++], lobbyFiles, lobbyReadBytes);
}
bool lobbyDataReady(const Session& transport) {
#ifdef MC2_NET_RUNTIME_TESTS
    if (testMountThrows) return true;
#endif
    return transport.dataReady();
}
void pumpLobby() {
    if (lobbyReading) {
        try {
            // Keep cold content IO out of the button handler and yield between batches. A fixed 8 files a frame took
            // thousands of frames (about 12 minutes at the 5 fps a rendered loopback pair gets); a per-frame time
            // budget stays responsive and finishes in seconds. At least 8 files a frame so a slow disk still advances.
            readLobbyBatch(std::chrono::milliseconds(6));
            if (lobbyReadIndex == lobbyEntries.size()) {
                lobbyIdentity.content = simDataHash(lobbyFiles);
                lobbyTransport = std::make_unique<Session>(Session::Timeouts{}, sessionProtocol);
                const auto openedAt = std::chrono::system_clock::now();
                lobbyTransport->open(lobby.hosting, endpoint, lobbyIdentity, std::move(lobbyFiles), matchCacheBase());
                connectionLog("connection opened", lobby.hosting ? "role=host" : "role=guest", openedAt);
                lobbyReading = false;
                lobbyEntries.clear();
            }
        } catch (const std::exception& error) { lobby.error = error.what(); }
        catch (const SessionStopped&) { lobby.error = "MP content identity could not be read"; status = 0; }
        if (!lobby.error.empty()) {
            lobbyReading = false; lobbyEntries.clear(); lobbyFiles.clear();
            lobbyTransport.reset(); restoreUserDirectory();
        }
    }
    if (!lobbyTransport || lobby.started) return;
    if (!matchDataMounted && lobbyDataReady(*lobbyTransport)) {
        // mountMatchData re-hashes the cache and throws when a file changed: a lobby error, not an uncaught exception.
        try { useMatchData(*lobbyTransport, lobbyIdentity); }
        catch (const std::exception& error) {
            lobby.error = error.what();
            lobby.notice.clear();
            connectionLog("guest reason", lobby.error);
            lobbyTransport.reset(); restoreUserDirectory();
            return;
        }
    }
    for (const auto& packet : lobbyTransport->pump()) {
        if (lobby.started) lobbyPending.push_back(packet);
        else lobby.receive(packet);
    }
    reportRefusal(*lobbyTransport, lobby.notice);
    if (!lobbyTransport->error().empty()) lobby.error = lobbyTransport->error();
    if (lobbyConnected() && lobby.hosting && !lobby.offered) lobbyTransport->send(lobby.offer());
    if (lobbyConnected() && !lobbyConnectionLogged) {
        connectionLog("player accepted");
        lobbyConnectionLogged = true;
    }
    if (lobby.error.empty() && !lobbyConnected() && std::chrono::steady_clock::now() - lobbyBegan >= std::chrono::seconds(600))
        lobby.error = "MP loading timeout (600 seconds)";
    if (!lobby.error.empty()) {
        connectionLog("guest reason", lobby.error.starts_with("The game versions differ") ||
            lobby.error.starts_with("CpuPhongRetire differs:") ? "handshake refused: " + lobby.error : lobby.error);
        lobby.notice.clear();
        lobby.offered = lobby.localReady = lobby.peerReady = lobby.started = false;
        lobbyTransport.reset();
        lobbyPending.clear();
        clearMatchData();
        restoreUserDirectory();
    }
}
void lobbyReady(bool value) {
    if (!lobbyConnected()) return;
    const auto packet = lobby.ready(value);
    if (!packet.empty()) lobbyTransport->send(packet);
}
void lobbyStart() {
    if (!lobbyConnected()) return;
    const auto packet = lobby.start();
    if (!packet.empty()) lobbyTransport->send(packet);
}
std::string takeLobbyStart() {
    if (!lobby.started || !lobbyTransport || !lobby.error.empty()) return {};
    session = std::move(lobbyTransport);
    session->missionLoading(true);
    hosting = lobby.hosting;
    enabled = fromLobby = true;
    origin = MissionOrigin::Lobby;
    coopOpen = false;
    auto mission = std::move(lobby.mission);
    lobby = {};
    return mission;
}
int exitStatus() { return status; }
[[noreturn]] void stop(std::string_view reason) { fail(reason); }
std::expected<sim::OrderReceipt, sim::OrderError> admitAgreedOrder(sim::TacticalOrderQueue& queue,
    sim::OrderEnvelope order, const sim::OrderAdmissionValidator& validator) {
    // Lockstep has already authenticated the wire sequence, including rejected orders.
    // A rejected admission must not poison every subsequent command from this peer.
    const auto source = std::ranges::find(queue.sources(), order.sourceId, &sim::OrderSource::sourceId);
    if (source != queue.sources().end()) order.sequence = source->nextSequence;
    return queue.submit(std::move(order), validator);
}
std::uint32_t localSlot() { return hosting ? 0u : 1u; }
void beginMission(std::string_view mission, std::uint32_t seed) {
    if (!missionCpuPhongRetire) missionCpuPhongRetire = mc2::options::current().cpuPhongRetire;
    if (fromLobby) {
        auto effective = lobbyIdentity;
        publishJoinOptions(effective);
        if (const auto mismatch = cpuPhongRetireMismatch(effective, lobbyIdentity); !mismatch.empty())
            fail("CpuPhongRetire changed since joining. Set the same option on both PCs, then restart the game.");
    }
    if (!enabled) { origin = MissionOrigin::SinglePlayer; missionRunning = true; return; }
    if (missionRunning) fail("MP mission already active");
    missionRunning = true;
    lastHashTick = 0; terminalWritten = endRowWritten = false; lastObjectiveRow.clear();
    if (!fromLobby) origin = MissionOrigin::CommandLine;
    // One overall rendezvous cap, including local cold loading and identity work.
    began = lastProgress = std::chrono::steady_clock::now();
    if (session && !fromLobby) fail("MP mission replacement is not supported");
    trace.open(userFile("session.trace"), std::ios::trunc);
    if (!trace) fail("cannot open MP trace");
    Identity identity = fromLobby ? lobbyIdentity : Identity{executableHash(), {}, {}, 0};
    identity.mission = mission;
    identity.seed = seed;
    identity.roster = rosterTargetCount; // both peers must top up the same roster (checkHello refuses a mismatch)
    if (!fromLobby) {   // the lobby identity already carries the values this peer had when it opened
        publishJoinOptions(identity);
        identity.difficulty = static_cast<std::uint32_t>(std::clamp<long>(mc2::options::runtimePreferences().GameDifficulty, 0, maxDifficulty));
        identity.unlimitedAmmo = mc2::options::runtimePreferences().useUnlimitedAmmo ? 1u : 0u;
    }
    SimFiles files;
    if (!fromLobby) {
        files = readSimFiles();
        identity.content = simDataHash(files);
        identity.syncData = true;
    }
    for (const auto& component : identity.components)
        trace << "CONTENT " << component.name << ' ' << digestText(component.digest) << '\n';
    trace << "IDENTITY executable=";
    for (const auto byte : identity.executable) trace << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
    trace << " content=";
    for (const auto byte : identity.content) trace << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
    trace << std::dec << " mission=" << mission << " seed=" << seed << '\n' << std::flush;
    if (fromLobby) {
        identity.syncData = false; // Revalidate the installed match hash, not another transfer.
        applyMatchSettings(identity, *session);
        trace << "SETTINGS difficulty=" << matchDifficulty << " unlimited_ammo=" << matchUnlimitedAmmo << '\n' << std::flush;
        missionIdentity = identity;
        missionHandshakePending = true;
        session->send(hello(identity, sessionProtocol));
        fromLobby = false;
    } else {
        session = std::make_unique<Session>(Session::Timeouts{}, sessionProtocol);
        const auto openedAt = std::chrono::system_clock::now();
        try { session->open(hosting, endpoint, identity, std::move(files), matchCacheBase()); }
        catch (const std::exception& error) { fail(error.what()); }
        connectionLog("connection opened", hosting ? "role=host" : "role=guest", openedAt);
        session->missionLoading(true);
        trace << "LISTENING\n" << std::flush;
#ifndef MC2_NET_RUNTIME_TESTS
        std::string lastNotice;
        while (!session->dataReady()) {
            graphics::pump_loading_events();
            reportRefusal(*session, lastNotice);
            if (!session->error().empty()) {
                connectionLog("guest reason", "handshake refused: " + session->error());
                fail(session->error());
            }
            if (std::chrono::steady_clock::now() - began >= std::chrono::seconds(600))
                fail("simulation data sync timeout (600 seconds)");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        connectionLog("player accepted");
        try { useMatchData(*session, identity); }
        catch (const std::exception& error) { fail(error.what()); }   // a changed match cache stops the match like open() above
        trace << "SIM_DATA verified=" << digestText(identity.content) << '\n' << std::flush;
        applyMatchSettings(identity, *session);
        trace << "SETTINGS difficulty=" << matchDifficulty << " unlimited_ammo=" << matchUnlimitedAmmo << '\n' << std::flush;
#endif
    }
    std::fprintf(stderr, "Multiplayer: slot=%u mission=%s seed=%u awaiting peer\n", localSlot(), identity.mission.c_str(), seed);
}
std::uint32_t rosterTarget() { return rosterTargetCount; }
void setGroupLookup(GroupLookup lookup) { groupLookup = std::move(lookup); }
void setRoster(std::vector<sim::ObjectRef> initial, std::vector<std::uint32_t> watchIds) {
    if (initial.size() != watchIds.size()) fail("MP roster identity mismatch");
    roster = std::move(initial); rosterWatchIds = std::move(watchIds);
}
void combatEvent(std::string_view event, std::uint32_t attacker, std::uint32_t target, float damage) {
    if (!enabled || !gate || !trace) return;
    const auto found = std::ranges::find(rosterWatchIds, attacker);
    if (found == rosterWatchIds.end()) return;
    const auto index = static_cast<std::uint32_t>(found - rosterWatchIds.begin());
    trace << "B " << nextTick() << ' ' << moverOwner(index, static_cast<std::uint32_t>(roster.size()), true)
          << ' ' << event << ' ' << attacker << ' ' << target << ' ' << damage << '\n' << std::flush;
}
bool owns(sim::ObjectRef ref, std::uint32_t slot) {
    const auto found = std::ranges::find(roster, ref);
    return moverOwner(static_cast<std::uint32_t>(found - roster.begin()), static_cast<std::uint32_t>(roster.size()), found != roster.end()) == slot;
}
bool selectable(std::uint32_t watchId) {
    // Presentation-only: the other player's lance stays visible but never takes this peer's selection (the sim never reads it).
    const auto found = std::ranges::find(rosterWatchIds, watchId);
    if (found == rosterWatchIds.end()) return true;
    return owns(roster[static_cast<std::size_t>(found - rosterWatchIds.begin())], localSlot());
}
bool submitLocal(sim::OrderEnvelope envelope) {
    for (auto ref : envelope.recipients) if (!owns(ref, localSlot())) return false;
    return session && session->connected() && gate && gate->queue(std::move(envelope));
}
bool submitScriptOrder(sim::OrderEnvelope envelope, const PlayerSubmit& submit) {
    return submit && submit(std::move(envelope));
}
void bindQueue(sim::TacticalOrderQueue& queue, std::unique_ptr<sim::OrderAdmissionValidator> validator, PlayerSubmit submit, TargetLookup target) {
    orderQueue = &queue; admission = std::move(validator); playerSubmit = std::move(submit);
    targetLookup = std::move(target);
}
std::uint64_t nextTick() { return gate ? gate->completed() + 1 : 1; }
bool prepareTick(bool due) {
    if (!session) fail("MP mission session was not initialized");
    for (auto kind : {content::Kind::Texture, content::Kind::Shape, content::Kind::ObjectType,
            content::Kind::WeaponAmmo, content::Kind::MoveType, content::Kind::Sound, content::Kind::MissionData})
        if (content::count(kind)) fail("MP content load errors; see [CONTENT] filenames in the log");
    // This first main-thread tick is the local LOADED milestone; it never resets the cap.
    session->missionLoading(false);
    if (!gate) {
        const auto overallAge = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - began).count();
        if (const auto* timeout = progressTimeout(false, static_cast<std::uint64_t>(overallAge))) fail(timeout);
    }
    if (!orderQueue || !admission) fail("MP order queue was not bound");
    auto& queue = *orderQueue;
    const auto& validator = *admission;
    auto packets = std::move(lobbyPending);
    lobbyPending.clear();
    auto incoming = session->pump();
    packets.insert(packets.end(), std::make_move_iterator(incoming.begin()), std::make_move_iterator(incoming.end()));
    const bool hadGate = gate != nullptr;
    for (const auto& packet : packets) {
        if (LobbyState::isPacket(packet)) continue; // A Ready update can cross the host's committed Start.
        if (missionHandshakePending) {
            const auto error = checkHello(packet, missionIdentity, nullptr, sessionProtocol);
            if (!error.empty()) fail(error);
            missionHandshakePending = false;
        } else {
            if (!gate) {
                if (!session->connected()) {
                    const auto snapshot = session->loadSnapshot();
                    trace << "LOADED failure-time snapshot phase-ready=" << snapshot.phaseReady
                        << " localLoaded=" << snapshot.localLoaded << " loadedSent=" << snapshot.loadedSent
                        << " loadEpoch=" << snapshot.loadEpoch << " peerLoadedEpoch=" << snapshot.peerLoadedEpoch
                        << " packet_size=" << packet.size() << " first_bytes=";
                    for (std::size_t i = 0; i < packet.size() && i < 4; ++i)
                        trace << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(packet[i]);
                    trace << std::dec << '\n' << std::flush;
                    fail("MP input before LOADED barrier");
                }
                gate = std::make_unique<Lockstep>(localSlot(), session->inputDelay());
            }
            gate->receive(packet);
        }
    }
    if (!gate && session->connected() && !missionHandshakePending) {
        gate = std::make_unique<Lockstep>(localSlot(), session->inputDelay());
    }
    if (gate && !hadGate) {
        lastProgress = std::chrono::steady_clock::now();
        trace << "LOADED both peers; rendezvous_ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(lastProgress - began).count() << '\n';
        trace << "NETWORK rtt_ms=" << session->rtt() << " jitter_ms=" << session->jitter()
              << " input_delay=" << session->inputDelay() << " measured_rtt_ms=" << session->measuredRtt()
              << " measured_jitter_ms=" << session->measuredJitter() << '\n' << std::flush;
    }
    if (!gate && !session->error().empty()) fail(session->error());
    // A final divergent hash and disconnect can arrive in the same pump.
    // Preserve the first divergent tick before reporting transport failure or timeout.
    if (gate) checkError();
    const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - (gate ? lastProgress : began)).count();
    if (const auto* timeout = progressTimeout(gate != nullptr, static_cast<std::uint64_t>(age))) fail(timeout);
    if (!gate) return false;
    if (queue.completedTick() != gate->completed()) fail("MP order queue tick mismatch");
    for (std::uint32_t slot = 0; slot < 2; ++slot) {
        const auto id = peerSourceBase + slot;
        if (std::ranges::find(queue.sources(), id, &sim::OrderSource::sourceId) == queue.sources().end() &&
            !queue.registerSource({id, sim::SourceKind::Peer})) fail("cannot register MP order source");
    }
    scriptOrders();
    gate->seal();
    flushOutgoing();
    if (!due || !gate->ready()) return false;
    auto agreed = gate->beginTick();
    enforceSettings();
    skipAgreedNow = gate->skipAgreed();
    if (skipAgreedNow) trace << "SKIP " << nextTick() << '\n' << std::flush;
    for (auto& order : agreed) {
        save::Archive bytes;
        bytes(order);
        trace << "C " << order.applyTick << ' ';
        for (auto byte : bytes.bytes()) trace << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
        trace << std::dec << '\n' << std::flush;
        const auto tick = order.applyTick, sequence = order.sequence;
        const auto source = order.sourceId;
        if (const auto result = admitAgreedOrder(queue, std::move(order), validator); !result) {
            constexpr std::array names{"Shape", "UnknownSource", "Permission", "Duplicate", "Sequence",
                "Capacity", "Late", "Overflow", "TickContext", "UnknownReceipt", "AlreadyApplied", "Pending", "ApplicationResult"};
            const auto error = std::to_underlying(result.error());
            trace << "R " << tick << ' ' << source << ' ' << sequence << ' ' << names[error] << '(' << error << ")\n" << std::flush;
            std::fprintf(stderr, "Multiplayer order rejected: tick=%llu source=%u sequence=%llu error=%s(%d)\n",
                static_cast<unsigned long long>(tick), source, static_cast<unsigned long long>(sequence), names[error], error);
        }
    }
    return true;
}
bool requestMovieSkip() {
    if (!enabled) return false;   // solo play keeps its own path
    if (gate) gate->requestSkip();
    return true;                   // an MP match never reads the key: before the barrier the request is dropped
}
bool movieSkipAgreed() { return enabled && skipAgreedNow; }
bool waitingForPeer() {
    // Runtime and UI state are main-thread-only; the transport exposes copied snapshots.
    return enabled && session && (!gate || std::chrono::steady_clock::now() - lastProgress >= std::chrono::milliseconds(500));
}
void stateHashes(std::uint64_t tick, const StateHash& values) {
    if (!enabled) return;
    if (!gate || tick != gate->completed() + 1) fail("MP state hash tick mismatch");
    auto wireHash = values;
    if (tick == forcedDesyncTick) {
        wireHash[0] ^= 1;
        trace << "FORCE_DESYNC tick=" << tick << '\n' << std::flush;
    }
    trace << "H " << tick;
    for (auto h : wireHash) trace << ' ' << std::hex << h;
    trace << std::dec << '\n' << std::flush;
    lastHashTick = tick;
    gate->finishTick(wireHash);
    lastProgress = std::chrono::steady_clock::now();
    if (tick % 300 == 0) trace << "NETWORK tick=" << tick << " rtt_ms=" << session->rtt()
        << " jitter_ms=" << session->jitter() << '\n' << std::flush;
    flushOutgoing();
    checkError();
}
bool missionOver() { return endRowWritten; }
void objectiveRow(std::string_view statuses) {
    if (!enabled || !trace.is_open() || statuses == lastObjectiveRow) return;
    lastObjectiveRow = statuses;
    trace << "OBJ " << nextTick() << ' ' << statuses << '\n' << std::flush;
}
void missionEnded(bool won) {
    if (!enabled || !trace.is_open() || terminalWritten || lastHashTick == 0) return;
    terminalWritten = endRowWritten = true;
    trace << "T " << lastHashTick << (won ? " Won" : " Lost") << '\n' << std::flush;
}
#ifdef MC2_NET_RUNTIME_TESTS
namespace {
struct TestRefusal { std::uint32_t version = 0; std::string reason; };
template<class T> auto testRefusalType(const T& session) -> decltype(session.lastRefusal());
TestRefusal testRefusalType(...);
// The regression fixture also compiles on origin/main, whose Session has no refusal accessor.
using RecordedRefusal = decltype(testRefusalType(std::declval<Session>()));
template<class T> std::string testNotice(const T& state) {
    if constexpr (requires { state.notice; }) return state.notice;
    else return {};
}
template<class T = Identity> std::optional<bool> swapTestLatch(std::optional<bool> value, T tag = {}) {
    if constexpr (requires { testSwapCpuPhongRetire(tag, value); }) return testSwapCpuPhongRetire(tag, value);
    else return {};
}
struct TestLatchScope {
    std::optional<bool> previous = swapTestLatch(std::nullopt);
    ~TestLatchScope() { swapTestLatch(previous); }
};
void testJoinOptions(Identity& identity) {
    save::Digest value{}; value[0] = mc2::options::current().cpuPhongRetire ? 1 : 0;
    identity.components = {{"CpuPhongRetire", value}};
}
struct RecordedSession final : Session {
    std::vector<save::Bytes>& sent;
    std::vector<save::Bytes> incoming;
    std::string fault;
    RecordedRefusal refusal;
    explicit RecordedSession(std::vector<save::Bytes>& output) : sent(output) {}
    void send(std::span<const std::uint8_t> bytes) override { sent.emplace_back(bytes.begin(), bytes.end()); }
    std::vector<save::Bytes> pump() override { return std::exchange(incoming, {}); }
    bool ready = true;
    bool connected() const override { return ready && fault.empty(); }
    void missionLoading(bool) override {}
    std::string error() const override { return fault; }
    RecordedRefusal lastRefusal() const { return refusal; }
};
struct RuntimeAdmission final : sim::OrderAdmissionValidator {
    bool permitted(const sim::OrderSource&, const sim::OrderEnvelope&) const override { return true; }
};
}
void testContentLoadFailure() {
    for (auto kind : {content::Kind::ObjectType, content::Kind::MissionData}) {
        content::resetMission();
        std::vector<save::Bytes> sent;
        session = std::make_unique<RecordedSession>(sent);
        origin = MissionOrigin::CommandLine;
        content::error(kind, "broken.fit", "load failed");
        CHECK_THROWS_AS(prepareTick(true), SessionStopped);
        CHECK(status == 3);
        CHECK(sent.empty());
        CHECK_FALSE(session);
    }
    content::resetMission();
    status = 0;
}
void testLobbyReadBatching() {
    // The time budget only changes how many files a frame reads, never which files or the digest over them.
    std::vector<vfs::Entry> entries;
    for (unsigned i = 0; i != 100; ++i) { vfs::Entry e; e.key = "data/objects/file" + std::to_string(i) + ".csv"; entries.push_back(e); }
    auto readAll = [&](std::chrono::milliseconds budget) {
        lobbyEntries = entries; lobbyFiles.clear(); lobbyReadIndex = lobbyReadBytes = 0;
        unsigned frames = 0;
        while (lobbyReadIndex < lobbyEntries.size()) { readLobbyBatch(budget); ++frames; }
        const auto digest = simDataHash(lobbyFiles);
        const auto count = lobbyFiles.size();
        lobbyEntries.clear(); lobbyFiles.clear(); lobbyReadIndex = lobbyReadBytes = 0;
        return std::make_tuple(digest, count, frames);
    };
    const auto fixed = readAll(std::chrono::milliseconds(0));        // the old 8-files-a-frame loop
    const auto budgeted = readAll(std::chrono::milliseconds(6));
    CHECK(std::get<2>(fixed) == 13);
    CHECK(std::get<1>(fixed) == 100);
    CHECK(std::get<0>(fixed) == std::get<0>(budgeted));
    CHECK(std::get<1>(fixed) == std::get<1>(budgeted));
    CHECK(std::get<2>(budgeted) <= std::get<2>(fixed));
}
void testLobbyPeerLoss() {
    vfs::setMatchData({{"data/objects/compbas.csv", {42}}}, simDataPath);
    std::vector<save::Bytes> sent;
    auto transport = std::make_unique<RecordedSession>(sent);
    transport->fault = "MP peer disconnected";
    lobbyTransport = std::move(transport);
    lobbyBegan = std::chrono::steady_clock::now();
    lobby.offered = lobby.localReady = lobby.peerReady = true;
    pumpLobby();
    CHECK(lobby.error == "MP peer disconnected");
    CHECK_FALSE(lobby.offered);
    CHECK_FALSE(lobby.localReady);
    CHECK_FALSE(lobby.peerReady);
    CHECK_FALSE(lobbyConnected());
    CHECK(vfs::openRead("data/objects/compbas.csv").layer != "match-cache");
    closeLobby();
    lobbyBegan = {};
}
void testLobbyMountFailure() {
    const auto previous = userDirectory;
    std::vector<save::Bytes> sent;
    lobbyTransport = std::make_unique<RecordedSession>(sent);
    lobbyBegan = std::chrono::steady_clock::now();
    previousUserDirectory = previous;
    userDirectory = previous / "mp-test-redirect";
    ownsUserDirectory = true;
    matchDataMounted = false;
    testMountThrows = true;
    pumpLobby();
    testMountThrows = false;
    CHECK(lobby.error == testHookText);
    CHECK_FALSE(lobbyTransport);
    CHECK_FALSE(lobbyConnected());
    CHECK_FALSE(lobbyReading);
    CHECK_FALSE(matchDataMounted);
    CHECK_FALSE(ownsUserDirectory);
    CHECK(userDirectory == previous);
    pumpLobby();
    CHECK(lobby.error == testHookText);
    CHECK_FALSE(lobbyTransport);
    CHECK(userDirectory == previous);
    closeLobby();
    lobbyBegan = {};
    userDirectory = previous;
}
void testLobbyReadFailure() {
    const auto previous = userDirectory;
    previousUserDirectory = previous;
    userDirectory = previous / "mp-test-redirect";
    ownsUserDirectory = true;
    for (unsigned i = 0; i != 20; ++i) { vfs::Entry e; e.key = "data/objects/file" + std::to_string(i) + ".csv"; lobbyEntries.push_back(e); }
    lobbyFiles.clear(); lobbyReadIndex = lobbyReadBytes = 0;
    lobbyReading = true;
    lobbyBegan = std::chrono::steady_clock::now();
    testReadThrows = true;
    pumpLobby();
    testReadThrows = false;
    CHECK(lobby.error == testHookText);
    CHECK_FALSE(lobbyReading);
    CHECK(lobbyEntries.empty());
    CHECK(lobbyFiles.empty());
    CHECK_FALSE(lobbyTransport);
    CHECK_FALSE(ownsUserDirectory);
    CHECK(userDirectory == previous);
    closeLobby();
    lobbyBegan = {};
    userDirectory = previous;
}
// Per-process scratch names: concurrent unit runs (merges, lanes) must not share a test directory.
static std::string testScratch(std::string_view name) {
    return std::string(name) + "-" + std::to_string(mc2::platform::ProcessId());
}
void testUserDirectoryLifecycle() {
    TestLatchScope latch;
    const auto previous = userDirectory;
    const auto previousExe = executable;
    const auto previousExplicit = explicitUserDirectory;
    explicitUserDirectory = false;
    const auto root = std::filesystem::current_path() / testScratch("net-directory-test");
    std::filesystem::create_directories(root);
    struct Cleanup {
        std::filesystem::path previous, exe, root, cwd;
        bool explicitDirectory;
        ~Cleanup() {
            fromLobby = false; endMission(); closeLobby();
            userDirectory = previous; executable = exe;
            explicitUserDirectory = explicitDirectory;
            std::filesystem::current_path(cwd);
            std::filesystem::remove_all(root);
        }
    } cleanup{previous, previousExe, root, std::filesystem::current_path(), previousExplicit};
    userDirectory = root / "single-player";
    executable = root / "missing-exe";
    const auto original = userDirectory;
    const auto cwd = std::filesystem::current_path();
    std::filesystem::current_path(root);
    std::vector<std::string> paths;
    for (const auto* name : {"prefs.cfg", "options.cfg", "prefs.cfg.tmp", "prefs.cfg.bak", "options.cfg.tmp", "options.cfg.bak"})
        paths.push_back(userFile(name));
    auto restored = [&] {
        CHECK(userDirectory == original);
        unsigned i = 0;
        for (const auto* name : {"prefs.cfg", "options.cfg", "prefs.cfg.tmp", "prefs.cfg.bak", "options.cfg.tmp", "options.cfg.bak"})
            CHECK(userFile(name) == paths[i++]);
    };
    auto redirect = [&] {
        prepareLobbyDirectory();
        CHECK(userDirectory != original);
    };
    SUBCASE("cancel and repeated cleanup and re-entry") {
        redirect(); closeLobby(); restored(); closeLobby(); restored();
        redirect(); closeLobby(); restored();
    }
    SUBCASE("lobby file IO is deferred and pending loads cancel or fail cleanly") {
        executable = root / "fixture.exe";
        std::ofstream(executable) << "fixture";
        openLobby(true, "invalid", "mc2_01");
        CHECK(lobby.error.empty());
        CHECK(lobbyReading);
        CHECK(lobbyReadIndex == 0);
        CHECK(lobbyFiles.empty());
        CHECK_FALSE(lobbyTransport);
        closeLobby();
        CHECK_FALSE(lobbyReading);
        CHECK(lobbyEntries.empty());
        restored();
        openLobby(true, "invalid", "mc2_01");
        pumpLobby();
        CHECK_FALSE(lobby.error.empty());
        CHECK_FALSE(lobbyReading);
        CHECK_FALSE(lobbyTransport);
        restored();
    }
    SUBCASE("replacement and both open catches") {
        redirect(); openLobby(true, "", "mc2_01");
        CHECK_FALSE(lobby.error.empty()); restored();
        // A non-directory parent forces configure to fail after assigning the redirect.
        closeLobby();
        const auto cwd = std::filesystem::current_path();
        std::filesystem::create_directories(root / "partial");
        std::filesystem::current_path(root / "partial");
        std::ofstream("mp-sessions") << "block";
        openLobby(true, "", "mc2_01");
        std::filesystem::current_path(cwd);
        CHECK_FALSE(lobby.error.empty()); restored();
    }
    SUBCASE("protocol transport and timeout failures retain reason") {
        std::vector<save::Bytes> sent;
        for (int kind = 0; kind != 3; ++kind) {
            redirect();
            auto transport = std::make_unique<RecordedSession>(sent);
            if (kind == 0) transport->incoming.push_back({0xff});
            if (kind == 1) transport->fault = "MP peer disconnected";
            lobbyTransport = std::move(transport);
            lobbyBegan = std::chrono::steady_clock::now() - std::chrono::seconds(601);
            if (kind == 2) static_cast<RecordedSession*>(lobbyTransport.get())->ready = false;
            pumpLobby();
            CHECK_FALSE(lobby.error.empty());
            if (kind == 1) CHECK(lobby.error == "MP peer disconnected");
            if (kind == 2) CHECK(lobby.error == "MP loading timeout (600 seconds)");
            restored();
            pumpLobby(); restored(); closeLobby();
        }
    }
    SUBCASE("handoff keeps isolation until actual mission teardown") {
        redirect(); const auto isolated = userDirectory;
        std::vector<save::Bytes> sent;
        lobbyTransport = std::make_unique<RecordedSession>(sent);
        lobby.started = true; lobby.mission = "mc2_01"; testJoinOptions(lobbyIdentity);
        REQUIRE(takeLobbyStart() == "mc2_01");
        CHECK(userDirectory == isolated);
        endMission(); CHECK(userDirectory == isolated);
        beginMission("mc2_01", 12345);
        CHECK(userDirectory == isolated);
        endMission(); restored(); endMission(); restored();
    }
    SUBCASE("failed startup restores immediately") {
        redirect();
        std::vector<save::Bytes> sent;
        lobbyTransport = std::make_unique<RecordedSession>(sent);
        lobby.started = true; lobby.mission = "mc2_01"; testJoinOptions(lobbyIdentity);
        REQUIRE(takeLobbyStart() == "mc2_01");
        std::filesystem::create_directory(userDirectory / "session.trace");
        CHECK_THROWS_AS(beginMission("mc2_01", 12345), SessionStopped);
        CHECK(missionOrigin() == MissionOrigin::None);
        restored();
    }
    SUBCASE("ordinary single player and explicit override") {
        beginMission("mc2_01", 12345); endMission(); restored();
        auto exe = executable.string(), option = std::string("--mp-user-dir"), directory = (root / "explicit").string();
        char* args[] = {exe.data(), option.data(), directory.data()};
        configure(3, args);
        const auto explicitDir = userDirectory;
        prepareLobbyDirectory(); CHECK(userDirectory == explicitDir);
        closeLobby(); CHECK(userDirectory == explicitDir);
        openLobby(true, "", "mc2_01"); CHECK(userDirectory == explicitDir);
        beginMission("mc2_01", 12345); endMission(); CHECK(userDirectory == explicitDir);
        CHECK_THROWS_AS(stop("explicit directory failure"), SessionStopped);
        CHECK(userDirectory == explicitDir);
    }
}
void testTerminalRow() {
    const auto previous = userDirectory;
    userDirectory = std::filesystem::temp_directory_path() / testScratch("mc2-mp-terminal-row-test");
    std::filesystem::create_directories(userDirectory);
    struct Cleanup {
        std::filesystem::path previous;
        ~Cleanup() { endMission(); std::filesystem::remove_all(userDirectory); userDirectory = previous; }
    } cleanup{previous};
    const auto rows = [] {
        trace.flush();
        std::ifstream in(userFile("session.trace")); // path-audit: loose-only (MP proof user dir)
        std::vector<std::string> out;
        for (std::string line; std::getline(in, line);) out.push_back(line);
        return out;
    };
    const auto open = [] {
        origin = MissionOrigin::CommandLine; enabled = true; missionRunning = true;
        lastHashTick = 0; terminalWritten = endRowWritten = false;
        trace.open(userFile("session.trace"), std::ios::trunc);
    };
    open();
    missionEnded(true); CHECK(rows().empty()); CHECK_FALSE(missionOver()); // No hash row yet: no T row.
    lastHashTick = 2; // As stateHashes leaves it after the H row of tick 2.
    missionEnded(false); missionEnded(true); // The second call is ignored.
    REQUIRE(rows().size() == 1);
    CHECK(rows()[0] == "T 2 Lost");
    CHECK(missionOver());
    endMission();
    CHECK(missionOver()); // The headless quit check runs after the mission is torn down.
    CHECK_FALSE(terminalWritten); CHECK(lastHashTick == 0); // Reset across missions.
    open(); lastHashTick = 1; missionEnded(true);
    REQUIRE(rows().size() == 1);
    CHECK(rows()[0] == "T 1 Won");
    endMission();
    missionEnded(true); // Not enabled: nothing is written.
    CHECK_FALSE(trace.is_open());
}
void testMissionLifecycle() {
    TestLatchScope latch;
    const auto previousDirectory = userDirectory;
    userDirectory = std::filesystem::current_path() / testScratch("net-runtime-test");
    std::filesystem::create_directories(userDirectory);
    struct Cleanup {
        std::filesystem::path previous;
        ~Cleanup() {
            endMission(); closeLobby();
            std::filesystem::remove_all(userDirectory);
            userDirectory = previous;
        }
    } cleanup{previousDirectory};
    sim::TacticalOrderQueue queue;
    unsigned callbacks = 0;
    std::vector<save::Bytes> firstSent, secondSent;
    auto launch = [&](std::vector<save::Bytes>& sent) {
        lobbyTransport = std::make_unique<RecordedSession>(sent);
        lobby.hosting = lobby.offered = lobby.localReady = lobby.peerReady = lobby.started = true;
        testJoinOptions(lobbyIdentity);
        lobby.mission = "mc2_01";
        coopOpen = true;
        REQUIRE(takeLobbyStart() == "mc2_01");
        CHECK_FALSE(lobby.started); CHECK_FALSE(lobby.offered); CHECK_FALSE(coopOpen);
        endMission(); // Destruction of the empty menu Mission must preserve the pending launch.
        REQUIRE(active());
        REQUIRE_NOTHROW(beginMission("mc2_01", 12345));
        CHECK(trace.is_open()); CHECK(trace.good());
        CHECK(missionOrigin() == MissionOrigin::Lobby);
        CHECK_FALSE(fromLobby);
    };
    auto clean = [&] {
        CHECK_FALSE(active()); CHECK_FALSE(session); CHECK_FALSE(gate); CHECK_FALSE(orderQueue);
        CHECK(delayed.empty()); CHECK_FALSE(admission); CHECK_FALSE(playerSubmit); CHECK_FALSE(targetLookup);
        CHECK(roster.empty()); CHECK(rosterWatchIds.empty()); CHECK_FALSE(missionHandshakePending);
        CHECK(lobbyPending.empty()); CHECK_FALSE(lobbyTransport); CHECK_FALSE(coopOpen);
        CHECK_FALSE(trace.is_open()); CHECK(missionOrigin() == MissionOrigin::None);
        CHECK(scripted.empty()); CHECK(nextScript == 0); CHECK(delayMs == 0); CHECK(forcedDesyncTick == 0);
    };
    launch(firstSent);
    bindQueue(queue, std::make_unique<RuntimeAdmission>(), [&](sim::OrderEnvelope) { ++callbacks; return true; },
        [&](std::uint32_t) -> std::optional<sim::ObjectRef> { ++callbacks; return {}; });
    roster = {{1, 1}}; rosterWatchIds = {77};
    const save::Bytes stale{0xde, 0xad, 0xbe, 0xef};
    delayed.push_back({std::chrono::steady_clock::now(), stale});
    lobbyPending.push_back(stale);
    gate = std::make_unique<Lockstep>(0);
    scripted.push_back({0, 0, "reject"});
    delayMs = 250; forcedDesyncTick = 42;
    REQUIRE(missionHandshakePending); REQUIRE(admission); REQUIRE(playerSubmit); REQUIRE(targetLookup);
    REQUIRE_FALSE(delayed.empty()); REQUIRE_FALSE(lobbyPending.empty());
    endMission(); clean();
    beginMission("mc2_01", 12345);
    CHECK(missionOrigin() == MissionOrigin::SinglePlayer); CHECK_FALSE(active());
    endMission(); clean();
    launch(secondSent);
    auto* recording = static_cast<RecordedSession*>(session.get());
    recording->incoming.push_back(hello(missionIdentity));
    bindQueue(queue, std::make_unique<RuntimeAdmission>(), {}, {});
    CHECK_FALSE(prepareTick(false)); // Transmits the new mission's sealed batch through the stub.
    REQUIRE(secondSent.size() >= 2);
    for (const auto& packet : secondSent) CHECK(packet != stale);
    CHECK(callbacks == 0);
    CHECK_FALSE(missionHandshakePending);
    endMission(); clean();
    // Command-line missions use the same complete cleanup without a lobby launch.
    origin = MissionOrigin::CommandLine;
    enabled = true;
    session = std::make_unique<RecordedSession>(secondSent);
    CHECK(missionOrigin() == MissionOrigin::CommandLine);
    CHECK_FALSE(missionRunning); // The durable origin, not this flag, selects teardown.
    endMission(); clean();
}
TEST_CASE("NetRuntime/match settings: the host's values run the match, the player's own come back, an options write cannot change them") {
    auto& prefs = mc2::options::runtimePreferences();
    const auto own = prefs;
    prefs.GameDifficulty = 2; prefs.useUnlimitedAmmo = false;
    adoptSettings(0, 1);
    CHECK(prefs.GameDifficulty == 0); CHECK(prefs.useUnlimitedAmmo);
    prefs.GameDifficulty = 3; prefs.useUnlimitedAmmo = false; // the options screen applied something mid-match
    enforceSettings();
    CHECK(prefs.GameDifficulty == 0); CHECK(prefs.useUnlimitedAmmo);
    adoptSettings(1, 0); // a second adoption keeps the first saved originals
    restoreSettings();
    CHECK(prefs.GameDifficulty == 2); CHECK_FALSE(prefs.useUnlimitedAmmo);
    CHECK_FALSE(savedSettings);
    restoreSettings(); // no match: nothing to restore
    CHECK(prefs.GameDifficulty == 2);
    prefs = own;
}
TEST_CASE("NetRuntime/an MP match never reads the key; solo keeps its path") {
    CHECK_FALSE(enabled);
    CHECK_FALSE(requestMovieSkip());   // the caller then ends the movie itself
    CHECK_FALSE(movieSkipAgreed());
    enabled = true;
    CHECK(requestMovieSkip());          // no barrier yet: swallowed, never reaches the camera
    CHECK_FALSE(movieSkipAgreed());
    enabled = false;
}
TEST_CASE("NetLobby/refusal is a notice until accept close or a later fault") {
    closeLobby();
    const auto logPath = std::filesystem::temp_directory_path() / testScratch("net-refusal.trace");
    trace.open(logPath, std::ios::trunc);
    struct LogCleanup {
        std::filesystem::path path;
        ~LogCleanup() { closeLobby(); trace.close(); trace.clear(); std::filesystem::remove(path); }
    } logCleanup{logPath};
    std::vector<save::Bytes> sent;
    auto transport = std::make_unique<RecordedSession>(sent);
    auto* recorded = transport.get();
    recorded->ready = false;
    recorded->refusal = {11, "A player with another game version tried to join."};
    lobbyTransport = std::move(transport);
    lobby.hosting = true;
    lobbyBegan = std::chrono::steady_clock::now();
    pumpLobby();
    CHECK(lobby.error.empty()); CHECK(lobbyTransport.get() == recorded);
    CHECK(testNotice(lobby) == recorded->refusal.reason);
    pumpLobby(); CHECK(testNotice(lobby) == recorded->refusal.reason);
    trace.flush();
    std::ifstream log(logPath);
    const std::string text((std::istreambuf_iterator<char>(log)), {});
    const auto marker = text.find("[COOP_UI] host notice ms=");
    CHECK(marker != std::string::npos);
    if (marker != std::string::npos) CHECK(text.find("[COOP_UI] host notice ms=", marker + 1) == std::string::npos);
    CHECK(text.find("handshake refused: " + recorded->refusal.reason) != std::string::npos);
    log.close();
    SUBCASE("accepted hello clears the transport record") {
        recorded->refusal = {}; recorded->ready = true;
        pumpLobby(); CHECK(testNotice(lobby).empty()); CHECK(lobbyConnected());
        pumpLobby(); CHECK(testNotice(lobby).empty());
    }
    SUBCASE("later fault clears the stale notice") {
        recorded->fault = "MP peer disconnected";
        pumpLobby(); CHECK(testNotice(lobby).empty());
        CHECK(lobby.error == "MP peer disconnected"); CHECK_FALSE(lobbyTransport);
    }
    closeLobby(); CHECK(testNotice(lobby).empty()); CHECK_FALSE(lobbyTransport);
}

TEST_CASE("NetRuntime/configured protocol reaches the lobby and ignores later environment edits") {
    closeLobby();
    const auto root = std::filesystem::temp_directory_path() / testScratch("net-protocol-configure");
    std::filesystem::create_directories(root);
    struct Cleanup {
        std::filesystem::path directory = userDirectory, exe = executable, root;
        bool explicitDirectory = explicitUserDirectory;
        ~Cleanup() {
            closeLobby(); userDirectory.clear();
            auto path = (root / "fixture.exe").string(); char* args[] = {path.data()};
            configure(1, args); // Re-read the restored environment, with no user-directory IO.
            userDirectory = directory; executable = exe; explicitUserDirectory = explicitDirectory;
            std::filesystem::remove_all(root);
        }
    } cleanup;
    cleanup.root = root;
    auto exe = (root / "fixture.exe").string(), directory = root.string();
    std::ofstream(exe) << "fixture";
    std::string userDirArg = "--mp-user-dir";
    char* args[] = {exe.data(), userDirArg.data(), directory.data()};
    // Runtime lookup keeps this regression compilable on base, where the gate does not exist.
    const std::string gateName = "MC2_MP_TEST_PROTOCOL";
    for (const auto* value : {"7", "11x", "4294967296"}) {
        gate::ScopedEnv override(gateName, value);
        CHECK_THROWS_AS(configure(3, args), std::runtime_error);
    }
    REQUIRE(enet_initialize() == 0);
    struct Deinitialize { ~Deinitialize() { enet_deinitialize(); } } deinitialize;
    for (const auto* value : {"11", ""}) {
        gate::ScopedEnv override(gateName, value);
        configure(3, args);
        // A change after configure must not change the version used to open the lobby.
        gate::ScopedEnv later(gateName, "99");
        ENetAddress address{};
        REQUIRE(enet_address_set_host_ip(&address, "127.0.0.1") == 0);
        std::unique_ptr<ENetHost, decltype(&enet_host_destroy)> raw(
            enet_host_create(&address, 1, 2, 0, 0), &enet_host_destroy);
        REQUIRE(raw);
        openLobby(false, "127.0.0.1:" + std::to_string(raw->address.port), "mc2_01");
        REQUIRE(lobby.error.empty());
        std::optional<std::uint32_t> observed;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (lobby.error.empty() && std::chrono::steady_clock::now() < deadline) {
            pumpLobby();
            ENetEvent event{};
            while (enet_host_service(raw.get(), &event, 0) > 0) {
                if (event.type == ENET_EVENT_TYPE_CONNECT) {
                    observed = event.data;
                    enet_peer_disconnect_now(event.peer, 0);
                }
                if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        REQUIRE(observed.has_value());
        CHECK(*observed == (*value ? 11u : protocolVersion));
        CHECK(lobby.error == "MP peer disconnected");
        closeLobby();
    }
}

TEST_CASE("NetRuntime/real CpuPhongRetire publication in both join paths and process latch") {
    const auto root = std::filesystem::temp_directory_path() / testScratch("net-option-identity");
    std::filesystem::create_directories(root);
    struct Cleanup {
        std::filesystem::path directory = userDirectory, exe = executable, root;
        bool explicitDirectory = explicitUserDirectory;
        std::optional<bool> latch = swapTestLatch(std::nullopt);
        mc2::options::RenderOptions options = mc2::options::current();
        ~Cleanup() {
            fromLobby = false; endMission(); closeLobby();
            userDirectory = directory; executable = exe; explicitUserDirectory = explicitDirectory;
            swapTestLatch(latch); mc2::options::publish(options); status = 0;
            std::filesystem::remove_all(root);
        }
    } cleanup;
    cleanup.root = root;
    swapTestLatch(std::nullopt);
    userDirectory = root; explicitUserDirectory = true;
    executable = root / "fixture.exe"; std::ofstream(executable) << "fixture";
    const auto publish = [](bool value) {
        auto options = mc2::options::current(); options.cpuPhongRetire = value; mc2::options::publish(options);
    };
    const auto check = [](const Identity& id, bool value) {
        const auto item = std::ranges::find(id.components, "CpuPhongRetire", &Identity::Component::name);
        REQUIRE(item != id.components.end());
        save::Digest expected{}; expected[0] = value ? 1 : 0;
        CHECK(item->digest == expected);
        CHECK(id.syncData);
    };
    SUBCASE("lobby and command line publish both values") {
        for (bool value : {false, true}) {
            swapTestLatch(std::nullopt); publish(value);
            openLobby(true, "127.0.0.1:1", "mc2_01");
            REQUIRE(lobby.error.empty()); check(lobbyIdentity, value);
            // The mounted identity retains the option even after the live preference changes.
            publish(!value);
            std::vector<save::Bytes> sent; RecordedSession stub(sent);
            useMatchData(stub, lobbyIdentity); check(lobbyIdentity, value);
            closeLobby(); publish(value);
            enabled = true; hosting = true; endpoint = "127.0.0.1:0";
            // Invalid endpoint stops immediately, after the actual command-line identity is published to CONTENT rows.
            CHECK_THROWS_AS(beginMission("mc2_01", 7), SessionStopped);
            std::ifstream file(root / "session.trace");
            std::string text((std::istreambuf_iterator<char>(file)), {});
            save::Digest expected{}; expected[0] = value ? 1 : 0;
            CHECK(text.find("CONTENT CpuPhongRetire " + digestText(expected)) != std::string::npos);
            status = 0;
        }
    }
    SUBCASE("solo first pins the simulation value for later lobbies") {
        publish(false); beginMission("mc2_01", 7); endMission(); publish(true);
        openLobby(true, "127.0.0.1:1", "mc2_01");
        REQUIRE(lobby.error.empty()); check(lobbyIdentity, false);
    }
    SUBCASE("editing the option after the lobby hello refuses mission start") {
        publish(false); openLobby(true, "127.0.0.1:1", "mc2_01");
        REQUIRE(lobby.error.empty()); lobbyReading = false;
        std::vector<save::Bytes> sent;
        lobbyTransport = std::make_unique<RecordedSession>(sent);
        lobby.started = true;
        REQUIRE(takeLobbyStart() == "mc2_01");
        publish(true);
        CHECK_THROWS_AS(beginMission("mc2_01", 7), SessionStopped);
        CHECK(sent.empty()); CHECK_FALSE(session); CHECK_FALSE(active());
        CHECK(status == 3);
    }
    SUBCASE("real published identities refuse in syncData sessions") {
        publish(false); openLobby(true, "127.0.0.1:1", "mc2_01");
        const auto own = lobbyIdentity; closeLobby();
        publish(true); openLobby(false, "127.0.0.1:1", "mc2_01");
        const auto other = lobbyIdentity; closeLobby();
        CHECK(checkHello(hello(other), own) ==
            "CpuPhongRetire differs: this PC FALSE, other PC TRUE. Set the same option on both PCs, then restart the game.");
        CHECK(checkHello(hello(own), other) ==
            "CpuPhongRetire differs: this PC TRUE, other PC FALSE. Set the same option on both PCs, then restart the game.");
        REQUIRE(enet_initialize() == 0);
        struct Deinitialize { ~Deinitialize() { enet_deinitialize(); } } deinitialize;
        ENetAddress address{};
        REQUIRE(enet_address_set_host_ip(&address, "127.0.0.1") == 0);
        auto* probe = enet_host_create(&address, 1, 2, 0, 0);
        REQUIRE(probe);
        const auto endpoint = "127.0.0.1:" + std::to_string(probe->address.port);
        enet_host_destroy(probe);
        Session host, guest;
        const SimFiles files{{"data/missions/gamesys.fit", {1, 2, 3}}};
        host.open(true, endpoint, own, files);
        guest.open(false, endpoint, other, files);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (guest.error().empty() && std::chrono::steady_clock::now() < deadline) {
            host.pump(); guest.pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(guest.error() == "CpuPhongRetire differs: this PC TRUE, other PC FALSE. Set the same option on both PCs, then restart the game.");
        CHECK(host.error().empty()); CHECK_FALSE(host.connected()); CHECK_FALSE(guest.dataReady());
    }
}

#endif
}

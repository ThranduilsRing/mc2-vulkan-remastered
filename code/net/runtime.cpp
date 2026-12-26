#include "runtime.h"
#include "internet_match.h"
#include "../../mclib/content_error.h"
#include "user_paths.h"
#ifndef MC2_NET_RUNTIME_TESTS
#include "../../mclib/file.h"
#include "../../mclib/inifile.h"
#include "../../GameOS/gameos/gos_render.h"
#include "../../GuiRuntime/PlayerFrontEnd.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#endif
#include "../../mclib/vfs.h"
#include <thread>
#include <set>
#include <algorithm>
#include <chrono>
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
#include "../Gates/render_options.h"
#ifdef MC2_NET_RUNTIME_TESTS
#include "doctest.h"
#include "Platform/Process.hpp"
#endif

namespace mc2::net {
namespace {
bool enabled = false, hosting = false;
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
// mapdata.cpp and team_los.cpp keep the value of CpuPhongRetire that they read in their first use, which differs per file (mapdata only on a
// map with a colormap), while the options screen can change it afterwards. The first mission latches the value here; once the option differs
// from it, no copy can be trusted, so this PC refuses to host or join until the game restarts. Main thread only.
std::optional<bool> simPhongRetire;
bool phongRetireInUse() { return simPhongRetire ? *simPhongRetire : mc2::options::current().cpuPhongRetire; }
// Sticky: a solo mission run while the option differed may have let mapdata latch the other value, so changing it back does not help.
bool phongTainted = false;
bool phongChangedSinceStart() {
    if (simPhongRetire && *simPhongRetire != mc2::options::current().cpuPhongRetire) phongTainted = true;
    return phongTainted;
}
constexpr const char* phongChangedText = "CpuPhongRetire was changed while the game was running; restart the game";
// Everything this PC says about itself, for both ways of joining.
Identity localIdentity(const save::Digest& code, std::string_view mission) {
    Identity identity{code, {}, std::string(mission), 0};
    identity.syncData = true;
    identity.roster = rosterTargetCount;
    identity.difficulty = static_cast<std::uint32_t>(std::clamp<long>(mc2::options::runtimePreferences().GameDifficulty, 0, maxDifficulty));
    identity.unlimitedAmmo = mc2::options::runtimePreferences().useUnlimitedAmmo ? 1u : 0u;
    setCpuPhongRetire(identity, phongRetireInUse());
    return identity;
}
std::uint32_t protocolNumber = protocolVersion;   // another number only from the `protocol` row of a proof's orders.txt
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
enum class LobbyOpenKind { Lan, InternetHost, InternetGuest };
LobbyOpenKind lobbyOpenKind = LobbyOpenKind::Lan;
enum class InternetPending { None, Host, JoinCode, JoinId };
InternetPending internetPending = InternetPending::None;
bool internetPendingOnlyWithCode = true;
std::string internetPendingMission, internetPendingCode, internetPendingId;
bool internetBrowseWanted = false;
std::unique_ptr<LobbyClient> internetClient;
std::unique_ptr<LobbyClientInternet> internetLobbyAdapter;
std::unique_ptr<SessionInternet> internetSessionAdapter;
std::unique_ptr<InternetMatch> internetMatch;
std::unique_ptr<InternetGames> internetGames;
std::string internetError;
std::uint64_t clockMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
std::string digestHex16(const save::Digest& digest) { return digestText(digest).substr(0, 16); }
std::string localBuildId() {
    try { return digestHex16(simCodeHash()); } catch (...) { return std::string(16, '0'); }
}
std::string localModsId() {
#ifdef MC2_NET_RUNTIME_TESTS
    return std::string(16, '0');
#else
    std::string key = PlayerFrontEnd::activeModId();
    key += '\n';
    key += PlayerFrontEnd::activeModDeps();
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(key.data());
    return digestHex16(save::sha256(std::span<const std::uint8_t>(bytes, key.size())));
#endif
}
std::string lobbyPlayerName() {
    const auto& name = mc2::options::runtimePreferences().playerName[0];
    return internetPlayerName(std::string_view(name, std::char_traits<char>::length(name)));
}
struct InternetQuitCleanup {
    ~InternetQuitCleanup() {
        if (internetMatch) internetMatch->cancel();
    }
} internetQuitCleanup;
void ensureInternetClient() {
    if (internetClient) return;
    internetClient = std::make_unique<LobbyClient>();
    internetLobbyAdapter = std::make_unique<LobbyClientInternet>(*internetClient);
}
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
std::vector<StartUnit> startingUnits;
std::ofstream trace;
sim::TacticalOrderQueue* orderQueue = nullptr;
std::unique_ptr<sim::OrderAdmissionValidator> admission;
PlayerSubmit playerSubmit;
TargetLookup targetLookup;
std::chrono::steady_clock::time_point began;
std::chrono::steady_clock::time_point lastProgress;
struct ScriptOrder { sim::Tick tick; std::uint32_t mover; std::string verb; float x = 0, y = 0; std::uint32_t target = 0; };
std::vector<ScriptOrder> scripted;
GroupLookup groupLookup;
UnitLookup unitLookup;
std::size_t nextScript = 0;
std::uint64_t forcedDesyncTick = 0;
std::uint64_t lastHashTick = 0;
bool terminalWritten = false;
std::string lastObjectiveRow;
bool endRowWritten = false;   // the agreed end is over; survives endMission(): the headless quit check runs after the mission is torn down
EndMission endCallback;
std::chrono::steady_clock::time_point endBegan;
std::string traceName = "session.trace";   // a second lobby match in the same --mp-user-dir writes session-2.trace
std::uint32_t delayMs = 0;
// `<step> 0 delay <ms>` rows (test shim): from that completed step on, this game's packets leave <ms> later.
struct DelayStep { sim::Tick tick; std::uint32_t ms; };
std::vector<DelayStep> delaySteps;
std::size_t nextDelay = 0;
struct DelayedPacket { std::chrono::steady_clock::time_point due; save::Bytes bytes; };
std::deque<DelayedPacket> delayed;
void clearMatchData();
std::optional<StopNotice> stopNotice;   // outside LobbyState: endMission() clears that
// Origin, close code and trace path have to be read before endMission() clears them.
void recordStop(StopReason reason) {
    std::error_code ec;
    auto log = std::filesystem::absolute(userFile(traceName), ec);
    const auto text = log.make_preferred().u8string();
    stopNotice = StopNotice{reason, std::string(text.begin(), text.end()), std::chrono::steady_clock::now()};
}
[[noreturn]] void fail(std::string_view reason) {
    std::fprintf(stderr, "Multiplayer stopped: %.*s\n", static_cast<int>(reason.size()), reason.data());
    if (trace) { trace << "STOP " << reason << '\n' << std::flush; }
    std::fflush(nullptr);
    const bool lobbyMatch = origin == MissionOrigin::Lobby;
    const auto why = stopReason(reason, session ? session->peerCloseCode() : Session::closeLost);
    if (session) session->closeWith(why == StopReason::Desync ? Session::closeDesync : Session::closeFault);
    if (lobbyMatch) recordStop(why);
    fromLobby = false;
    endMission();
    restoreUserDirectory();
    if (!lobbyMatch) status = 3;   // None included: a --host/--join run can stop before beginMission names the origin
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
        if (total > maxSimDataBytes || files.size() >= maxSimFiles) fail("simulation data exceeds transfer limit");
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
    if (size > save::maxFileBytes || total > maxSimDataBytes || files.size() >= maxSimFiles)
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
// False when the data is not ready any more (a visitor left after the transfer): nothing was mounted, wait for the next.
bool useMatchData(Session& transport, Identity& identity) {
#ifndef MC2_NET_RUNTIME_TESTS
    // The host content hash was authenticated by the transfer's final manifest.
    const auto content = transport.tryMountMatchData();
    if (!content) return false;
    identity.content = *content;
    const auto phong = cpuPhongRetire(identity);
    identity.components = {{"simulation-data", identity.content}};
    if (phong) setCpuPhongRetire(identity, *phong);
    matchDataMounted = true;
#else
    (void)transport; (void)identity;
    if (testMountThrows) throw std::runtime_error(testHookText);
#endif
    return true;
}
// A --host/--join run has no lobby window: the refusal goes to the log and the trace, once each.
std::uint32_t refusalsReported = 0;
void reportRefusal() {
    const auto refusal = session->lastRefusal();
    if (!refusal || refusal->count == refusalsReported) return;
    refusalsReported = refusal->count;
    std::fprintf(stderr, "Multiplayer: handshake refused: %s\n", refusal->text.c_str());
    trace << "REFUSED handshake refused: " << refusal->text << '\n' << std::flush;
}
void flushOutgoing() {
    const auto now = std::chrono::steady_clock::now();
    for (auto& packet : gate->takeOutgoing()) delayed.push_back({now + std::chrono::milliseconds(delayMs), std::move(packet)});
    while (!delayed.empty() && delayed.front().due <= now) {
        session->send(delayed.front().bytes);
        delayed.pop_front();
    }
}
// Only a protocol fault or a difference stops here. A lost link stops in prepareTick, and only when the next step is not held:
// the step this game already holds is run first (its hash row and the end come after it).
void checkError() {
    if (!gate->error().empty()) {
        // Deliver our final hash and end even when the test shim is holding outgoing traffic: the other game reports the same fault.
        while (!delayed.empty()) { session->send(delayed.front().bytes); delayed.pop_front(); }
        if (const auto& d = gate->divergence()) {
            trace << "[MP_DESYNC] tick=" << d->tick << " local=";
            for (const auto h : d->local) trace << std::hex << h << ' ';
            trace << "remote=";
            for (const auto h : d->remote) trace << std::hex << h << ' ';
            trace << std::dec << '\n' << std::flush;
            std::fprintf(stderr, "Multiplayer desync: tick=%llu trace=%s\n",
                static_cast<unsigned long long>(d->tick), userFile(traceName).c_str());
        }
        fail(gate->error());
    }
}
void applyDelaySteps() {
    while (nextDelay < delaySteps.size() && delaySteps[nextDelay].tick <= gate->completed()) {
        delayMs = delaySteps[nextDelay++].ms;
        trace << "DELAY after=" << gate->completed() << " ms=" << delayMs << '\n' << std::flush;
    }
}
// runEnd: the next step starts in this call. An `end` row (and every row after it) waits for that, so both games end the mission
// before the same step.
void scriptOrders(bool runEnd) {
    while (nextScript < scripted.size() && scripted[nextScript].tick <= gate->completed()) {
        if (scripted[nextScript].verb == "end" && !runEnd) break;
        const auto& row = scripted[nextScript++];
        if (row.verb == "end") {
            if (!endCallback) fail("script end callback unavailable");
            const auto outcome = static_cast<Outcome>(row.target);
            trace << "END_REQUEST after=" << gate->completed() << " outcome=" << outcomeText(outcome) << '\n' << std::flush;
            endCallback(outcome);
            continue;
        }
        // The link is gone: the held step still runs, but no new order can leave this game (submitLocal refuses).
        if (!session->error().empty()) continue;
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
        if (row.verb == "ownmove" || row.verb == "rejectother") {   // orders that need no unit list: the units come from the game
            if (!unitLookup) fail("script unit lookup unavailable");
            const auto units = unitLookup();
            std::size_t sent = 0;
            for (std::size_t i = 0; i < roster.size(); ++i) {
                const bool mine = owns(roster[i], localSlot());
                if (row.verb == "ownmove" ? !(mine && i < units.size() && units[i].usable) : mine) continue;
                sim::OrderEnvelope o;
                o.recipients = {roster[i]};
                o.payload.origin = sim::OrderOrigin::Player;
                if (row.verb == "ownmove") {
                    o.payload.kind = sim::OrderKind::MoveToPoint;
                    auto& move = o.payload.move.emplace();
                    move.wayPath.points = {{units[i].x + row.x, units[i].y + row.y, 0}};
                    move.wayPath.mode = {sim::TravelMode::Slow};
                    if (!submitScriptOrder(std::move(o), playerSubmit)) fail("script own move could not enter mission order path");
                    ++sent;
                    continue;
                }
                o.payload.kind = sim::OrderKind::Stop;
                if (submitScriptOrder(std::move(o), playerSubmit)) fail("ownership rejection fixture failed");
                trace << "OWNERSHIP slot=" << localSlot() << " mover=" << i << " rejected\n" << std::flush;
                sent = 1;
                break;
            }
            if (row.verb == "ownmove") trace << "OWNMOVE slot=" << localSlot() << " after=" << gate->completed() << " units=" << sent << '\n' << std::flush;
            else if (!sent) trace << "REJECTOTHER slot=" << localSlot() << " no such unit\n" << std::flush;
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
namespace {
// The proof fixture orders.txt of this peer's folder; read at start (a bad row stops before any play) and again for every match.
void readOrders() {
    scripted.clear(); delaySteps.clear();
    nextScript = nextDelay = 0;
    forcedDesyncTick = delayMs = 0;
    if (!std::filesystem::exists(userFile("orders.txt"))) return;
    std::ifstream file(userFile("orders.txt"));  // path-audit: loose-only (MP proof user dir)
    if (!file) throw std::runtime_error("cannot open MP orders fixture");
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream input(line);
        ScriptOrder row{};
        if (!(input >> row.tick >> row.mover >> row.verb)) throw std::runtime_error("invalid MP script row");
        if (row.verb == "desync") { forcedDesyncTick = row.tick; continue; }
        if (row.verb == "protocol") {
            if (!(input >> protocolNumber) || protocolNumber < firstVersionCode) throw std::runtime_error("MP test protocol must be 8 or more");
            continue;
        }
        if (row.verb == "delay") {
            std::uint32_t ms = 0;
            if (!(input >> ms) || ms > 250) throw std::runtime_error("MP shim delay must be 0..250 ms");
            delaySteps.push_back({row.tick, ms});
            continue;
        }
        if (row.verb == "end") {
            std::string outcome;
            if (!(input >> outcome) || (outcome != "win" && outcome != "loss" && outcome != "draw"))
                throw std::runtime_error("invalid MP script end (tick 0 end win|loss|draw)");
            row.target = static_cast<std::uint32_t>(outcome == "win" ? Outcome::Won : outcome == "loss" ? Outcome::Lost : Outcome::Draw);
        }
        if ((row.verb != "end" && row.verb != "move" && row.verb != "skip" && row.verb != "stop" && row.verb != "reject" && row.verb != "attack" && row.verb != "hunt" && row.verb != "gmove" && row.verb != "ownmove" && row.verb != "rejectother") ||
            ((row.verb == "move" || row.verb == "gmove" || row.verb == "ownmove") && !(input >> row.x >> row.y)) ||
            ((row.verb == "attack" || row.verb == "hunt") && !(input >> row.target)) || (!scripted.empty() && row.tick < scripted.back().tick))
            throw std::runtime_error("invalid MP script (tick mover move x y | skip | stop | ownmove dx dy | rejectother | attack target-part | hunt target-part | end win|loss|draw)");
        scripted.push_back(row);
    }
    // Delay rows keep their own order (a fixture may write them anywhere); they apply from their step on.
    std::ranges::stable_sort(delaySteps, {}, &DelayStep::tick);
}
}
void configure(int argc, char** argv) {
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
    readOrders();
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
    startingUnits.clear();
    missionIdentity = lobbyIdentity = {};
    missionHandshakePending = fromLobby = false;
    closeLobby();
    lobbyBegan = began = lastProgress = {};
    scripted.clear(); groupLookup = nullptr; unitLookup = nullptr;
    nextScript = forcedDesyncTick = delayMs = 0;
    delaySteps.clear(); nextDelay = 0;
    protocolNumber = protocolVersion;
    lastHashTick = 0; terminalWritten = false; lastObjectiveRow.clear();
    skipAgreedNow = false; endCallback = {}; endBegan = {};
    if (trace.is_open()) trace.close();
    trace.clear();
    coopOpen = missionRunning = false;
    origin = MissionOrigin::None;
}
void closeLobby() {
    if (internetMatch) {
        internetMatch->cancel();
        internetMatch.reset();
    }
    internetSessionAdapter.reset();
    if (internetGames) {
        internetGames->stop();
        internetGames.reset();
    }
    if (internetClient) {   // let a queued close reach the service, bounded
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        while (internetClient->busy() && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    internetLobbyAdapter.reset();
    internetClient.reset();
    internetPending = InternetPending::None;
    internetPendingMission.clear();
    internetPendingCode.clear();
    internetPendingId.clear();
    internetError.clear();
    lobbyOpenKind = LobbyOpenKind::Lan;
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
const char* const restartText = "Restart the game and open Multiplayer before you load a campaign.";
// A mount too big for the lobby (a campaign's layers stay mounted) gets one plain sentence, not a raw limit text.
std::string lobbyReadText(const char* what) {
    const std::string_view text(what);
    return text.find("exceeds") != text.npos || text.find("oversized") != text.npos ? std::string(restartText) : std::string(text);
}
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
    } else {
        // --mp-user-dir keeps one folder for the whole process, and endMission() dropped the last match's rows: read them again.
        scripted.clear();
        nextScript = forcedDesyncTick = delayMs = 0;
        readOrders();
    }
}
}
void openLobby(bool host, std::string_view address, std::string_view mission) {
    closeLobby();
    lobbyOpenKind = LobbyOpenKind::Lan;
    lobby.hosting = host;
    lobby.mission = mission;
    try {
        if (enabled) throw std::runtime_error("MP mission already active");
        if (phongChangedSinceStart()) throw std::runtime_error(phongChangedText);
        prepareLobbyDirectory();
        lobbyIdentity = localIdentity(executableHash(), "lobby");
        lobbyEntries = simEntries();
        if (lobbyEntries.empty()) fail("simulation manifest is empty");
        endpoint = address;
        lobbyReading = true;
        lobbyBegan = std::chrono::steady_clock::now();
    } catch (const std::exception& error) { lobby.error = lobbyReadText(error.what()); }
    catch (const SessionStopped&) { lobby.error = restartText; status = 0; }
    if (!lobby.error.empty()) {
        lobbyTransport.reset();
        restoreUserDirectory();
    }
}
namespace {
void beginInternetRead(InternetPending kind, bool host, std::string_view mission, std::string_view code, std::string_view id, bool onlyWithCode) {
    closeLobby();
    internetPending = kind;
    internetPendingMission = std::string(mission);
    internetPendingCode = std::string(code);
    internetPendingId = std::string(id);
    internetPendingOnlyWithCode = onlyWithCode;
    lobbyOpenKind = host ? LobbyOpenKind::InternetHost : LobbyOpenKind::InternetGuest;
    lobby.hosting = host;
    lobby.mission = internetPendingMission;
    internetError.clear();
    try {
        if (enabled) throw std::runtime_error("MP mission already active");
        if (phongChangedSinceStart()) throw std::runtime_error(phongChangedText);
        prepareLobbyDirectory();
        lobbyIdentity = localIdentity(executableHash(), "lobby");
        lobbyEntries = simEntries();
        if (lobbyEntries.empty()) fail("simulation manifest is empty");
        lobbyReading = true;
        lobbyBegan = std::chrono::steady_clock::now();
    } catch (const std::exception& error) { internetError = lobbyReadText(error.what()); }
    catch (const SessionStopped&) { internetError = restartText; status = 0; }
    if (!internetError.empty()) {
        internetPending = InternetPending::None;
        lobbyOpenKind = LobbyOpenKind::Lan;
        lobbyTransport.reset();
        restoreUserDirectory();
    }
}
}
void internetBrowse(bool open) {
    internetBrowseWanted = open;
    if (!open && internetGames) {
        internetGames->stop();
        internetGames.reset();
    }
}
void internetRefresh() {
    if (lobbyServiceAddress().empty()) return;
    const auto now = clockMs();
    if (internetGames) { internetGames->refresh(now); return; }
    if (!internetBrowseWanted || internetPending != InternetPending::None || internetMatch) return;
    ensureInternetClient();
    internetGames = std::make_unique<InternetGames>(*internetLobbyAdapter, protocolNumber, localBuildId(), localModsId());
    internetGames->start(now);
}
void internetHost(std::string_view mission, bool onlyWithCode) {
    beginInternetRead(InternetPending::Host, true, mission, {}, {}, onlyWithCode);
}
void internetJoinCode(std::string_view code) {
    beginInternetRead(InternetPending::JoinCode, false, "mc2_01", code, {}, true);
}
void internetJoinGame(std::string_view id) {
    beginInternetRead(InternetPending::JoinId, false, "mc2_01", {}, id, true);
}
void internetCancel() { closeLobby(); }
InternetView internetView() {
    InternetView view;
    view.service = !lobbyServiceAddress().empty();
    view.browsing = internetBrowseWanted;
    if (internetGames) {
        view.listError = internetGames->error();
        for (const auto& row : internetGames->rows())
            view.games.push_back({row.id, row.name, row.mission, row.stateText, row.joinable});
    }
    if (internetPending != InternetPending::None) {
        view.active = true;
        view.hosting = lobbyOpenKind == LobbyOpenKind::InternetHost;
        view.onlyWithCode = internetPendingOnlyWithCode;
        view.waiting = true;
        view.status = "Preparing the game data ...";
    }
    if (internetMatch) {
        view.active = internetMatch->active();
        view.hosting = internetMatch->hosts();
        view.onlyWithCode = internetMatch->onlyWithCode();
        view.waiting = internetMatch->waiting();
        view.reached = internetMatch->reached();
        view.code = internetMatch->code();
        view.hasCode = !view.code.empty();
        view.status = internetMatch->statusText();
        view.error = internetMatch->error();
        view.notice = internetMatch->notice();
    }
    if (!internetError.empty() && view.error.empty()) view.error = internetError;
    return view;
}
void tickInternet(std::uint64_t now) {
    if (internetGames) internetGames->tick(now);
    if (internetMatch) internetMatch->tick(now);
    if (internetBrowseWanted && !internetGames && !internetMatch && internetPending == InternetPending::None &&
        !lobbyServiceAddress().empty()) {
        ensureInternetClient();
        internetGames = std::make_unique<InternetGames>(*internetLobbyAdapter, protocolNumber, localBuildId(), localModsId());
        internetGames->start(now);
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
void stopInternetForError(const std::string& reason) {
    std::string text = reason;
    if (internetMatch && !internetMatch->error().empty()) text = internetMatch->error();
    else text = internetSessionErrorText(reason);
    if (internetMatch) {
        internetMatch->cancel();
        internetMatch.reset();
    }
    internetSessionAdapter.reset();
    if (internetGames) {
        internetGames->stop();
        internetGames.reset();
    }
    internetPending = InternetPending::None;
    internetError = text;
    lobbyOpenKind = LobbyOpenKind::Lan;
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
                lobbyTransport = std::make_unique<Session>();
                lobbyTransport->useProtocol(protocolNumber);
                if (lobbyOpenKind == LobbyOpenKind::Lan) {
                    lobbyTransport->open(lobby.hosting, endpoint, lobbyIdentity, std::move(lobbyFiles), matchCacheBase());
                } else {
                    ensureInternetClient();
                    internetSessionAdapter = std::make_unique<SessionInternet>(*lobbyTransport);
                    internetMatch = std::make_unique<InternetMatch>(*internetSessionAdapter, *internetLobbyAdapter);
                    InternetMatchSetup setup;
                    setup.bindEndpoint = internetBindEndpoint(lobby.hosting, lobbyServiceAddress());
                    setup.identity = lobbyIdentity;
                    setup.files = std::move(lobbyFiles);
                    setup.cacheBase = matchCacheBase();
                    setup.proto = protocolNumber;
                    setup.build = localBuildId();
                    setup.mods = localModsId();
                    setup.name = lobbyPlayerName();
                    setup.mission = lobby.mission;
                    setup.title = lobby.mission;
                    setup.localIps = lanAddresses();
                    setup.stunServers = internetStunServers();
                    setup.routerPort = true;
                    const auto now = clockMs();
                    const auto pending = internetPending;
                    internetPending = InternetPending::None;
                    if (pending == InternetPending::Host)
                        internetMatch->host(now, std::move(setup), internetPendingOnlyWithCode);
                    else if (pending == InternetPending::JoinCode)
                        internetMatch->joinCode(now, std::move(setup), internetPendingCode);
                    else
                        internetMatch->joinId(now, std::move(setup), internetPendingId);
                    internetPendingCode.clear();
                    internetPendingId.clear();
                }
                lobby.opened = true;
                lobbyReading = false;
                lobbyEntries.clear();
            }
        } catch (const std::exception& error) { lobby.error = lobbyReadText(error.what()); }
        catch (const SessionStopped&) { lobby.error = restartText; status = 0; }
        if (!lobby.error.empty()) {
            const bool internetFailure = lobbyOpenKind != LobbyOpenKind::Lan || internetMatch || internetPending != InternetPending::None;
            if (internetFailure) {
                stopInternetForError(lobby.error);
                lobby.error.clear();
            }
            lobbyReading = false; lobbyEntries.clear(); lobbyFiles.clear();
            lobbyTransport.reset(); restoreUserDirectory();
        }
    }
    tickInternet(clockMs());
    if (!lobbyTransport || lobby.started) return;
    if (!matchDataMounted && lobbyDataReady(*lobbyTransport)) {
        // mountMatchData re-hashes the cache and throws when a file changed: a lobby error, not an uncaught exception.
        try { useMatchData(*lobbyTransport, lobbyIdentity); }
        catch (const std::exception& error) {
            const bool internetFailure = lobbyOpenKind != LobbyOpenKind::Lan || internetMatch;
            if (internetFailure) {
                stopInternetForError(error.what());
            } else {
                lobby.error = error.what();
            }
            lobbyTransport.reset(); restoreUserDirectory();
            return;
        }
    }
    for (const auto& packet : lobbyTransport->pump()) {
        if (lobby.started) lobbyPending.push_back(packet);
        else lobby.receive(packet);
    }
    const auto refusal = lobbyTransport->lastRefusal();
    if (!lobbyTransport->error().empty()) {
        lobby.refused = !lobby.hosting && refusal;
        lobby.error = lobby.refused ? refusal->text : lobbyTransport->error();
    }
    // Not lobby.error, which closes the lobby. Empty again once a player was accepted.
    lobby.notice = lobby.hosting && refusal ? refusal->text : std::string();
    if (refusal) lobby.notices = refusal->count;
    if (lobbyConnected() && lobby.hosting && !lobby.offered) lobbyTransport->send(lobby.offer());
    if (lobby.hosting && lobbyTransport->transportClosed()) lobbyBegan = std::chrono::steady_clock::now();   // the limit counts from the guest's arrival
    if (lobby.error.empty() && !lobbyConnected() && std::chrono::steady_clock::now() - lobbyBegan >= std::chrono::seconds(600))
        lobby.error = "MP loading timeout (600 seconds)";
    if (!lobby.error.empty()) {
        const bool internetFailure = lobbyOpenKind != LobbyOpenKind::Lan || internetMatch || internetPending != InternetPending::None;
        if (internetFailure) {
            stopInternetForError(lobby.error);
            lobby.error.clear();
        }
        lobby.offered = lobby.localReady = lobby.peerReady = lobby.started = lobby.opened = false;
        lobby.notice.clear();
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
    if (internetMatch || internetPending != InternetPending::None) {
        if (internetMatch) {
            internetMatch->cancel();
            internetMatch.reset();
        }
        internetSessionAdapter.reset();
        if (internetGames) {
            internetGames->stop();
            internetGames.reset();
        }
        if (internetClient) {
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
            while (internetClient->busy() && std::chrono::steady_clock::now() < until)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        internetLobbyAdapter.reset();
        internetClient.reset();
        internetPending = InternetPending::None;
        internetError.clear();
        lobbyOpenKind = LobbyOpenKind::Lan;
    }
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
StopReason stopReason(std::string_view error, std::uint32_t peerCloseCode) {
    if (error.starts_with("MP_DESYNC") || error.starts_with("MP terminal step or outcome")) return StopReason::Desync;
    if (error.starts_with("protocol version mismatch") || error.starts_with("simulation code version mismatch")) return StopReason::Version;
    if (error != "MP peer disconnected") return StopReason::Fault;
    switch (peerCloseCode) {
    case Session::closeLost: return StopReason::Lost;
    case Session::closeLeft: return StopReason::Left;
    case Session::closeDesync: return StopReason::Desync;   // the other side saw the difference first; its last hash may still be unread here
    default: return StopReason::Fault;
    }
}
const char* stopReasonId(StopReason reason) {
    switch (reason) {
    case StopReason::Lost: return "lost";
    case StopReason::Left: return "left";
    case StopReason::Desync: return "desync";
    case StopReason::Version: return "version";
    case StopReason::Self: return "self";
    case StopReason::Fault: break;
    }
    return "fault";
}
std::string stopSentence(const StopNotice& notice) {
    switch (notice.reason) {
    case StopReason::Lost: return "The connection to the other player was lost.";
    case StopReason::Left: return "The other player left the match.";
    case StopReason::Desync: return "The two games no longer matched, so the match was stopped. Details: " + notice.log;
    case StopReason::Version: return "The two players have different versions of the game.";
    case StopReason::Self: return {};
    case StopReason::Fault: break;
    }
    return "The match was stopped by a problem. Details: " + notice.log;
}
std::optional<StopNotice> takeStopNotice() { return std::exchange(stopNotice, std::nullopt); }
[[noreturn]] void leaveMatch() {
    if (trace) trace << "LEAVE slot=" << localSlot() << '\n' << std::flush;
    if (session) session->closeWith(Session::closeLeft);
    if (origin == MissionOrigin::Lobby) recordStop(StopReason::Self);
    fromLobby = false;
    endMission();
    throw SessionStopped{};
}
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
    simPhongRetire = phongRetireInUse();   // solo too: the first mission decides for the whole process
    phongChangedSinceStart();              // solo too: mapdata may latch the changed value in this mission
    // A solo mission after a match does not inherit the headless end latch.
    if (!enabled) { origin = MissionOrigin::SinglePlayer; missionRunning = true; endRowWritten = false; return; }
    if (missionRunning) fail("MP mission already active");
    missionRunning = true;
    lastHashTick = 0; terminalWritten = endRowWritten = false; lastObjectiveRow.clear();
    if (!fromLobby) origin = MissionOrigin::CommandLine;
    // One overall rendezvous cap, including local cold loading and identity work.
    began = lastProgress = std::chrono::steady_clock::now();
    if (session && !fromLobby) fail("MP mission replacement is not supported");
    // Every lobby match of one folder keeps its own trace: the first is session.trace (what the proof readers know), then session-2.trace...
    traceName = "session.trace";
    for (unsigned number = 2; fromLobby && std::filesystem::is_regular_file(userFile(traceName)); ++number)
        traceName = "session-" + std::to_string(number) + ".trace";
    trace.open(userFile(traceName), std::ios::trunc);
    if (!trace) fail("cannot open MP trace");
    if (phongChangedSinceStart()) fail(phongChangedText);
    // orders.txt is read for every match: the first match's end cleared the rows.
    try { readOrders(); } catch (const std::exception& error) { fail(error.what()); }
    // The lobby identity already carries the values this peer had when it opened.
    Identity identity = fromLobby ? lobbyIdentity : localIdentity(executableHash(), mission);
    identity.mission = mission;
    identity.seed = seed;
    identity.roster = rosterTargetCount; // both peers must top up the same roster (checkHello refuses a mismatch)
    // Changed between the lobby and this mission: the second hello refuses it by name instead of playing on two different grounds.
    setCpuPhongRetire(identity, *simPhongRetire);
    SimFiles files;
    if (!fromLobby) {
        files = readSimFiles();
        identity.content = simDataHash(files);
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
        session->send(hello(identity, protocolNumber));
        fromLobby = false;
    } else {
        session = std::make_unique<Session>();
        session->useProtocol(protocolNumber);
        refusalsReported = 0;
        try { session->open(hosting, endpoint, identity, std::move(files), matchCacheBase()); }
        catch (const std::exception& error) { fail(error.what()); }
        session->missionLoading(true);
        trace << "LISTENING\n" << std::flush;
#ifndef MC2_NET_RUNTIME_TESTS
        for (bool mounted = false; !mounted;) {
            while (!session->dataReady()) {
                graphics::pump_loading_events();
                reportRefusal();
                if (!session->error().empty()) { reportRefusal(); fail(session->error()); }
                if (std::chrono::steady_clock::now() - began >= std::chrono::seconds(600))
                    fail("simulation data sync timeout (600 seconds)");
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            try { mounted = useMatchData(*session, identity); }   // false: the visitor left meanwhile, wait for the next
            catch (const std::exception& error) { fail(error.what()); }   // a changed match cache stops the match like open() above
        }
        trace << "SIM_DATA verified=" << digestText(identity.content) << '\n' << std::flush;
        applyMatchSettings(identity, *session);
        trace << "SETTINGS difficulty=" << matchDifficulty << " unlimited_ammo=" << matchUnlimitedAmmo << '\n' << std::flush;
#endif
    }
    std::fprintf(stderr, "Multiplayer: slot=%u mission=%s seed=%u awaiting peer\n", localSlot(), identity.mission.c_str(), seed);
}
std::uint32_t rosterTarget() { return rosterTargetCount; }
void setGroupLookup(GroupLookup lookup) { groupLookup = std::move(lookup); }
void setUnitLookup(UnitLookup lookup) { unitLookup = std::move(lookup); }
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
void setStartUnits(std::vector<StartUnit> units) { startingUnits = std::move(units); }
const std::vector<StartUnit>& startUnits() { return startingUnits; }
void startUnitRemoved(std::uint32_t watchId, bool down, int kills) {
    if (const auto found = std::ranges::find(startingUnits, watchId, &StartUnit::watchId); found != startingUnits.end())
        found->removed = true, found->removedDown = down, found->removedKills = kills;
}
std::uint32_t unitSlot(std::uint32_t watchId) {
    const auto found = std::ranges::find(rosterWatchIds, watchId);
    return moverOwner(static_cast<std::uint32_t>(found - rosterWatchIds.begin()), static_cast<std::uint32_t>(rosterWatchIds.size()), found != rosterWatchIds.end());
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
            const auto error = checkHello(packet, missionIdentity, nullptr, protocolNumber);
            if (!error.empty()) fail(error);
            missionHandshakePending = false;
        } else {
            if (!gate) {
                if (!session->connected()) {
                    // connected() is also false once the session failed: then its own reason counts, not the barrier.
                    if (!session->error().empty()) fail(session->error());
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
    if (gate && !session->error().empty()) {
        // The link is gone. Take what reached this game before it went, then stop only if the next step is not held:
        // the other game ending first must not cut off the step this one already has.
        for (const auto& packet : session->pump()) if (!LobbyState::isPacket(packet)) gate->receive(packet);
        if (!gate->ready()) gate->stop(session->error());
    }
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
    applyDelaySteps();
    scriptOrders(due && gate->ready());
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
    if (unitLookup && (tick == 1 || tick % 300 == 0)) {   // one row per unit at the start and every 300 steps: both games write the same rows
        const auto units = unitLookup();
        std::string selected;
        for (std::size_t i = 0; i < units.size() && i < roster.size(); ++i) {
            trace << "UNIT " << tick << ' ' << i << " part=" << units[i].part << " kind=" << (units[i].mech ? "mech" : "vehicle")
                << " owner=" << (owns(roster[i], 1) ? 1 : 0) << " usable=" << (units[i].usable ? 1 : 0)
                << " pos=" << std::fixed << std::setprecision(1) << units[i].x << ',' << units[i].y << std::defaultfloat << '\n';
            if (units[i].selected) selected += (selected.empty() ? "" : ",") + std::to_string(i);
        }
        if (tick == 1) trace << "SELECTED slot=" << localSlot() << " units=" << (selected.empty() ? "none" : selected) << '\n';
        trace << std::flush;
    }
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
void setEndMission(EndMission callback) { endCallback = std::move(callback); }
void missionEnded(Outcome outcome) {
    if (!enabled || !trace.is_open() || terminalWritten || lastHashTick == 0) return;
    terminalWritten = true;
    endBegan = std::chrono::steady_clock::now();
    trace << "T " << lastHashTick << ' ' << outcomeText(outcome) << '\n' << std::flush;
    if (gate && session) { gate->finishMission(outcome); flushOutgoing(); checkError(); }
    else endRowWritten = true;   // no other game to wait for
}
bool pumpMissionEnd() {
    if (!terminalWritten) return true;   // nothing to agree on (no T row could be written): the result is not held back
    if (endRowWritten) return true;
    for (const auto& packet : session->pump()) if (!LobbyState::isPacket(packet)) gate->receive(packet);
    flushOutgoing();
    checkError();   // a different last hash or outcome stops this game too
    const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - endBegan).count();
    if (endWaitDone(gate->endAgreed() && delayed.empty(), !session->error().empty(), static_cast<std::uint64_t>(age))) {
        // A timeout or a lost link must not drop the tail the proof delay still holds.
        while (!delayed.empty()) { session->send(delayed.front().bytes); delayed.pop_front(); }
        endRowWritten = true;
        trace << "END agreed=" << (gate->endAgreed() ? 1 : 0) << " link=" << (session->error().empty() ? "open" : "lost")
              << " wait_ms=" << age << '\n' << std::flush;
    }
    return endRowWritten;
}
#ifdef MC2_NET_RUNTIME_TESTS
namespace {
struct RecordedSession final : Session {
    std::vector<save::Bytes>& sent;
    std::vector<save::Bytes> incoming;
    std::string fault;
    std::optional<Refusal> refusal;
    std::optional<Refusal> lastRefusal() const override { return refusal; }
    explicit RecordedSession(std::vector<save::Bytes>& output) : sent(output) {}
    void send(std::span<const std::uint8_t> bytes) override { sent.emplace_back(bytes.begin(), bytes.end()); }
    std::vector<save::Bytes> pump() override { return std::exchange(incoming, {}); }
    bool ready = true;
    bool connected() const override { return ready && fault.empty(); }
    void missionLoading(bool) override {}
    std::string error() const override { return fault; }
    std::uint32_t remoteCode = Session::closeLost;
    static inline std::uint32_t closedWith = Session::closeLost;   // outlives the session, which the stop destroys
    void closeWith(std::uint32_t code) override { closedWith = code; }
    std::uint32_t peerCloseCode() const override { return remoteCode; }
};
struct RuntimeAdmission final : sim::OrderAdmissionValidator {
    bool permitted(const sim::OrderSource&, const sim::OrderEnvelope&) const override { return true; }
};
}
// 219: the other game closing at the end must not stop this one inside a step it already holds (runtime.cpp prepareTick and
// the end of stateHashes; sweep2 mc2_04/mc2_06 ended `STOP MP peer disconnected` with code 3).
TEST_CASE("NetRuntime/a lost link stops only before a step that is not held") {
    std::vector<save::Bytes> sent;
    sim::TacticalOrderQueue queue;
    struct Cleanup { ~Cleanup() { endMission(); status = 0; } } cleanup;
    content::resetMission();
    enabled = true;
    origin = MissionOrigin::CommandLine;
    missionHandshakePending = false;
    lastProgress = std::chrono::steady_clock::now();   // a loaded gate: only the progress limit applies
    session = std::make_unique<RecordedSession>(sent);
    auto* recording = static_cast<RecordedSession*>(session.get());
    gate = std::make_unique<Lockstep>(0);
    bindQueue(queue, std::make_unique<RuntimeAdmission>(), {}, {});
    SUBCASE("link lost before the held step: it runs, its hash row is written, then the game stops") {
        Lockstep peer(1);
        recording->incoming = peer.takeOutgoing();
        recording->fault = "MP peer disconnected";
        REQUIRE(prepareTick(true));
        CHECK_NOTHROW(stateHashes(1, StateHash{}));
        CHECK(lastHashTick == 1);
        CHECK_THROWS_AS(prepareTick(true), SessionStopped);
        CHECK(status == 3);
    }
    SUBCASE("link lost inside the step: stateHashes still records it") {
        Lockstep peer(1);
        recording->incoming = peer.takeOutgoing();
        REQUIRE(prepareTick(true));
        recording->fault = "MP peer disconnected";
        CHECK_NOTHROW(stateHashes(1, StateHash{}));
        CHECK(lastHashTick == 1);
        CHECK_THROWS_AS(prepareTick(true), SessionStopped);
    }
    SUBCASE("a script row cannot stop a held step once the link is gone") {
        hosting = true;
        roster = {{1, 1}};
        scripted.push_back({0, 0, "move"});
        Lockstep peer(1);
        recording->incoming = peer.takeOutgoing();
        recording->fault = "MP peer disconnected";
        CHECK_NOTHROW(prepareTick(true));
        CHECK(nextScript == 1);
    }
    SUBCASE("the next step is not held: the game stops at once") {
        recording->fault = "MP peer disconnected";
        CHECK_THROWS_AS(prepareTick(true), SessionStopped);
    }
}
static std::string testScratch(std::string_view name);
// 219: the agreed end. The T row goes out with an end message after the last hash, in the same delayed queue; the result is held
// until both games ended, the link is gone or 5 s passed, and no held packet is dropped.
TEST_CASE("NetRuntime/the match end waits for the other game and sends every held packet in order") {
    const auto previous = userDirectory;
    userDirectory = std::filesystem::current_path() / testScratch("net-end-wait");
    std::filesystem::create_directories(userDirectory);
    struct Cleanup {
        std::filesystem::path previous;
        ~Cleanup() { endMission(); std::filesystem::remove_all(userDirectory); userDirectory = previous; status = 0; }
    } cleanup{previous};
    std::vector<save::Bytes> sent;
    enabled = hosting = true;
    origin = MissionOrigin::CommandLine;
    terminalWritten = endRowWritten = false;
    session = std::make_unique<RecordedSession>(sent);
    auto* transport = static_cast<RecordedSession*>(session.get());
    gate = std::make_unique<Lockstep>(0);
    Lockstep peer(1);
    for (const auto& packet : gate->takeOutgoing()) peer.receive(packet);
    for (const auto& packet : peer.takeOutgoing()) gate->receive(packet);
    gate->beginTick(); peer.beginTick();
    trace.open(userFile("session.trace"));
    delayMs = 250;   // the slowed game of the proof
    stateHashes(1, {});
    SUBCASE("a different outcome stops both games, and the other one gets our end to see it") {
        peer.finishTick({}); peer.finishMission(Outcome::Lost);
        for (const auto& packet : peer.takeOutgoing()) gate->receive(packet);
        CHECK_THROWS_AS(missionEnded(Outcome::Draw), SessionStopped);
        REQUIRE(sent.size() == 2);
        for (const auto& packet : sent) peer.receive(packet);
        CHECK(peer.error() == "MP terminal step or outcome mismatch");
        return;
    }
    missionEnded(Outcome::Draw);
    CHECK_FALSE(missionOver());
    REQUIRE(delayed.size() == 2);   // the last hash, then the end
    CHECK(sent.empty());
    peer.finishTick({}); peer.finishMission(Outcome::Draw);
    transport->incoming = peer.takeOutgoing();
    CHECK_FALSE(pumpMissionEnd());   // both ended, but the delay still holds our last two packets
    SUBCASE("held packets go out in order, the end last") {
        for (auto& packet : delayed) packet.due = {};
        CHECK(pumpMissionEnd());
        CHECK(missionOver());
        REQUIRE(sent.size() == 2);
        peer.receive(sent[0]); CHECK_FALSE(peer.endAgreed());
        peer.receive(sent[1]); CHECK(peer.endAgreed());
    }
    SUBCASE("after 5 seconds the result goes out, and the held tail is sent first") {
        endBegan -= std::chrono::milliseconds(endWaitMs);
        CHECK(pumpMissionEnd());
        CHECK(delayed.empty());
        CHECK(sent.size() == 2);
    }
    SUBCASE("a lost link releases the result") {
        transport->fault = "MP peer disconnected";
        CHECK(pumpMissionEnd());
        CHECK(status == 0);
    }
}
TEST_CASE("NetRuntime/a delay row starts at its step and an end row ends the mission before the same step on both games") {
    const auto previous = userDirectory;
    userDirectory = std::filesystem::current_path() / testScratch("net-end-script");
    std::filesystem::create_directories(userDirectory);
    struct Cleanup {
        std::filesystem::path previous;
        ~Cleanup() { endMission(); std::filesystem::remove_all(userDirectory); userDirectory = previous; }
    } cleanup{previous};
    std::ofstream(userFile("orders.txt")) << "1 0 delay 250\n1 0 end draw\n";
    readOrders();
    REQUIRE(scripted.size() == 1); REQUIRE(delaySteps.size() == 1); CHECK(delayMs == 0);
    std::vector<save::Bytes> sent;
    enabled = hosting = true;
    origin = MissionOrigin::CommandLine;
    session = std::make_unique<RecordedSession>(sent);
    gate = std::make_unique<Lockstep>(0);
    Lockstep peer(1);
    for (const auto& packet : gate->takeOutgoing()) peer.receive(packet);
    for (const auto& packet : peer.takeOutgoing()) gate->receive(packet);
    unsigned ends = 0;
    setEndMission([&](Outcome outcome) { CHECK(outcome == Outcome::Draw); ++ends; });
    applyDelaySteps(); scriptOrders(true);
    CHECK(delayMs == 0); CHECK(ends == 0);   // before step 1 completed
    gate->beginTick(); gate->finishTick({});
    applyDelaySteps(); CHECK(delayMs == 250);
    scriptOrders(false); CHECK(ends == 0);   // no step starts in this call
    scriptOrders(true); CHECK(ends == 1);
    scriptOrders(true); CHECK(ends == 1);
    readOrders();   // the next match reads its rows again
    CHECK(nextScript == 0); CHECK(scripted.size() == 1); CHECK(delayMs == 0); CHECK(nextDelay == 0);
    std::ofstream(userFile("orders.txt")) << "0 0 delay 251\n";
    CHECK_THROWS_AS(readOrders(), std::runtime_error);
    std::ofstream(userFile("orders.txt")) << "5 0 end tie\n";
    CHECK_THROWS_AS(readOrders(), std::runtime_error);
}
// 240: test orders that need no unit list; the game says which units exist and which can take an order.
TEST_CASE("NetRuntime/ownmove sends every usable own unit to its own target, rejectother needs one foreign unit refused") {
    const auto previous = userDirectory;
    userDirectory = std::filesystem::current_path() / testScratch("net-own-script");
    std::filesystem::create_directories(userDirectory);
    struct Cleanup {
        std::filesystem::path previous;
        ~Cleanup() { endMission(); std::filesystem::remove_all(userDirectory); userDirectory = previous; }
    } cleanup{previous};
    std::ofstream(userFile("orders.txt")) << "0 0 ownmove 40 40\n0 0 rejectother\n";
    readOrders();
    CHECK(scripted.size() == 2);
    std::ofstream(userFile("orders.txt")) << "0 0 ownmove 40\n";
    CHECK_THROWS_AS(readOrders(), std::runtime_error);
    std::vector<save::Bytes> sent;
    enabled = hosting = true;
    origin = MissionOrigin::CommandLine;
    session = std::make_unique<RecordedSession>(sent);
    gate = std::make_unique<Lockstep>(0);
    sim::TacticalOrderQueue queue;
    std::vector<sim::OrderEnvelope> accepted;
    unsigned refused = 0;
    bindQueue(queue, std::make_unique<RuntimeAdmission>(), [&](sim::OrderEnvelope order) {   // the game's own check: owner only
        if (!owns(order.recipients.front(), localSlot())) { ++refused; return false; }
        accepted.push_back(std::move(order));
        return true;
    }, {});
    auto run = [&](std::vector<UnitInfo> units, std::string_view verb) {
        roster.clear(); accepted.clear(); refused = 0; nextScript = 0;
        for (std::uint32_t i = 0; i < units.size(); ++i) roster.push_back({i + 1, 1});
        unitLookup = [units] { return units; };
        scripted = {{0, 0, std::string(verb), 120.0f, -60.0f}};
        scriptOrders(true);
    };
    // Six units: the host owns the first three (a mech, a vehicle, an inactive part), the second player the rest.
    const std::vector<UnitInfo> six{{1, true, true, false, 10, 20}, {2, false, true, false, 30, 40}, {3, true, false, false, 50, 60},
        {4, true, true, false, 70, 80}, {5, true, true, false, 90, 100}, {6, false, true, false, 110, 120}};
    run(six, "ownmove");
    REQUIRE(accepted.size() == 2);   // the inactive part is never ordered: an order would wake it
    CHECK(accepted[0].recipients.front() == sim::ObjectRef{1, 1}); CHECK(accepted[0].payload.move->wayPath.points[0].x == 130.0f);
    CHECK(accepted[1].recipients.front() == sim::ObjectRef{2, 1}); CHECK(accepted[1].payload.move->wayPath.points[0].y == -20.0f);
    CHECK(refused == 0);
    run(six, "rejectother");
    CHECK(accepted.empty()); CHECK(refused == 1);   // one foreign unit, refused by the owner check
    run({{1, true, true, false, 10, 20}}, "ownmove");
    CHECK(accepted.size() == 1);
    run({{1, true, true, false, 10, 20}}, "rejectother");   // one unit only: nothing foreign to try
    CHECK(accepted.empty()); CHECK(refused == 0);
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
    CHECK(lobbyReadText("simulation data exceeds transfer limit") == restartText);
    CHECK(lobbyReadText(testHookText) == testHookText);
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
        {   // 963: the option changed after the first mission: no copy of it can be trusted, so no lobby opens
            const auto savedLatch = simPhongRetire; const bool savedTaint = phongTainted; const auto savedOptions = mc2::options::g_current;
            const bool savedPublished = mc2::options::g_published, savedChanged = mc2::options::g_publishChanged;
            const auto choose = [](bool value) { auto o = mc2::options::g_current; o.cpuPhongRetire = value; mc2::options::publish(o); };
            simPhongRetire.reset(); phongTainted = false; choose(false);
            beginMission("mc2_01", 1); endMission();
            choose(true);
            openLobby(true, "invalid", "mc2_01");
            CHECK(lobby.error.starts_with("CpuPhongRetire was changed"));
            CHECK_FALSE(lobbyReading);
            closeLobby(); restored();
            phongTainted = false;   // only the solo mission below may set the mark again
            beginMission("mc2_01", 1); endMission();   // a solo mission with the changed value, then the option back
            choose(false);
            openLobby(true, "invalid", "mc2_01");
            CHECK(lobby.error.starts_with("CpuPhongRetire was changed"));
            closeLobby(); restored();
            phongTainted = false;
            openLobby(true, "invalid", "mc2_01");
            CHECK(lobby.error.empty());
            closeLobby(); restored();
            simPhongRetire = savedLatch; phongTainted = savedTaint; mc2::options::g_current = savedOptions;
            mc2::options::g_published = savedPublished; mc2::options::g_publishChanged = savedChanged;
        }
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
        redirect();   // a host with no guest yet keeps waiting
        lobbyTransport = std::make_unique<RecordedSession>(sent);
        static_cast<RecordedSession*>(lobbyTransport.get())->ready = false;
        lobby.hosting = true;
        lobbyBegan = std::chrono::steady_clock::now() - std::chrono::seconds(601);
        pumpLobby();
        CHECK(lobby.error.empty());
        closeLobby();
    }
    SUBCASE("handoff keeps isolation until actual mission teardown") {
        redirect(); const auto isolated = userDirectory;
        std::vector<save::Bytes> sent;
        lobbyTransport = std::make_unique<RecordedSession>(sent);
        lobby.started = true; lobby.mission = "mc2_01";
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
        lobby.started = true; lobby.mission = "mc2_01";
        REQUIRE(takeLobbyStart() == "mc2_01");
        std::filesystem::create_directory(userDirectory / "session.trace");
        const auto inMatch = std::filesystem::absolute(userDirectory / "session.trace");
        status = 0;
        CHECK_THROWS_AS(beginMission("mc2_01", 12345), SessionStopped);
        CHECK(missionOrigin() == MissionOrigin::None);
        // The notice names the match's private folder, although the player's own folder is back by now.
        const auto notice = takeStopNotice();
        REQUIRE(notice);
        CHECK(notice->reason == StopReason::Fault);
        CHECK(std::filesystem::path(std::u8string(notice->log.begin(), notice->log.end())) == inMatch);
        CHECK(exitStatus() == 0);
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
    open(); lastHashTick = 3; missionEnded(Outcome::Draw); // A draw writes its T row too.
    REQUIRE(rows().size() == 1);
    CHECK(rows()[0] == "T 3 Draw");
    CHECK(missionOver());
    endMission();
    beginMission("mc2_01", 12345); // A solo mission after the match does not inherit the headless end latch.
    CHECK_FALSE(missionOver());
    endMission();
    missionEnded(true); // Not enabled: nothing is written.
    CHECK_FALSE(trace.is_open());
}
void testMissionLifecycle() {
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
        CHECK(delaySteps.empty()); CHECK(nextDelay == 0); CHECK_FALSE(endCallback); CHECK_FALSE(unitLookup);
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
    unitLookup = [] { return std::vector<UnitInfo>{}; };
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
    // 219: two lobby matches in one folder keep two traces.
    CHECK(std::filesystem::is_regular_file(userFile("session.trace")));
    CHECK(std::filesystem::is_regular_file(userFile("session-2.trace")));
    // A stopped lobby match: exit code stays 0, and one notice names the reason and the trace (227).
    status = 0;
    struct Case { const char* error; std::uint32_t remote; StopReason want; std::uint32_t told; };
    for (const auto& c : {Case{"MP peer disconnected", Session::closeLost, StopReason::Lost, Session::closeFault},
                          Case{"MP peer disconnected", Session::closeLeft, StopReason::Left, Session::closeFault},
                          Case{"MP peer disconnected", Session::closeFault, StopReason::Fault, Session::closeFault},
                          Case{"MP peer disconnected", Session::closeDesync, StopReason::Desync, Session::closeDesync}}) {
        launch(firstSent);
        auto* stopped = static_cast<RecordedSession*>(session.get());
        stopped->fault = c.error; stopped->remoteCode = c.remote;
        // The peer left right behind its first packets: the reason is the lost peer, not "MP input before LOADED barrier".
        stopped->incoming.push_back(hello(missionIdentity)); stopped->incoming.push_back(save::Bytes(8, 1));
        bindQueue(queue, std::make_unique<RuntimeAdmission>(), {}, {});
        CHECK_THROWS_AS(prepareTick(true), SessionStopped);
        CHECK(exitStatus() == 0);
        const auto notice = takeStopNotice();
        REQUIRE(notice);
        CHECK(notice->reason == c.want);
        CHECK(RecordedSession::closedWith == c.told);
        const auto log = std::filesystem::path(std::u8string(notice->log.begin(), notice->log.end()));
        CHECK(log.is_absolute()); CHECK(std::filesystem::exists(log));
        CHECK_FALSE(takeStopNotice());   // handed out once
        clean();
    }
    launch(firstSent);
    CHECK_THROWS_AS(leaveMatch(), SessionStopped);
    CHECK(RecordedSession::closedWith == Session::closeLeft);
    CHECK(exitStatus() == 0);
    REQUIRE(stopNotice); CHECK(takeStopNotice()->reason == StopReason::Self);
    clean();
    // Every other origin, None included (a stop before beginMission), ends the program with 3 and leaves no notice.
    for (const auto from : {MissionOrigin::CommandLine, MissionOrigin::None}) {
        origin = from; status = 0;
        CHECK_THROWS_AS(stop("MP peer disconnected"), SessionStopped);
        CHECK(exitStatus() == 3); CHECK_FALSE(takeStopNotice());
    }
    status = 0;
    // Command-line missions use the same complete cleanup without a lobby launch.
    origin = MissionOrigin::CommandLine;
    enabled = true;
    session = std::make_unique<RecordedSession>(secondSent);
    CHECK(missionOrigin() == MissionOrigin::CommandLine);
    CHECK_FALSE(missionRunning); // The durable origin, not this flag, selects teardown.
    endMission(); clean();
}
TEST_CASE("NetLobby/963 a refused visitor is a notice and the lobby stays open; a refused guest gets the reason") {
    std::vector<save::Bytes> sent;
    const auto open = [&](bool host) {
        closeLobby();
        auto transport = std::make_unique<RecordedSession>(sent);
        auto* result = transport.get();
        result->ready = false;
        lobbyTransport = std::move(transport);
        lobby.hosting = host; lobby.opened = true;
        lobbyBegan = std::chrono::steady_clock::now();
        return result;
    };
    auto* host = open(true);
    pumpLobby();
    CHECK(lobby.notice.empty());
    host->refusal = Session::Refusal{"A player tried to join. Reason.", 1};
    pumpLobby();
    CHECK(lobby.notice == "A player tried to join. Reason.");
    CHECK(lobby.notices == 1);
    CHECK(lobby.error.empty());
    CHECK(lobbyTransport); CHECK(lobby.opened);
    host->refusal->count = 2;
    pumpLobby();
    CHECK(lobby.notices == 2);
    host->refusal.reset();   // a player was accepted
    pumpLobby();
    CHECK(lobby.notice.empty());
    host->refusal = Session::Refusal{"A player tried to join. Reason.", 3};
    host->fault = "ENet service failed";
    pumpLobby();
    CHECK(lobby.error == "ENet service failed");   // the host's own failure, not the visitor's reason
    CHECK_FALSE(lobby.refused); CHECK(lobby.notice.empty()); CHECK_FALSE(lobby.opened); CHECK_FALSE(lobbyTransport);
    auto* guest = open(false);
    guest->refusal = Session::Refusal{"The reason in words.", 1};
    guest->fault = "raw text for the log";
    pumpLobby();
    CHECK(lobby.error == "The reason in words.");
    CHECK(lobby.refused); CHECK(lobby.notice.empty());
    guest = open(false);
    guest->fault = "MP peer disconnected";
    pumpLobby();
    CHECK(lobby.error == "MP peer disconnected"); CHECK_FALSE(lobby.refused);
    closeLobby();
    CHECK(lobby.error.empty()); CHECK(lobby.notice.empty()); CHECK_FALSE(lobby.opened);
    lobbyBegan = {};
}
TEST_CASE("NetRuntime/963 both ways of joining say the CpuPhongRetire value that the simulation uses") {
    const auto savedOptions = mc2::options::g_current;
    const auto savedLatch = simPhongRetire; const bool savedTaint = phongTainted;
    const bool savedPublished = mc2::options::g_published, savedChanged = mc2::options::g_publishChanged;
    struct Restore {
        std::function<void()> run;
        ~Restore() { run(); }
    } restore{[&] {
        simPhongRetire = savedLatch; phongTainted = savedTaint;
        mc2::options::g_current = savedOptions;
        mc2::options::g_published = savedPublished; mc2::options::g_publishChanged = savedChanged;
    }};
    const auto choose = [](bool value) {
        auto options = mc2::options::g_current;
        options.cpuPhongRetire = value;
        mc2::options::publish(options);
    };
    simPhongRetire.reset();
    for (const bool value : {true, false}) {
        choose(value);
        const auto lobbySide = localIdentity({}, "lobby"), commandLine = localIdentity({}, "mc2_01");
        CHECK(lobbySide.syncData); CHECK(commandLine.syncData);
        CHECK(cpuPhongRetire(lobbySide) == std::optional<bool>(value));
        CHECK(cpuPhongRetire(commandLine) == std::optional<bool>(value));
    }
    // A solo mission with FALSE, then the options screen: mapdata.cpp and team_los.cpp keep FALSE until the game restarts.
    REQUIRE_FALSE(enabled);
    beginMission("mc2_01", 1);
    endMission();
    choose(true);
    CHECK(cpuPhongRetire(localIdentity({}, "lobby")) == std::optional<bool>(false));
    beginMission("mc2_01", 1);
    endMission();
    CHECK(cpuPhongRetire(localIdentity({}, "lobby")) == std::optional<bool>(false));
}
TEST_CASE("NetRuntime/963 a value changed between the lobby and the match stops with the option's name") {
    Identity own = localIdentity({}, "mc2_01"), other = own;
    setCpuPhongRetire(own, true); setCpuPhongRetire(other, false);
    own.syncData = other.syncData = false;   // the second hello, after the data was sent
    CHECK(checkHello(hello(other), own).starts_with("CpuPhongRetire is TRUE on this PC and FALSE on the other PC."));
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
#endif
}

#include "runtime.h"
#include "internet_match.h"
#include "offline_peer.h"
#include "../../mclib/content_error.h"
#include "user_paths.h"
#include "../unit_owner.h"
#include "Platform/FileSystem.hpp"
#ifndef MC2_NET_RUNTIME_TESTS
#include "../../mclib/file.h"
#include "../../mclib/inifile.h"
#include "../../mclib/gosfx/effectlibrary.hpp"
#include "../../GameOS/gameos/gos_render.h"
#include "Gates/gate_cold.h"
#endif
#include "Gates/gate.h"
#include "../../mclib/vfs.h"
#include <array>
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
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <utility>
#include "Gates/match_settings.h"
#include "../Gates/render_options.h"
#include "Gates/own/MC2_MP_STUN.h"
#ifdef MC2_NET_RUNTIME_TESTS
#include "doctest.h"
#endif
#include "Platform/Network.hpp"
#include "Platform/Process.hpp"

#ifndef MC2_NET_RUNTIME_TESTS
extern bool useRealLOS;
#endif

#ifndef MC2_NET_RUNTIME_TESTS
bool mc2UnitProfileDataEnabled();   // unitprofile.cpp
#endif
namespace mc2::net {
namespace {
bool enabled = false, hosting = false;
bool coopMatch = false;   // set only between missions; cleared where the match's other state is
// The two-seat fixture: this game plays seat `offlineSeat` and an OfflinePeer (owned by `session`) plays the other one.
std::optional<std::uint32_t> offlineSeat;
OfflinePeer* offlinePeer = nullptr;
std::string fixtureCompareFile;
constexpr const char* rngRequired = "Multiplayer needs deterministic random numbers. Remove MC2_DETERMINISTIC_RNG=0 and restart the game.";
constexpr const char* unsupportedTarget = "Multiplayer has not been verified for this kind of computer yet.";
std::uint32_t rosterTargetCount = 0;
bool unprovenOption = false;   // --coop-unproven: a developer start of a mission outside the proven list
bool seatsOption = false;   // --coop-seats: a direct --host/--join start with a commander per seat
std::string localPacks;
// Everything this PC says about itself, for both ways of joining.
// The rules a match compares, read from their seven sources: a lobby hello and a recording header take them from here alike.
void readLocalRules(Identity& identity) {
    identity.difficulty = static_cast<std::uint32_t>(std::clamp<long>(mc2::options::runtimePreferences().GameDifficulty, 0, maxDifficulty));
    identity.unlimitedAmmo = mc2::options::runtimePreferences().useUnlimitedAmmo ? 1u : 0u;
    identity.cameraView = static_cast<std::uint32_t>(mc2::options::current().cameraView);
    identity.cameraFov = mc2::options::current().cameraFov;
    identity.cpuPhongRetire = mc2::options::current().cpuPhongRetire;
    identity.aoeStyle = mc2::options::runtimePreferences().useLeftRightMouseProfile;
#ifndef MC2_NET_RUNTIME_TESTS
    identity.realLos = useRealLOS;
#endif
}
Identity localIdentity(const save::Digest& code, std::string_view mission, std::string_view playerName = {}) {
    Identity identity{code, {}, std::string(mission), 0};
    identity.playerName = lobbyCleanText(playerName, 24);
    identity.packs = localPacks;
    identity.syncData = true;
    identity.roster = rosterTargetCount;
    readLocalRules(identity);
    return identity;
}
LobbyState::Rules matchRules, lastRules;   // the host's rules of the match that starts or ran; the guest's copy comes from the offer
bool matchRulesSet = false;
std::uint32_t protocolNumber = protocolVersion;   // another number only from the `protocol` row of a proof's orders.txt
bool skipAgreedNow = false;
[[noreturn]] void fail(std::string_view reason);
// The host's values drive the match on both peers; the joining peer reads them from the host's accepted hello.
void applyMatchSettings(Identity& own, const std::optional<Identity>& peer) {
    if (matchRulesSet) { own.difficulty = matchRules.difficulty; own.unlimitedAmmo = matchRules.unlimitedAmmo; }
    // Both sides carry the same negotiated selection into the mission recheck.
    if (peer) own.capabilities = peer->capabilities;
    if (!hosting) {
#ifdef MC2_NET_RUNTIME_TESTS
        if (!peer) return;   // RecordedSession has no transport hello.
#else
        if (!peer) fail("The other player left before the match rules were confirmed.");
#endif
        if (!matchRulesSet) { own.difficulty = peer->difficulty; own.unlimitedAmmo = peer->unlimitedAmmo; }
        own.cpuPhongRetire = peer->cpuPhongRetire;
        own.realLos = peer->realLos;
        own.aoeStyle = peer->aoeStyle;
        own.cameraView = peer->cameraView;
        own.cameraFov = peer->cameraFov;
    }
    if (!own.validCamera() || !validMatchSettings(own.difficulty, own.unlimitedAmmo)) fail("MP match settings out of range");
    mc2::options::matchSettings = mc2::options::MatchSettings{static_cast<long>(own.difficulty),
        own.unlimitedAmmo != 0, own.cpuPhongRetire, own.realLos, own.aoeStyle,
        static_cast<int>(own.cameraView), own.cameraFov};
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
void (*lobbyStartHook)() = nullptr;
bool matchDataMounted = false;
std::vector<save::Bytes> lobbyPending;
std::vector<vfs::Entry> lobbyEntries;
SimFiles lobbyFiles;
std::set<std::string> lobbyEffects;
std::size_t lobbyReadIndex = 0, lobbyReadBytes = 0;
bool lobbyReading = false;
// A guest's computer name is looked up off the main thread (a dead resolver blocks for a minute); Back drops this and a late answer
// is written into a block nobody reads.
struct GuestLookup { std::mutex m; std::string address; bool done = false; };
std::shared_ptr<GuestLookup> guestLookup;
std::chrono::steady_clock::time_point guestLookupBegan;
bool lobbyMeeting = false;   // internet play: the socket is bound by openForMeeting and nobody is connected to yet
std::chrono::steady_clock::time_point lobbyBegan;
// After an agreed end the link, the mounted match files and the lobby identity stay for the waiting room (enterRoom).
std::unique_ptr<Session> roomSession;
Identity roomIdentity;
std::set<std::string> roomEffects;
bool roomHosting = false, matchStopped = false;
std::string lastMission;
std::unique_ptr<Lockstep> gate;
std::vector<sim::ObjectRef> roster;
std::vector<std::uint32_t> rosterWatchIds;
std::vector<std::uint32_t> rosterSlots;   // co-op seats: who owns each roster unit (by its commander); empty = moverOwner by count
// The slot that owns roster entry `index`; a unit outside the roster is a runtime addition, the host's.
std::uint32_t rosterOwner(std::size_t index, std::size_t count) {
    if (rosterSlots.empty()) return moverOwner(static_cast<std::uint32_t>(index), static_cast<std::uint32_t>(count), index < count);
    return index < rosterSlots.size() ? rosterSlots[index] : 0u;
}
std::vector<StartUnit> startingUnits;
std::ofstream trace;
sim::TacticalOrderQueue* orderQueue = nullptr;
std::unique_ptr<sim::OrderAdmissionValidator> admission;
PlayerSubmit playerSubmit;
TargetLookup targetLookup;
std::chrono::steady_clock::time_point began;
std::chrono::steady_clock::time_point lastProgress;
struct ScriptOrder { sim::Tick tick; std::uint32_t mover; std::string verb; float x = 0, y = 0; std::uint32_t target = 0; int seat = -1; };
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
// Host and guest of the running match, for the screen only: the mission hello carries no names (it is recorded).
std::array<std::string, 2> matchNames{"Host", "Player 2"};
std::string traceName = "session.trace";   // a second lobby match in the same --mp-user-dir writes session-2.trace
std::uint32_t delayMs = 0;
// `<step> 0 delay <ms>` rows (test shim): from that completed step on, this game's packets leave <ms> later.
struct DelayStep { sim::Tick tick; std::uint32_t ms; };
std::vector<DelayStep> delaySteps;
std::size_t nextDelay = 0;
struct DelayedPacket { std::chrono::steady_clock::time_point due; save::Bytes bytes; };
std::deque<DelayedPacket> delayed;
unsigned attempt = 0;        // the link replacements this match took over (Session::recovery().attempt)
bool scripting = false;      // a scripted order is being entered: it is part of the match, a click of the player during a gap is not
void clearMatchData();
std::optional<StopNotice> stopNotice;   // outside LobbyState: endMission() clears that
// Origin, close code and trace path have to be read before endMission() clears them.
void recordStop(StopReason reason) {
    std::error_code ec;
    auto log = std::filesystem::absolute(userFile(traceName), ec);
    const auto text = log.make_preferred().u8string();
    std::string peerName;
    if (session && session->peerIdentity()) peerName = matchNames[hosting ? 1 : 0];
    stopNotice = StopNotice{reason, std::string(text.begin(), text.end()), std::chrono::steady_clock::now(), std::move(peerName)};
}
const char* const transferLimitText = "simulation data exceeds transfer limit";
[[noreturn]] void fail(std::string_view reason) {
    SessionStopped stopped{std::string(reason)};
    std::fprintf(stderr, "Multiplayer stopped: %.*s\n", static_cast<int>(reason.size()), reason.data());
    if (trace) { trace << "STOP " << reason << '\n' << std::flush; }
    std::fflush(nullptr);
    const bool lobbyMatch = origin == MissionOrigin::Lobby;
    const auto why = stopReason(reason, session ? session->peerCloseCode() : Session::closeLost);
    if (session) session->closeWith(why == StopReason::Desync ? Session::closeDesync : why == StopReason::Lost ? Session::closeLost : Session::closeFault);
    if (lobbyMatch) {
        recordStop(why);
        if (reason.starts_with("The two players ")) stopNotice->refusal = reason;
    }
    fromLobby = false;
    matchStopped = true;
    endMission();
    restoreUserDirectory();
    if (!lobbyMatch) status = 3;   // None included: a --host/--join run can stop before beginMission names the origin
    throw stopped;
}
// The replay digest walks the same files with no match to end: its refusals are plain exceptions.
bool replayWalk = false;
[[noreturn]] void refuseData(std::string_view reason) {
    if (replayWalk) throw std::runtime_error(std::string(reason));
    fail(reason);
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
            if (definition.open(entry.key.c_str()) != 0) refuseData("cannot read appearance definition: " + entry.key);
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
// A vehicle's destruction serial and splash damage depend on Find(), including
// clones installed by the active mod. Compare the answers for the names the
// shared appearance files reference, without transferring local effect files.
save::Digest destructionEffectsHash(const std::set<std::string>& names) {
    if (names.empty()) return {};
    save::Archive manifest;
#ifndef MC2_NET_RUNTIME_TESTS
    auto* library = gosFX::EffectLibrary::Instance;
    if (!library) fail("MP effect library unavailable");
    for (const auto& name : names) {
        save::Bytes key(name.begin(), name.end());
        bool present = library->Find(name.c_str()) != nullptr;
        manifest(key, present);
    }
#endif
    return save::sha256(manifest.bytes());
}
// What a mod contributes to a match: its effective simulation files as digests only. The bytes stay on their PC, which
// checkHello proves identical through one component per owner; nothing here reaches SimFiles, the transfer or a recording.
struct ModFile {
    save::Digest digest{};
    bool addsEquipment = false;   // the equipment loader reads this file from the local pack: its eligibility is part of the content
};
std::map<std::string, std::map<std::string, ModFile>> modFiles;   // owner -> key -> file
std::set<std::string> modKeys;   // the keys behind them: kept local when the match data is mounted
constexpr std::size_t maxModComponents = 200;   // the hello carries 256 components: the simulation data and the rest keep room
std::string modOwner(const vfs::Entry& entry) {
    std::string_view id(entry.mountName);
    if (id.ends_with("#scratch")) id.remove_suffix(8);
    return std::string(id);
}
// Folds the collected digests into one component per owner and notes the keys this PC keeps local.
save::Digest modManifestDigest(const std::map<std::string, ModFile>& owned) {
    save::Archive manifest;
    for (const auto& [key, file] : owned) {
        save::Bytes name(key.begin(), key.end());
        auto digest = file.digest;
        auto adds = file.addsEquipment;
        manifest(name, digest, adds);
    }
    return save::sha256(manifest.bytes());
}
void finishMods(Identity& identity) {
    std::erase_if(identity.components, [](const Identity::Component& c) { return c.name.starts_with(modComponentPrefix); });
    if (modFiles.size() > maxModComponents) fail(transferLimitText);
    modKeys.clear();
    for (const auto& [owner, owned] : modFiles) {
        for (const auto& [key, file] : owned) modKeys.insert(key);
        identity.components.push_back({modComponentName(owner), modManifestDigest(owned)});
    }
}
#ifndef MC2_NET_RUNTIME_TESTS
// Mirrors applyEquipmentAddFillIfEnabled (equipment_registry_engine.cpp): the defs it reads from the local mod files.
bool equipmentAdditionFile(const vfs::Entry& entry) {
    if (entry.provider != vfs::Provider::Mod || !entry.key.starts_with("data/defs/equipment/") || !entry.key.ends_with(".fit")) return false;
    if (mc2UnitProfileDataEnabled() && mc2::gate::get<"MC2_EQUIPMENT_ADD">()) return true;
    return ModCapabilityMounted("equipment_add") && mc2::gate::state<"MC2_EQUIPMENT_ADD">() != mc2::gate::Tri::Off &&
           ModOwnerHasCapability(entry.key, "equipment_add");
}
#else
// Test stand-ins for what the files hold and whether the equipment loader would take them.
std::map<std::string, save::Bytes> testSimBytes;
bool testAddsEquipment = false;
bool equipmentAdditionFile(const vfs::Entry&) { return testAddsEquipment; }
#endif
void readSimFile(const vfs::Entry& entry, SimFiles& files, std::size_t& total, std::set<std::string>& effects) {
    // Every winning mod file, whatever provider layer or owner, stays on its PC: only its digest is kept.
    const bool fromMod = entry.provider == vfs::Provider::Mod;
#ifdef MC2_NET_RUNTIME_TESTS
    (void)total; (void)effects;
    if (testReadThrows && !files.empty()) throw std::runtime_error(testHookText);
    if (fromMod) {
        const auto found = testSimBytes.find(entry.key);
        modFiles[modOwner(entry)][entry.key] = {save::sha256(found == testSimBytes.end() ? save::Bytes{} : found->second), equipmentAdditionFile(entry)};
        return;
    }
    files.emplace(entry.key, save::Bytes{});
#else
    graphics::pump_loading_events();
    File file;
    if (file.open(entry.key.c_str()) != 0) refuseData("cannot open simulation data: " + entry.key);
    const auto size = file.fileSize();
    if (replayWalk) total += size;   // a recording has no transfer: the caps below belong to the bytes that travel
    if (fromMod || localSimAsset(entry.key) || replayWalk) {
        // Local models and clips never travel, only their SHA-256 does: the per-file and total byte caps
        // belong to the bytes that are transferred, so a large model is hashed in chunks instead of loaded whole.
        if (!replayWalk && (total > maxSimDataBytes || files.size() >= maxSimFiles)) fail(transferLimitText);
        save::Sha256 hash;
        std::vector<std::uint8_t> chunk(1u << 20);
        for (std::size_t offset = 0; offset < size;) {
            const auto count = (std::min)(chunk.size(), static_cast<std::size_t>(size) - offset);
            if (file.read(chunk.data(), static_cast<long>(count)) != static_cast<long>(count))
                refuseData("cannot read simulation data: " + entry.key);
            hash.update({chunk.data(), count});
            offset += count;
        }
        if (entry.key.starts_with("data/tgl/") && entry.key.ends_with(".ini") && size) {
            // Use the same parser, block and field limit as GVAppearanceType::init.
            FitIniFile ini;
            const auto opened = size <= chunk.size()
                ? ini.open(reinterpret_cast<const char*>(chunk.data()), static_cast<int>(size))
                : ini.open(entry.key.c_str());
            char name[60]{};
            if (opened == 0 && ini.seekBlock("TGLDestructEffect") == 0 &&
                ini.readIdString("FileName", name, 59) == 0 && name[0]) effects.emplace(name);
        }
        const auto digest = hash.finish();
        if (fromMod) {
            modFiles[modOwner(entry)][entry.key] = {digest, equipmentAdditionFile(entry)};
            return;
        }
        if (!replayWalk) total += digest.size();
        files.emplace(entry.key, save::Bytes(digest.begin(), digest.end()));
        return;
    }
    total += size;
    if (size > save::maxFileBytes || total > maxSimDataBytes || files.size() >= maxSimFiles)
        fail(transferLimitText);
    save::Bytes bytes(size);
    if (size && file.read(bytes.data(), static_cast<long>(size)) != static_cast<long>(size))
        fail("cannot read simulation data: " + entry.key);
    files.emplace(entry.key, std::move(bytes));
#endif
}
SimFiles readSimFiles(Identity& identity) {
    modFiles.clear();
    SimFiles files;
    std::set<std::string> effects;
    std::size_t total = 0;
    std::vector<vfs::Entry> entries;
    try { entries = simEntries(); } catch (const std::runtime_error& error) { fail(error.what()); }
    for (const auto& entry : entries) readSimFile(entry, files, total, effects);
    finishMods(identity);
    identity.destructionEffects = destructionEffectsHash(effects);
    if (files.empty()) fail("simulation manifest is empty");
    return files;
}
std::string replayMatchTextImpl() {
    Identity identity{};
    readLocalRules(identity);
    char fov[32]{};
    const auto end = std::to_chars(fov, fov + sizeof fov, identity.cameraFov).ptr;
    return "difficulty=" + std::to_string(identity.difficulty) + " ammo=" + std::to_string(identity.unlimitedAmmo) +
        " los=" + std::to_string(identity.realLos ? 1 : 0) + " aoe=" + std::to_string(identity.aoeStyle ? 1 : 0) +
        " phong=" + std::to_string(identity.cpuPhongRetire ? 1 : 0) + " view=" + std::to_string(identity.cameraView) +
        " fov=" + std::string(fov, end);
}
// The recorder's content digest: the list and the file rules of a match, every file by digest, no match state touched.
std::string replayContentImpl(std::size_t& fileCount, std::uint64_t& byteCount) {
    struct Restore {   // a lobby that is open keeps the files it is collecting
        std::map<std::string, std::map<std::string, ModFile>> mods = std::move(modFiles);
        bool walk = replayWalk;
        ~Restore() { modFiles = std::move(mods); replayWalk = walk; }
    } restore;
    modFiles.clear();
    replayWalk = true;
    SimFiles files;
    std::set<std::string> effects;
    std::size_t total = 0;
    for (const auto& entry : simEntries()) readSimFile(entry, files, total, effects);
    if (files.empty()) throw std::runtime_error("simulation manifest is empty");
    save::Archive all;
    auto data = simDataHash(files);
    all(data);
    for (const auto& [owner, owned] : modFiles) {
        save::Bytes name(owner.begin(), owner.end());
        auto digest = modManifestDigest(owned);
        all(name, digest);
    }
    fileCount = files.size();
    for (const auto& [owner, owned] : modFiles) fileCount += owned.size();
    byteCount = total;
    return digestText(save::sha256(all.bytes()));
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
    std::erase_if(identity.components, [](const Identity::Component& c) { return c.name == "simulation-data"; });   // the mod components stay
    identity.components.push_back({"simulation-data", identity.content});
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
// A replaced link: what the held packets were is in the gate's history, which sends it again where the other game needs it.
void acceptPacket(const save::Bytes& packet) {
    if (!packet.empty()) { gate->receive(packet); return; }
    ++attempt;
    delayed.clear();
    gate->beginResume();
    trace << "RESUME attempt=" << attempt << " tick=" << gate->completed() << '\n' << std::flush;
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
                if (coopSeats() && i < units.size()) {
                    // Both reference forms of the foreign unit must be refused: the roster reference and the runtime handle.
                    auto byHandle = o;
                    byHandle.recipients = {sim::ObjectRef{0x80000000u | units[i].handle, units[i].watch}};
                    if (submitScriptOrder(o, playerSubmit)) fail("ownership rejection fixture failed");
                    trace << "OWNERSHIP slot=" << localSlot() << " mover=" << i << " form=roster rejected\n" << std::flush;
                    if (submitScriptOrder(std::move(byHandle), playerSubmit)) fail("ownership rejection fixture failed (runtime handle)");
                    trace << "OWNERSHIP slot=" << localSlot() << " mover=" << i << " form=handle rejected\n" << std::flush;
                    sent = 2;
                    break;
                }
                if (submitScriptOrder(std::move(o), playerSubmit)) fail("ownership rejection fixture failed");
                trace << "OWNERSHIP slot=" << localSlot() << " mover=" << i << " rejected\n" << std::flush;
                sent = 1;
                break;
            }
            // With seats a proof row that reaches no unit proves nothing: it fails instead of passing empty.
            if (coopSeats() && !sent) fail(row.verb == "ownmove" ? "script own move sent no unit" : "script reject-other found no foreign unit");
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
        // Fixture rows name their seat (none: seat 0); the seat that is not this game's goes to the offline peer.
        const auto seat = offlineSeat ? static_cast<std::uint32_t>(std::max(row.seat, 0)) : localSlot();
        if (!owns(roster[row.mover], seat)) fail("script commands an unowned mover");
        if (offlineSeat) {
            if (!unitLookup) fail("script unit lookup unavailable");
            const auto units = unitLookup();
            if (row.mover >= units.size() || !units[row.mover].usable) fail("fixture row names a unit that cannot take orders");
        }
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
        if (seat != localSlot()) {
            if (!offlinePeer || !offlinePeer->queueOther(std::move(e))) fail("fixture order of the other seat was refused");
            trace << "FIXTURE_ORDER seat=" << seat << " row=" << row.tick << ' ' << row.mover << ' ' << row.verb
                  << " after=" << gate->completed() << '\n' << std::flush;
            continue;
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
    for (unsigned lineNumber = 1; std::getline(file, line); ++lineNumber) {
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
        std::string tail;
        if ((input >> tail) && tail == "seat") {   // the optional ending of a two-seat fixture row
            int seat = -1;
            if (!(input >> seat) || (seat != 0 && seat != 1))
                throw std::runtime_error("MP script line " + std::to_string(lineNumber) + ": seat must be 0 or 1");
            row.seat = seat;
        }
        if (offlineSeat && row.verb != "move" && row.verb != "stop" && row.verb != "attack" && row.verb != "end")
            throw std::runtime_error("MP script line " + std::to_string(lineNumber) + ": the two-seat fixture plays move, stop, attack and end rows");
        scripted.push_back(row);
    }
    // Delay rows keep their own order (a fixture may write them anywhere); they apply from their step on.
    std::ranges::stable_sort(delaySteps, {}, &DelayStep::tick);
}
}
void configure(int argc, char** argv) {
    executable = std::filesystem::absolute(argv[0]);
    std::optional<std::uint32_t> fixtureSeat;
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
            rosterTargetCount = static_cast<std::uint32_t>(std::clamp(std::atoi(argv[++i]), 0, static_cast<int>(maxRosterTarget)));
        } else if (arg == "--mp-user-dir") {
            if (i + 1 == argc) throw std::runtime_error("missing MP argument value");
            if (!ownsUserDirectory) explicitUserDirectory = true;
            userDirectory = std::filesystem::absolute(argv[++i]);
        } else if (arg == "--coop-offline-seat") {
            if (i + 1 == argc) throw std::runtime_error("missing MP argument value");
            const std::string_view value = argv[++i];
            if (value != "0" && value != "1") throw std::runtime_error("--coop-offline-seat must be 0 or 1");
            fixtureSeat = value == "1" ? 1u : 0u;
        } else if (arg == "--coop-unproven") {
            unprovenOption = true;
        } else if (arg == "--coop-seats") {
            seatsOption = true;
        } else if (arg == "--coop-offline-compare") {
            if (i + 1 == argc) throw std::runtime_error("missing MP argument value");
            fixtureCompareFile = argv[++i];
        }
    }
    if (seatsOption) {
        if (fixtureSeat) throw std::runtime_error("--coop-seats cannot be combined with --coop-offline-seat");
        if (!enabled) throw std::runtime_error("--coop-seats requires --host or --join");
        coopMatch = true;
    }
    if (fixtureSeat) {
        if (enabled) throw std::runtime_error("--coop-offline-seat cannot be combined with --host or --join");
        if (userDirectory.empty()) throw std::runtime_error("--coop-offline-seat requires --mp-user-dir");
        enabled = coopMatch = true;
        hosting = *fixtureSeat == 0;
        offlineSeat = fixtureSeat;
    } else if (!fixtureCompareFile.empty()) throw std::runtime_error("--coop-offline-compare requires --coop-offline-seat");
    if (!enabled && userDirectory.empty()) return;
    if (userDirectory.empty()) throw std::runtime_error("MP requires a unique --mp-user-dir");
    std::filesystem::create_directories(userDirectory);
    // Immutable startup settings are copied once; all subsequent preference writes are private.
    // A lobby session starts from the preferences of the folder the game was using, then from the working directory's.
    for (const auto* name : {"prefs.cfg", "options.cfg", "orgprefs.cfg"}) {
        if (ownsUserDirectory && !previousUserDirectory.empty() && std::filesystem::exists(previousUserDirectory / name) && !std::filesystem::exists(userFile(name)))
            std::filesystem::copy_file(previousUserDirectory / name, userFile(name));
        if (std::filesystem::exists(name) && !std::filesystem::exists(userFile(name)))
            std::filesystem::copy_file(name, userFile(name));
    }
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
void onLobbyStart(void (*hook)()) { lobbyStartHook = hook; }
void endMission() {
    mc2::owner::matchSeats() = {};   // before the switch: every way out forgets the seats, so a solo mission hashes {0, none}
    mc2::options::matchSettings.reset();
    // takeLobbyStart precedes destruction of the empty front-end Mission object.
    switch (missionOrigin()) {
    case MissionOrigin::None: return;
    case MissionOrigin::Lobby:
        if (fromLobby) return;
        break;
    case MissionOrigin::CommandLine:
    case MissionOrigin::SinglePlayer: break;
    }
    // An agreed end of a lobby match with the link still up: the two players go back to the waiting room together.
    const bool keepRoom = missionOrigin() == MissionOrigin::Lobby && !matchStopped && endRowWritten && session &&
        session->error().empty() && !session->transportClosed();
    roomSession.reset();
    if (keepRoom) {
        session->resultReady();
        roomSession = std::move(session);
        roomIdentity = lobbyIdentity;
        roomEffects = lobbyEffects;
        roomHosting = hosting;
    }
    offlinePeer = nullptr;
    session.reset();
    if (!keepRoom) { clearMatchData(); matchRulesSet = false; }
    gate.reset();
    enabled = hosting = false;
    coopMatch = false;
    offlineSeat.reset();
    endpoint.clear();
    orderQueue = nullptr;
    delayed.clear();
    attempt = 0;
    scripting = false;
    admission.reset();
    playerSubmit = {};
    targetLookup = {};
    roster.clear();
    rosterWatchIds.clear();
    rosterSlots.clear();
    startingUnits.clear();
    missionIdentity = lobbyIdentity = {};
    missionHandshakePending = fromLobby = false;
    if (keepRoom) {
        lobbyReading = false; guestLookup.reset(); lobbyMeeting = false;
        lobbyEntries.clear(); lobbyFiles.clear(); lobbyEffects.clear();
        lobbyReadIndex = lobbyReadBytes = 0;
        lobbyPending.clear();
        lobby = {};
    } else closeLobby();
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
    lobbyReading = false;
    guestLookup.reset();
    lobbyMeeting = false;
    lobbyEntries.clear(); lobbyFiles.clear(); lobbyEffects.clear();
    lobbyReadIndex = lobbyReadBytes = 0;
    clearMatchData();
    // Back before Ready is a cancellation the host is told about; without the code it only sees a dead visitor.
    if (lobbyTransport && (!lobby.hosting || lobby.rematch) && !lobby.started && lobby.error.empty()) lobbyTransport->closeWith(Session::closeLeft);
    lobbyTransport.reset();
    roomSession.reset(); roomEffects.clear();
    lobbyPending.clear();
    lobby = {};
    restoreUserDirectory();
}
const LobbyState& lobbyState() { return lobby; }
const char* const restartText = "Restart the game and open Multiplayer before you load a campaign.";
// A mount too big for the lobby (a campaign's layers stay mounted) gets one plain sentence, not a raw limit text.
std::string lobbyReadText(const char* what) {
    const std::string_view text(what);
    return std::string(text);
}
std::string lobbyStopText(const SessionStopped& stopped) {
    // Only the transfer limit (a mount too big for the lobby) and a Leave get the restart sentence; every other reason is shown as it was.
    return stopped.reason.empty() || stopped.reason == transferLimitText ? std::string(restartText) : stopped.reason;
}
// Only the host times probes (measuredRtt); the guest falls back to the round trip of its own link, read once the link is up.
std::uint32_t lobbyRtt() {
    if (!lobbyConnected()) return 0;
    const std::uint32_t measured = lobbyTransport->measuredRtt();
    return measured ? measured : lobbyTransport->rtt();
}
bool lobbyConnected() { return lobbyTransport && !lobby.returning && lobbyTransport->connected() && lobby.error.empty(); }
bool enterRoom() {
    if (!roomSession) return false;
    lobby = {};
    lobby.hosting = roomHosting;
    lobby.mission = lastMission;
    lobby.rules = lastRules;
    lobby.playedMission = lastMission;
    lobby.playedRules = lastRules;
    lobby.opened = lobby.rematch = lobby.returning = true;
    lobbyTransport = std::move(roomSession);
    lobbyIdentity = roomIdentity;
    lobbyEffects = std::move(roomEffects);
    roomEffects.clear();
    lobbyBegan = std::chrono::steady_clock::now();
    matchStopped = false;
    coopOpen = true;
    lobbyTransport->leaveMission();
    return true;
}
namespace {
// Removes the stamp folders of earlier lobbies. Only a plain folder named by digits (our own stamp) directly in mp-sessions, never a link or
// junction, and only one whose owner.pid names THIS machine and a process that is gone and that nothing wrote to within a day. A folder with no
// mark (an older build), another machine's (one install on a share) or an unreadable one is never removed.
void pruneOldLobbyDirectories() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto& stateRoot = mc2::platform::runtimeStateRoot;   // the root the lobby creates its stamp folder under (below)
    const auto root = stateRoot.empty() ? fs::absolute("mp-sessions", ec) : stateRoot / "mp-sessions";
    if (ec || fs::symlink_status(root, ec).type() != fs::file_type::directory) return;
    const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(24);
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().native();
        if (name.empty() || !std::all_of(name.begin(), name.end(), [](auto c) { return c >= '0' && c <= '9'; })) continue;
        std::error_code entryError;
        if (fs::symlink_status(it->path(), entryError).type() != fs::file_type::directory || entryError) continue;
        std::string ownerHost;
        int ownerPid = 0;
        std::ifstream pidFile(it->path() / "owner.pid");
        if (!std::getline(pidFile, ownerHost) || !(pidFile >> ownerPid) || ownerPid <= 0) continue;
        if (ownerHost.empty() || ownerHost != mc2::platform::MachineName() || mc2::platform::ProcessAlive(ownerPid)) continue;
        pidFile.close();
        auto newest = fs::last_write_time(it->path(), entryError);
        bool linked = false;
        for (fs::directory_iterator child(it->path(), entryError), childEnd; !entryError && child != childEnd; child.increment(entryError)) {
            std::error_code childError;
            const auto type = fs::symlink_status(child->path(), childError).type();
            if (childError || (type != fs::file_type::regular && type != fs::file_type::directory)) { linked = true; break; }
            const auto written = fs::last_write_time(child->path(), childError);
            if (!childError && written > newest) newest = written;
        }
        if (entryError || linked || newest > cutoff) continue;
        fs::remove_all(it->path(), entryError);
    }
}
// The in-use mark pruneOldLobbyDirectories honours; a lobby that cannot write it must not run from an unmarked folder.
bool markLobbyDirectory(const std::filesystem::path& directory) {
    std::ofstream out(directory / "owner.pid");
    out << mc2::platform::MachineName() << '\n' << mc2::platform::ProcessId() << '\n';
    out.close();
    return !out.fail();
}
void prepareLobbyDirectory() {
    if (!explicitUserDirectory) {
        pruneOldLobbyDirectories();
        previousUserDirectory = userDirectory;
        ownsUserDirectory = true;
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        // The Linux package may sit on a read-only installation: its writable state root takes the session folders.
        const auto& stateRoot = mc2::platform::runtimeStateRoot;
        auto directory = (stateRoot.empty() ? std::filesystem::absolute("mp-sessions") : stateRoot / "mp-sessions").string() + "/" + std::to_string(stamp);
        auto exe = executable.string();
        std::string option = "--mp-user-dir";
        char* args[] = {exe.data(), option.data(), directory.data()};
        configure(3, args);
        if (!markLobbyDirectory(directory)) throw std::runtime_error("cannot mark the lobby folder in use");
    } else {
        // --mp-user-dir keeps one folder for the whole process, and endMission() dropped the last match's rows: read them again.
        scripted.clear();
        nextScript = forcedDesyncTick = delayMs = 0;
        readOrders();
    }
}
}
void openLobby(bool host, std::string_view address, std::string_view mission, std::string_view playerName) {
    closeLobby();
    lobby.hosting = host;
    lobby.mission = mission;
    try {
        if (enabled) throw std::runtime_error("MP mission already active");
        if (!gate::get<"MC2_DETERMINISTIC_RNG">()) throw std::runtime_error(rngRequired);
        if (!simulationTarget) throw std::runtime_error(unsupportedTarget);
        prepareLobbyDirectory();
        lobbyIdentity = localIdentity(executableHash(), "lobby", playerName);
        modFiles.clear();
        lobbyEntries = simEntries();
        if (lobbyEntries.empty()) fail("simulation manifest is empty");
        endpoint = address;
        lobbyReading = true;
        lobby.preparing = true;
        lobbyBegan = std::chrono::steady_clock::now();
    } catch (const std::exception& error) { lobby.error = lobbyReadText(error.what()); }
    catch (const SessionStopped& stopped) { lobby.error = lobbyStopText(stopped); status = 0; }
    if (!lobby.error.empty()) {
        lobbyTransport.reset();
        restoreUserDirectory();
    }
}
namespace {
// MC2_MP_STUN=loopback: two copies on one PC meet on 127.0.0.1 with no STUN server and no router; else MC2_MP_STUN="host:port,host:port"
// replaces the two built-in STUN servers.
std::string internetStunSetting() {
#ifdef MC2_NET_RUNTIME_TESTS
    return {};   // the unit build has no gate table
#else
    return gate::str<"MC2_MP_STUN">();
#endif
}
bool internetLoopback() {
    return internetStunSetting() == "loopback";
}
// MC2_MP_STUN=relay (test): no direct packets at all; the relay carries the match or the match does not start.
bool internetForceRelay() {
    return internetStunSetting() == "relay";
}
std::vector<std::string> internetStunServers() {
    std::vector<std::string> servers;
    const std::string value = internetStunSetting();
    if (value.empty() || internetLoopback() || internetForceRelay()) return servers;
    std::string_view text(value);
    while (!text.empty() && servers.size() < 3) {
        const auto comma = text.find(',');
        servers.emplace_back(text.substr(0, comma));
        text = comma == text.npos ? std::string_view{} : text.substr(comma + 1);
    }
    return servers.size() == 2 ? servers : std::vector<std::string>{};
}
class SessionNat final : public InternetNat {
public:
    bool ready() override { return lobbyTransport && lobby.opened && lobby.error.empty(); }
    bool opening() override { return lobby.preparing && lobby.error.empty(); }
    std::uint16_t localPort() override { return lobbyTransport ? lobbyTransport->boundPort() : 0; }
    bool peerPresent() override { return lobbyTransport && !lobbyTransport->transportClosed(); }
    void natStart() override {
        if (lobbyTransport && !internetLoopback()) lobbyTransport->natStart(internetStunServers(), true);
    }
    Session::NatReport natReport() override {
        if (internetLoopback()) {
            Session::NatReport report;
            report.stunDone = true;
            report.publicEndpoint = "127.0.0.1:" + std::to_string(localPort());
            return report;
        }
        return lobbyTransport ? lobbyTransport->natReport() : Session::NatReport{};
    }
    void meet(std::uint64_t number, std::vector<std::string> partner) override {
        if (!lobbyTransport) return;
        // The relay test switch must not fall back to the direct way when the service offers no relay: that meeting fails.
        if (internetForceRelay()) lobbyTransport->meetWithRelay(number, std::move(partner), true);
        else lobbyTransport->meet(number, std::move(partner));
    }
    void meetWithRelay(std::uint64_t number, std::vector<std::string> partner) override {
        if (!lobbyTransport) return;
        lobbyTransport->meetWithRelay(number, std::move(partner), internetForceRelay());
        // The host needs the relay server's address; the name is looked up off the main thread and handed over by meetingReport().
        if (lobby.hosting && !relayName) {
            relayName = std::make_shared<Lookup>();
            std::thread([state = relayName] {
                const auto address = Session::resolveIpv4(relayServerName, relayServerPort);
                std::lock_guard lock(state->m);
                state->address = address;
                state->done = true;
            }).detach();
        }
    }
    void configureRelay(TurnCredentials credentials, std::string_view offer) override {
        if (lobbyTransport) lobbyTransport->configureRelay(std::move(credentials), offer);
    }
    Session::MeetingReport meetingReport() override {
        if (!lobbyTransport) return {};
        bool lookupFailed = false;
        if (relayName) {
            std::lock_guard lock(relayName->m);
            if (relayName->done && !relayName->address.empty()) lobbyTransport->relayServer(relayName->address);
            lookupFailed = relayName->done && relayName->address.empty();
        }
        if (lookupFailed) relayName.reset();   // a failed lookup is not kept: the next hosted meeting looks the name up again
        return lobbyTransport->meetingReport();
    }
    void natCancel() override { if (lobbyTransport) lobbyTransport->natCancel(); }
    void openLobby(bool host, std::string_view mission, std::string_view playerName) override { openMeetingLobby(host, mission, playerName); }
private:
    static constexpr const char* relayServerName = "turn.cloudflare.com";
    static constexpr std::uint16_t relayServerPort = 3478;
    struct Lookup { std::mutex m; std::string address; bool done = false; };
    std::shared_ptr<Lookup> relayName;
};
}
InternetNat& internetNat() {
    static SessionNat nat;
    return nat;
}
void openMeetingLobby(bool host, std::string_view mission, std::string_view playerName) {
    openLobby(host, internetLoopback() ? "127.0.0.1:0" : "0.0.0.0:0", mission, playerName);
    lobbyMeeting = true;   // after openLobby, whose closeLobby clears it
}
std::string internetBuildText() { return simListKey(simulationRules, executableHash()); }
std::string replayContent(std::size_t& files, std::uint64_t& bytes) { return replayContentImpl(files, bytes); }
std::string replayMatchText() { return replayMatchTextImpl(); }
// Reads the next lobby files in manifest order: at least 8, then more while the time budget lasts.
void readLobbyBatch(std::chrono::milliseconds budget) {
    const auto began = std::chrono::steady_clock::now();
    const auto minimum = (std::min)(lobbyReadIndex + 8, lobbyEntries.size());
    while (lobbyReadIndex < lobbyEntries.size() &&
           (lobbyReadIndex < minimum || std::chrono::steady_clock::now() - began < budget))
        readSimFile(lobbyEntries[lobbyReadIndex++], lobbyFiles, lobbyReadBytes, lobbyEffects);
}
// The waiting room's two names: the local one from the identity and the other from its hello.
static void updateLobbyNames() {
    const auto local = playerDisplayName(lobbyIdentity.playerName, lobby.hosting);
    std::optional<Identity> peer;
    if (lobbyTransport) peer = lobbyTransport->peerIdentity();
    if (lobby.hosting) {
        lobby.hostName = local;
        lobby.guestName = peer ? playerDisplayName(peer->playerName, false) : std::string("Player 2");
    } else {
        lobby.guestName = local;
        lobby.hostName = peer ? playerDisplayName(peer->playerName, true) : std::string("Host");
    }
    lobby.dataKb = lobby.hosting ? lobbyIdentity.dataKb : peer ? peer->dataKb : 0;
    lobby.packsNote = peer ? packsDifference(lobbyIdentity.packs, peer->packs) : std::string();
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
            if (!lobbyEntries.empty()) lobby.percent = static_cast<unsigned>(100 * lobbyReadIndex / lobbyEntries.size());
            // A typed computer name (not an address) is resolved first, without blocking the frame; the open() below then gets the address.
            const auto colon = endpoint.rfind(':');
            const std::string host = endpoint.substr(0, colon);
            const bool named = !lobby.hosting && !lobbyMeeting && !host.empty() &&
                host.find_first_not_of("0123456789.") != std::string::npos;
            bool waitingForName = false;
            if (lobbyReadIndex == lobbyEntries.size() && named) {
                if (!guestLookup) {
                    guestLookup = std::make_shared<GuestLookup>();
                    guestLookupBegan = std::chrono::steady_clock::now();
                    unsigned port = 23460;
                    if (colon != std::string::npos) {   // as Session::open reads it: the whole suffix has to be the number
                        const char* first = endpoint.data() + colon + 1;
                        const auto parsed = std::from_chars(first, endpoint.data() + endpoint.size(), port);
                        if (parsed.ec != std::errc{} || parsed.ptr != endpoint.data() + endpoint.size()) port = 0;
                    }
                    if (!port || port > 65535) { guestLookup.reset(); throw std::runtime_error("invalid MP endpoint (IP:port or PC name:port required)"); }
                    std::thread([state = guestLookup, host, port] {
                        const auto address = Session::resolveIpv4(host, static_cast<std::uint16_t>(port));
                        std::lock_guard lock(state->m);
                        state->address = address;
                        state->done = true;
                    }).detach();
                }
                std::lock_guard lock(guestLookup->m);
                if (guestLookup->done) {
                    if (guestLookup->address.empty()) throw std::runtime_error("That computer name could not be found. Check the name, or use the address of the other PC.");
                    endpoint = guestLookup->address;
                } else if (std::chrono::steady_clock::now() - guestLookupBegan >= std::chrono::seconds(15)) {
                    throw std::runtime_error("The computer name was not answered within 15 seconds. Use the address of the other PC instead.");
                } else waitingForName = true;
            }
            if (lobbyReadIndex == lobbyEntries.size() && !waitingForName) {
                guestLookup.reset();
                finishMods(lobbyIdentity);
                lobbyIdentity.content = simDataHash(lobbyFiles);
                lobbyIdentity.destructionEffects = destructionEffectsHash(lobbyEffects);
                lobbyIdentity.dataKb = static_cast<std::uint32_t>((std::min<std::size_t>)(lobbyReadBytes / 1024, 0xffffffffu));
                lobbyTransport = std::make_unique<Session>();
                lobbyTransport->useProtocol(protocolNumber);
                if (lobbyMeeting) lobbyTransport->openForMeeting(lobby.hosting, endpoint, lobbyIdentity, std::move(lobbyFiles), matchCacheBase());
                else lobbyTransport->open(lobby.hosting, endpoint, lobbyIdentity, std::move(lobbyFiles), matchCacheBase());
                lobbyTransport->setLocalKeys(modKeys);
                lobby.opened = true;
                if (lobby.hosting) lobby.rules = {lobbyIdentity.difficulty, lobbyIdentity.unlimitedAmmo};
                lobby.preparing = false;
                lobbyReading = false;
                lobbyEntries.clear();
            }
        } catch (const std::exception& error) { lobby.error = lobbyReadText(error.what()); }
        catch (const SessionStopped& stopped) { lobby.error = lobbyStopText(stopped); status = 0; }
        if (!lobby.error.empty()) {
            lobbyReading = false; lobby.preparing = false; lobbyEntries.clear(); lobbyFiles.clear();
            lobbyTransport.reset(); restoreUserDirectory();
        }
    }
    if (!lobbyTransport || lobby.started) return;
    if (!matchDataMounted && lobbyDataReady(*lobbyTransport)) {
        // mountMatchData re-hashes the cache and throws when a file changed: a lobby error, not an uncaught exception.
        try { useMatchData(*lobbyTransport, lobbyIdentity); }
        catch (const std::exception& error) {
            lobby.error = error.what();
            lobbyTransport.reset(); restoreUserDirectory();
            return;
        }
    }
    if (lobby.returning && lobbyTransport->inRoom()) lobby.returning = false;
    if (!lobby.returning)
        for (const auto& packet : lobbyTransport->pump()) {
            if (lobby.started) lobbyPending.push_back(packet);
            else lobby.receive(packet);
        }
    if (lobby.hosting && !lobby.returning) lobby.advance();
    if (lobbyConnected()) for (const auto& packet : lobby.outbox) lobbyTransport->send(packet);
    lobby.outbox.clear();
    updateLobbyNames();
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
        lobby.closeCode = lobbyTransport->peerCloseCode();
        lobby.offered = lobby.localReady = lobby.peerReady = lobby.started = lobby.opened = false;
        lobby.notice.clear();
        lobbyTransport.reset();
        lobbyPending.clear();
        clearMatchData();
        restoreUserDirectory();
    }
}
void setLocalPacks(std::string_view packs) { localPacks = cleanPacks(packs); }
void lobbyReady(bool value) {
    if (!lobbyConnected()) return;
    const auto packet = lobby.ready(value);
    if (!packet.empty()) lobbyTransport->send(packet);
}
void lobbyChange(std::string_view mission, LobbyState::Rules rules) {
    if (!lobbyConnected()) return;
    const auto packet = lobby.change(mission, rules);
    if (!packet.empty()) lobbyTransport->send(packet);
}
void lobbyStart() {
    if (!lobbyConnected()) return;
    const auto packet = lobby.start();
    if (!packet.empty()) lobbyTransport->send(packet);
}
std::string takeLobbyStart() {
    if (!lobby.started || !lobbyTransport || !lobby.error.empty()) return {};
    if (lobbyMeeting) lobbyTransport->natCancel(true);   // the match has started: no more STUN or meeting packets; the router mapping stays until the session ends
    session = std::move(lobbyTransport);
    session->missionLoading(true);
    hosting = lobby.hosting;
    enabled = fromLobby = true;
    origin = MissionOrigin::Lobby;
    coopOpen = false;
    auto mission = std::move(lobby.mission);
    lastMission = mission; lastRules = matchRules = lobby.rules; matchRulesSet = true;
    matchNames = {lobby.hostName, lobby.guestName};
    lobby = {};
    if (lobbyStartHook) lobbyStartHook();
    return mission;
}
int exitStatus() { return status; }
StopReason stopReason(std::string_view error, std::uint32_t peerCloseCode) {
    if (error == Session::loadStalled) return StopReason::LoadStall;
    if (error == unconfirmedOutcome) return StopReason::Unconfirmed;
    if (error == progressTimeout(true, 120000)) return StopReason::PeerStall;   // the loading timeout stays a fault of its own
    if (error.starts_with("MP_DESYNC") || error.starts_with("MP terminal step or outcome")) return StopReason::Desync;
    if (error.starts_with("The two players ") || error.starts_with("protocol version mismatch")) return StopReason::Version;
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
    case StopReason::LoadStall: return "load_stall";
    case StopReason::PeerStall: return "peer_stall";
    case StopReason::Unconfirmed: return "unconfirmed";
    case StopReason::Fault: break;
    }
    return "fault";
}
std::string stopSentence(const StopNotice& notice) {
    if (!notice.refusal.empty()) return notice.refusal;
    switch (notice.reason) {
    case StopReason::Lost: return notice.peerName.empty() ? "The connection to the other player was lost." : "The connection to " + notice.peerName + " was lost.";
    case StopReason::Left: return notice.peerName.empty() ? "The other player left the match." : notice.peerName + " left the match.";
    case StopReason::Desync: return "The two games no longer matched, so the match was stopped. Details: " + notice.log;
    case StopReason::Version: return "The two games cannot use the same multiplayer rules.";
    case StopReason::Self: return {};
    case StopReason::LoadStall: return Session::loadStalled;
    case StopReason::Unconfirmed: return "The match ended, but the other player's game did not confirm the result, so no result is shown.";
    case StopReason::PeerStall: return "The match stopped because the other player's game made no agreed progress for two minutes.";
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
    matchStopped = true;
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
bool coopSeats() { return coopMatch; }
bool coopFixture() { return offlineSeat.has_value(); }
bool coopUnproven() { return unprovenOption && !fromLobby; }
void refuseCoopStart(std::string_view mission, int eligible) {
    const char* why = mc2::owner::coopRefusal(mission, coopUnproven(), eligible, mc2::owner::matchSeats().commander[1]);
    if (why) stop(why);
    if (!mc2::owner::missionProven(mission) && trace) trace << "UNPROVEN mission=" << mission << '\n' << std::flush;
}
void agreeSeats(std::uint32_t partCommanderMask) {
    if (!coopSeats()) return;
    mc2::owner::Seats seats;
    if (!mc2::owner::pairSeats(partCommanderMask, seats)) stop(mc2::owner::noFreeCommander);
    mc2::owner::matchSeats() = seats;
}
namespace {
std::unique_ptr<Lockstep> makeGate() {
    if (coopSeats() && mc2::owner::matchSeats().commander[1] == mc2::owner::none) fail("co-op seats not set before the first step");
    return std::make_unique<Lockstep>(localSlot(), offlinePeer ? offlinePeer->delay() : session->inputDelay(), &mc2::owner::matchSeats());
}
}
void missionLoadCheckpoint() {
    if (session && !gate) session->loadCheckpoint();
}
void beginMission(std::string_view mission, std::uint32_t seed) {
    // A solo mission after a match does not inherit the headless end latch.
    if (!enabled) { origin = MissionOrigin::SinglePlayer; missionRunning = true; endRowWritten = false; return; }
    if (missionRunning) fail("MP mission already active");
    missionRunning = true;
    matchStopped = false;
    lastHashTick = 0; terminalWritten = endRowWritten = false; lastObjectiveRow.clear();
    if (!fromLobby) origin = MissionOrigin::CommandLine;
    // Equal gate settings alone cannot make two wall-clock seeds agree.
    if (!gate::get<"MC2_DETERMINISTIC_RNG">()) fail(rngRequired);
    if (!simulationTarget) fail(unsupportedTarget);
    // One overall rendezvous cap, including local cold loading and identity work.
    began = lastProgress = std::chrono::steady_clock::now();
    if (session && !fromLobby) fail("MP mission replacement is not supported");
    // Every lobby match of one folder keeps its own trace: the first is session.trace (what the proof readers know), then session-2.trace...
    traceName = "session.trace";
    for (unsigned number = 2; fromLobby && std::filesystem::is_regular_file(userFile(traceName)); ++number)
        traceName = "session-" + std::to_string(number) + ".trace";
    trace.open(userFile(traceName), std::ios::trunc);
    if (!trace) fail("cannot open MP trace");
    // orders.txt is read for every match: the first match's end cleared the rows.
    try { readOrders(); } catch (const std::exception& error) { fail(error.what()); }
    // The lobby identity already carries the values this peer had when it opened.
    Identity identity = fromLobby ? lobbyIdentity : localIdentity(executableHash(), mission);
    identity.playerName.clear();   // the mission hello is recorded with the session: no name in any file
    identity.mission = mission;
    identity.seed = seed;
    // A game with seats and one without must not meet: the mark changes the executable identity, so checkHello refuses a mixed pair
    // ("different simulation settings") before the first step. The same mark on both sides is the same match mode.
    if (coopMatch && !offlineSeat && !fromLobby) identity.executable.back() ^= 0x5a;
    identity.roster = rosterTargetCount; // both peers must top up the same roster (checkHello refuses a mismatch)
    SimFiles files;
    if (!fromLobby) {
        files = readSimFiles(identity);
        identity.content = simDataHash(files);
    }
    for (const auto& component : identity.components) if (!component.name.starts_with(modComponentPrefix))   // the digest lines leave out mod components; only the refusal sentence names a mod
        trace << "CONTENT " << component.name << ' ' << digestText(component.digest) << '\n';
    trace << "SIMULATION rules=" << simulationRules << " target=" << simulationTarget << " source=" << simSourceHash()
          << " changed=" << simSettingsText() << '\n';
    trace << "IDENTITY executable=";
    for (const auto byte : identity.executable) trace << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
    trace << " content=";
    for (const auto byte : identity.content) trace << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
    trace << std::dec << " mission=" << mission << " seed=" << seed << '\n' << std::flush;
    if (fromLobby) {
        if (identity.executable != simCodeHash()) fail("The two players must reconnect after changing simulation settings.");
        // Leaving the menu can rebuild the effect library after the first hello.
        identity.destructionEffects = destructionEffectsHash(lobbyEffects);
        identity.syncData = false; // Revalidate the installed match hash, not another transfer.
        applyMatchSettings(identity, session->peerIdentity());
        missionIdentity = identity;
        missionHandshakePending = true;
        session->send(hello(identity, protocolNumber));
        fromLobby = false;
    } else if (offlineSeat) {
        // No socket, transfer or hello: the other seat is in this process and the files are this game's own.
        auto peer = std::make_unique<OfflinePeer>(localSlot(), inputDelay, identity, &mc2::owner::matchSeats());
        offlinePeer = peer.get();
        session = std::move(peer);
        refusalsReported = 0;
        trace << "OFFLINE_SEAT slot=" << localSlot() << '\n' << std::flush;
        applyMatchSettings(identity, session->peerIdentity());
    } else {
        session = std::make_unique<Session>();
        session->useProtocol(protocolNumber);
        refusalsReported = 0;
        try { session->open(hosting, endpoint, identity, std::move(files), matchCacheBase()); session->setLocalKeys(modKeys); }
        catch (const std::exception& error) { fail(error.what()); }
        session->missionLoading(true);
        trace << "LISTENING\n" << std::flush;
#ifndef MC2_NET_RUNTIME_TESTS
        for (bool mounted = false; !mounted;) {
            // An installed import has no transfer or cache to mount. Its
            // accepted hello already proves that both manifests match.
            while (identity.syncData ? !session->dataReady() : !session->peerIdentity()) {
                graphics::pump_loading_events();
                reportRefusal();
                if (!session->error().empty()) { reportRefusal(); fail(session->error()); }
                if (std::chrono::steady_clock::now() - began >= std::chrono::seconds(600))
                    fail("simulation data sync timeout (600 seconds)");
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            if (!identity.syncData) break;
            try { mounted = useMatchData(*session, identity); }   // false: the visitor left meanwhile, wait for the next
            catch (const std::exception& error) { fail(error.what()); }   // a changed match cache stops the match like open() above
        }
        if (!identity.syncData) trace << "IMPORT local files verified, file transfer disabled\n";
        trace << "SIM_DATA verified=" << digestText(identity.content) << '\n' << std::flush;
        applyMatchSettings(identity, session->peerIdentity());
#endif
    }
    const auto& selected = identity.capabilities;
    trace << "CAPABILITIES rules=" << selected.maxRules << " players=" << selected.maxPlayers
          << " transfers=" << selected.transfers << " roster=" << selected.rosters << '\n';
    trace << "SETTINGS difficulty=" << identity.difficulty << " unlimited_ammo=" << identity.unlimitedAmmo
          << " cpu_phong_retire=" << identity.cpuPhongRetire << " real_los=" << identity.realLos
          << " aoe_style=" << identity.aoeStyle << '\n' << std::flush;
    std::fprintf(stderr, "Multiplayer: slot=%u mission=%s seed=%u awaiting peer\n", localSlot(), identity.mission.c_str(), seed);
}
std::uint32_t rosterTarget() { return rosterTargetCount; }
void setGroupLookup(GroupLookup lookup) { groupLookup = std::move(lookup); }
void setUnitLookup(UnitLookup lookup) { unitLookup = std::move(lookup); }
void setRoster(std::vector<sim::ObjectRef> initial, std::vector<std::uint32_t> watchIds, std::vector<std::uint32_t> slots) {
    if (initial.size() != watchIds.size()) fail("MP roster identity mismatch");
    if (!slots.empty() && slots.size() != initial.size()) fail("MP roster owner mismatch");
    roster = std::move(initial); rosterWatchIds = std::move(watchIds); rosterSlots = std::move(slots);
}
void combatEvent(std::string_view event, std::uint32_t attacker, std::uint32_t target, float damage) {
    if (!enabled || !gate || !trace) return;
    const auto found = std::ranges::find(rosterWatchIds, attacker);
    if (found == rosterWatchIds.end()) return;
    const auto index = static_cast<std::uint32_t>(found - rosterWatchIds.begin());
    trace << "B " << nextTick() << ' ' << rosterOwner(index, roster.size())
          << ' ' << event << ' ' << attacker << ' ' << target << ' ' << damage << '\n' << std::flush;
}
bool owns(sim::ObjectRef ref, std::uint32_t slot) {
    // A runtime reference carries its watch ID in generation. Admission also
    // resolves the handle and verifies the incarnation before trusting it.
    if (ref.slot & 0x80000000u) return unitSlot(ref.generation) == slot;
    const auto found = std::ranges::find(roster, ref);
    return rosterOwner(static_cast<std::size_t>(found - roster.begin()), roster.size()) == slot;
}
void setStartUnits(std::vector<StartUnit> units) { startingUnits = std::move(units); }
const std::vector<StartUnit>& startUnits() { return startingUnits; }
void startUnitRemoved(std::uint32_t watchId, bool down, int kills) {
    if (const auto found = std::ranges::find(startingUnits, watchId, &StartUnit::watchId); found != startingUnits.end())
        found->removed = true, found->removedDown = down, found->removedKills = kills;
}
std::uint32_t unitSlot(std::uint32_t watchId) {
    const auto found = std::ranges::find(rosterWatchIds, watchId);
    return rosterOwner(static_cast<std::size_t>(found - rosterWatchIds.begin()), rosterWatchIds.size());
}
bool selectable(std::uint32_t watchId) {
    // Presentation-only: the other player's lance stays visible but never takes this peer's selection (the sim never reads it).
    const auto found = std::ranges::find(rosterWatchIds, watchId);
    // A unit outside the roster (a rescued reinforcement) is admitted for slot 0 only; selection has to agree with admission.
    if (found == rosterWatchIds.end()) return rosterWatchIds.empty() || unitSlot(watchId) == localSlot();
    return owns(roster[static_cast<std::size_t>(found - rosterWatchIds.begin())], localSlot());
}
bool selectable(std::uint32_t watchId, int commanderId) {
    if (coopSeats() && mc2::owner::matchSeats().commander[1] != mc2::owner::none)
        return mc2::owner::matchSeats().seatOf(commanderId) == static_cast<int>(localSlot());
    return selectable(watchId);
}
bool submitLocal(sim::OrderEnvelope envelope) {
    for (auto ref : envelope.recipients) if (!owns(ref, localSlot())) return false;
    // A modifier release completes orders already queued before the pause.
    if (!scripting && session && session->recovery().seconds &&
        envelope.payload.kind != sim::OrderKind::WaypointsDone) return false;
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
        if (packet.empty()) {
            // The replacement can be proven before the first step: the gate is made here, the marker is its first input.
            if (!gate && session->connected() && !missionHandshakePending) gate = makeGate();
            if (gate) acceptPacket(packet);
            continue;
        }
        if (LobbyState::isPacket(packet)) continue; // A Ready update can cross the host's committed Start.
        if (missionHandshakePending) {
            Identity peer;
            const auto error = checkHello(packet, missionIdentity, &peer, protocolNumber);
            if (!error.empty()) fail(error);
            // This second hello echoes the rules both peers used for loading.
            if (peer.difficulty != missionIdentity.difficulty || peer.unlimitedAmmo != missionIdentity.unlimitedAmmo ||
                peer.cpuPhongRetire != missionIdentity.cpuPhongRetire || peer.realLos != missionIdentity.realLos ||
                peer.aoeStyle != missionIdentity.aoeStyle || peer.cameraView != missionIdentity.cameraView ||
                peer.cameraFov != missionIdentity.cameraFov) fail("MP match rules changed during loading");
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
                gate = makeGate();
            }
            gate->receive(packet);
        }
    }
    if (!gate && session->connected() && !missionHandshakePending) {
        gate = makeGate();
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
        for (const auto& packet : session->pump()) if (packet.empty() || !LobbyState::isPacket(packet)) acceptPacket(packet);
        if (!gate->ready() || session->peerCloseCode() == Session::closeDesync) gate->stop(session->error());
    }
    if (gate) checkError();
    if (gate && gate->resuming() && gate->resumed()) {
        // Both games stand on the same step with the same hashes: the pause ends, and its 60 s are given back.
        gate->endResume();
        session->recovered(attempt);
        lastProgress = endBegan = std::chrono::steady_clock::now();
        trace << "RESUMED attempt=" << attempt << " tick=" << gate->completed() << '\n' << std::flush;
    }
    if (recoveryPaused()) {
        // Nothing runs, but the state and the replay go out and the other game's come in; the stop watch waits.
        flushOutgoing();
        lastProgress = std::chrono::steady_clock::now();
        return false;
    }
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
    scripting = true;
    scriptOrders(due && gate->ready());
    scripting = false;
    gate->seal();
    flushOutgoing();
    if (offlinePeer) {   // the other seat seals after this game's batch arrived and answers at once
        offlinePeer->sealOther();
        for (const auto& packet : offlinePeer->pump()) gate->receive(packet);
    }
    if (!due || !gate->ready()) return false;
    auto agreed = gate->beginTick();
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
        if (offlinePeer) trace << "FIXTURE_ADMIT source=" << source << " sequence=" << sequence << " apply=" << tick << '\n' << std::flush;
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
    if (gate && (scripting || !session->recovery().seconds)) gate->requestSkip();
    return true;                   // an MP match never reads the key: before the barrier the request is dropped
}
bool movieSkipAgreed() { return enabled && skipAgreedNow; }
// The gap is open and the game is not running through steps of the other one's it still lacks.
bool recoveryPaused() {
    if (!enabled || !session || !gate) return false;
    const auto gap = session->recovery();
    return gap.seconds && (gap.attempt != attempt || !gate->catchingUp());
}
const std::string& matchPlayerName(bool host) { return matchNames[host ? 0 : 1]; }
std::string waitingText() {
    const auto seconds = session ? session->recovery().seconds : 0u;
    if (!seconds) return "Waiting for other player";
    std::string name = "the other player";
    if (session->peerIdentity()) name = matchNames[hosting ? 1 : 0];
    return "CONNECTION LOST\nWaiting for " + name + ": " + std::to_string(seconds) + " s";
}
bool waitingForPeer() {
    // Runtime and UI state are main-thread-only; the transport exposes copied snapshots.
    if (enabled && session && !endRowWritten && session->recovery().seconds) return true;
    return enabled && session && (!gate || std::chrono::steady_clock::now() - lastProgress >= std::chrono::milliseconds(500));
}
bool submissionReady() { return !enabled || (session && session->connected() && gate && !session->recovery().seconds); }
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
        std::string selected, bar;
        for (std::size_t i = 0; i < units.size() && i < roster.size(); ++i) {
            if (units[i].onBar) bar += (bar.empty() ? "" : ",") + std::to_string(i);
            trace << "UNIT " << tick << ' ' << i << " part=" << units[i].part << " kind=" << (units[i].mech ? "mech" : "vehicle")
                << " owner=" << (owns(roster[i], 1) ? 1 : 0) << " usable=" << (units[i].usable ? 1 : 0)
                << " pos=" << std::fixed << std::setprecision(1) << units[i].x << ',' << units[i].y << std::defaultfloat << '\n';
            if (units[i].selected) selected += (selected.empty() ? "" : ",") + std::to_string(i);
        }
        // SELECTED and BAR: what this PC's selection and force group bar hold now (every 300 steps too, so a real drag shows).
        trace << "SELECTED slot=" << localSlot() << " after=" << tick << " units=" << (selected.empty() ? "none" : selected) << '\n';
        trace << "BAR slot=" << localSlot() << " after=" << tick << " units=" << (bar.empty() ? "none" : bar) << '\n';
        trace << std::flush;
    }
    if (offlinePeer) offlinePeer->answer(wireHash);   // the other seat agrees with what this seat computed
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
    if (offlinePeer) offlinePeer->end(outcome);
    if (gate && session) { gate->finishMission(outcome); flushOutgoing(); checkError(); }
    else endRowWritten = true;   // no other game to wait for
}
// The second fixture run: its own H rows against those of the first run, printed once at the agreed end.
static void reportFixture() {
    if (fixtureCompareFile.empty()) return;
    std::ifstream first(fixtureCompareFile), second(userFile(traceName));   // path-audit: loose-only (MP proof user dir)
    const auto verdict = first && second ? compareFixtureTraces(first, second) : std::string("[COOP_FIXTURE v1] unusable reason=trace file not readable");
    trace << verdict << '\n' << std::flush;
    std::fprintf(stderr, "%s\n", verdict.c_str());
}
bool pumpMissionEnd() {
    if (!terminalWritten) return true;  // nothing to agree on (no T row could be written): the result is not held back
    if (endRowWritten) return true;
    for (const auto& packet : session->pump()) if (packet.empty() || !LobbyState::isPacket(packet)) acceptPacket(packet);
    if (gate->resuming() && gate->resumed()) {
        gate->endResume();
        session->recovered(attempt);
        trace << "RESUMED attempt=" << attempt << " tick=" << gate->completed() << '\n' << std::flush;
    }
    flushOutgoing();
    checkError();   // a different last hash or outcome stops this game too
    const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - endBegan).count();
    // Read the disconnect once. A peer reporting divergence is not a lost link,
    // even if its final packet never arrived.
    const auto error = session->error();
    if (!error.empty() && session->peerCloseCode() == Session::closeDesync) fail(error);
    // A paused match keeps its end open for the whole gap, unless both ends are in and the other game holds ours.
    const auto gap = session->recovery();
    // Done only once the other game has our end too: it needs our history until then, should the link break before that.
    const bool finished = gate->endAgreed() && delayed.empty() && (gap.delivered || gate->peerHasEnd()) && !gate->resuming();
    if (gap.seconds && error.empty() && !finished) {
        endBegan = std::chrono::steady_clock::now();
        return false;
    }
    if (endWaitDone(finished, !error.empty(), static_cast<std::uint64_t>(age))) {
        // A timeout or a lost link must not drop the tail the proof delay still holds.
        while (!delayed.empty()) { session->send(delayed.front().bytes); delayed.pop_front(); }
        trace << "END agreed=" << (gate->endAgreed() ? 1 : 0) << " link=" << (error.empty() ? "open" : "lost")
              << " wait_ms=" << age << '\n' << std::flush;
        // A match the other player left, or never confirmed, has no result both games share: the player is told why (the stop
        // sentence), not handed an ordinary result. --host/--join keeps its exit-code path.
        // The other game's own unconfirmed stop closes its link with closeFault: that is the same unconfirmed end, not a fault.
        if (!finished && origin == MissionOrigin::Lobby)
            fail(error.empty() || gap.expired || session->peerCloseCode() == Session::closeFault ? unconfirmedOutcome : error);   // 60 s of gap without the other end: unconfirmed, not lost
        endRowWritten = true;
        reportFixture();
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
    std::optional<Identity> peer;
    std::optional<Refusal> lastRefusal() const override { return refusal; }
    std::optional<Identity> peerIdentity() const override { return peer; }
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
    Recovery gap;
    Recovery recovery() const override { return gap; }
    void recovered(unsigned) override { gap = {}; }
};
struct RuntimeAdmission final : sim::OrderAdmissionValidator {
    bool permitted(const sim::OrderSource&, const sim::OrderEnvelope&) const override { return true; }
};
}
static std::string testScratch(std::string_view name);
// 1784: a gap that is open stops the game before the next step, never inside one; Leave and the expiry work in it, and the end waits.
void testResumeGap() {
    std::vector<save::Bytes> sent;
    sim::TacticalOrderQueue queue;
    const auto previous = userDirectory;
    userDirectory = std::filesystem::temp_directory_path() / testScratch("mc2-mp-resume-gap-test");
    std::filesystem::create_directories(userDirectory);
    struct Cleanup {
        std::filesystem::path previous;
        ~Cleanup() { endMission(); std::filesystem::remove_all(userDirectory); userDirectory = previous; status = 0; }
    } cleanup{previous};
    content::resetMission();
    enabled = true;
    origin = MissionOrigin::CommandLine;
    missionHandshakePending = false;
    lastProgress = std::chrono::steady_clock::now();
    session = std::make_unique<RecordedSession>(sent);
    auto* recording = static_cast<RecordedSession*>(session.get());
    gate = std::make_unique<Lockstep>(0);
    bindQueue(queue, std::make_unique<RuntimeAdmission>(), {}, {});
    Lockstep peer(1);
    recording->incoming = peer.takeOutgoing();
    recording->gap = {40, 1, false, true};
    CHECK_FALSE(prepareTick(true));   // before a step: it waits, no stop
    CHECK(gate->completed() == 0);
    CHECK(waitingText().find("CONNECTION LOST\nWaiting for ") == 0);
    CHECK(waitingText().find(": 40 s") != std::string::npos);
    recording->gap = {};
    REQUIRE(prepareTick(true));       // the gap closed: the step runs
    recording->gap = {40, 1, false, true};
    CHECK_NOTHROW(stateHashes(1, StateHash{}));   // inside the step: it is finished and written
    CHECK(lastHashTick == 1);
    CHECK_FALSE(prepareTick(true));   // after it: the next one waits
    SUBCASE("only the waypoint release passes the recovery pause") {
        hosting = true;
        roster = {{1, 1}};
        sim::OrderEnvelope order;
        order.recipients = roster;
        CHECK_FALSE(submitLocal(order));
        order.payload.kind = sim::OrderKind::WaypointsDone;
        CHECK(submitLocal(order));
    }
    SUBCASE("the expiry stops with the lost sentence and tells the other game") {
        gate = std::make_unique<Lockstep>(0);   // no step held from the other game: the stop is at once
        lastProgress = std::chrono::steady_clock::now();
        recording->gap = {0, 1, true, true};
        recording->fault = "MP peer disconnected";
        CHECK_THROWS_AS(prepareTick(true), SessionStopped);
        CHECK(RecordedSession::closedWith == Session::closeLost);
        CHECK(status == 3);
    }
    SUBCASE("Leave while paused tells the other game left") {
        CHECK_THROWS_AS(leaveMatch(), SessionStopped);
        CHECK(RecordedSession::closedWith == Session::closeLeft);
    }
    SUBCASE("the end is held while the gap is open, and an expired gap without the other end is unconfirmed") {
        origin = MissionOrigin::Lobby;
        terminalWritten = true; endRowWritten = false;
        CHECK_FALSE(pumpMissionEnd());
        CHECK_FALSE(endRowWritten);
        recording->gap = {0, 1, true, false};
        recording->fault = "MP peer disconnected";
        CHECK_THROWS_AS(pumpMissionEnd(), SessionStopped);
        const auto notice = takeStopNotice();
        REQUIRE(notice);
        CHECK(notice->reason == StopReason::Unconfirmed);
    }
}
// 1784: the replaced link can be proven before this game made its first step (the gate does not exist yet): the marker is no input.
void testResumeMarker() {
    std::vector<save::Bytes> sent;
    sim::TacticalOrderQueue queue;
    struct Cleanup { ~Cleanup() { endMission(); status = 0; } } cleanup;
    content::resetMission();
    enabled = true;
    origin = MissionOrigin::CommandLine;
    missionHandshakePending = false;
    lastProgress = began = std::chrono::steady_clock::now();   // no gate yet: the loading clock counts
    session = std::make_unique<RecordedSession>(sent);
    auto* recording = static_cast<RecordedSession*>(session.get());
    REQUIRE_FALSE(gate);
    bindQueue(queue, std::make_unique<RuntimeAdmission>(), {}, {});
    recording->incoming = {save::Bytes{}};
    CHECK_NOTHROW(prepareTick(true));
    CHECK(gate);
    CHECK(attempt == 1);
    CHECK(gate->resuming());
    CHECK(gate->error().empty());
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
    SUBCASE("in a lobby match a departure or a missing agreement is a stop, not a result") {
        origin = MissionOrigin::Lobby;   // the other player has not agreed to the end
        for (auto& packet : delayed) packet.due = {};
        SUBCASE("left") {
            transport->fault = "MP peer disconnected";
            transport->remoteCode = Session::closeLeft;
        }
        SUBCASE("timeout") { endBegan -= std::chrono::milliseconds(endWaitMs); }
        SUBCASE("the other game timed out first and closed with a fault") {
            transport->fault = "MP peer disconnected";
            transport->remoteCode = Session::closeFault;
        }
        const bool left = !transport->fault.empty() && transport->remoteCode == Session::closeLeft;   // the stop ends the session: read it first
        CHECK_THROWS_AS(pumpMissionEnd(), SessionStopped);
        CHECK(sent.size() == 2);   // the held tail was delivered first
        REQUIRE(stopNotice);
        CHECK(stopNotice->reason == (left ? StopReason::Left : StopReason::Unconfirmed));
        stopNotice.reset();
        return;
    }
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
    SUBCASE("the result waits until the other game has our end") {
        for (auto& packet : delayed) packet.due = {};
        transport->gap.delivered = false;
        CHECK_FALSE(pumpMissionEnd());
        transport->gap.delivered = true;
        CHECK(pumpMissionEnd());
    }
    SUBCASE("a lobby result needs delivery even when the other end arrived") {
        origin = MissionOrigin::Lobby;
        for (auto& packet : delayed) packet.due = {};
        transport->gap = {0, 1, true, false};
        transport->fault = "MP peer disconnected";
        CHECK_THROWS_AS(pumpMissionEnd(), SessionStopped);
        REQUIRE(stopNotice);
        CHECK(stopNotice->reason == StopReason::Unconfirmed);
        stopNotice.reset();
    }
    SUBCASE("a desync disconnect never releases a draw") {
        transport->fault = "MP peer disconnected";
        transport->remoteCode = Session::closeDesync;
        CHECK_THROWS_AS(pumpMissionEnd(), SessionStopped);
        CHECK(RecordedSession::closedWith == Session::closeDesync);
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
// The two-seat fixture input: a row may end with `seat S`; the option refuses a network and needs its own folder.
TEST_CASE("NetRuntime/fixture rows read their seat, the option refuses --host, --join and a missing user dir") {
    const auto previous = userDirectory;
    userDirectory = std::filesystem::current_path() / testScratch("net-fixture-rows");
    std::filesystem::create_directories(userDirectory);
    struct Cleanup {
        std::filesystem::path previous;
        ~Cleanup() { enabled = hosting = coopMatch = false; offlineSeat.reset(); fixtureCompareFile.clear(); scripted.clear(); std::filesystem::remove_all(userDirectory); userDirectory = previous; }
    } cleanup{previous};
    std::ofstream(userFile("orders.txt")) << "0 0 move 5 6\n1 1 stop seat 1\n2 0 move 1 2 seat 0\n";
    readOrders();
    REQUIRE(scripted.size() == 3);
    CHECK(scripted[0].seat == -1); CHECK(scripted[1].seat == 1); CHECK(scripted[2].seat == 0);
    std::ofstream(userFile("orders.txt")) << "0 0 move 5 6\n1 1 stop seat 2\n";
    try { readOrders(); FAIL("seat 2 is refused"); } catch (const std::runtime_error& error) { CHECK(std::string(error.what()).find("line 2") != std::string::npos); }
    offlineSeat = 0;
    std::ofstream(userFile("orders.txt")) << "0 0 hunt 3\n";
    CHECK_THROWS_AS(readOrders(), std::runtime_error);
    std::ofstream(userFile("orders.txt")) << "0 0 attack 3 seat 0\n";
    readOrders();
    REQUIRE(scripted.size() == 1);
    CHECK(scripted[0].verb == "attack"); CHECK(scripted[0].target == 3u);
    offlineSeat.reset();
    const auto dir = userDirectory.string();
    const auto run = [&](std::vector<const char*> arguments) {
        arguments.insert(arguments.begin(), "mc2");
        enabled = hosting = coopMatch = false;
        configure(static_cast<int>(arguments.size()), const_cast<char**>(arguments.data()));
    };
    CHECK_THROWS_AS(run({"--coop-offline-seat", "0", "--mp-user-dir", dir.c_str(), "--host"}), std::runtime_error);
    CHECK_THROWS_AS(run({"--join", "127.0.0.1:1", "--coop-offline-seat", "1", "--mp-user-dir", dir.c_str()}), std::runtime_error);
    CHECK_THROWS_AS(run({"--coop-offline-seat", "2", "--mp-user-dir", dir.c_str()}), std::runtime_error);
    const auto saved = userDirectory;
    userDirectory.clear();
    CHECK_THROWS_AS(run({"--coop-offline-seat", "1"}), std::runtime_error);
    userDirectory = saved;
    std::ofstream(userFile("orders.txt")) << "0 0 move 5 6 seat 1\n";
    run({"--coop-offline-seat", "1", "--mp-user-dir", dir.c_str()});
    CHECK(enabled); CHECK(!hosting); CHECK(coopMatch); CHECK(offlineSeat == 1u);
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
void testModFilesStayLocal() {
    struct Piece { const char* owner; const char* key; save::Bytes bytes; };
    // An empty owner is a base file of the game itself.
    const auto make = [](const std::vector<Piece>& pieces, bool equipment = false) {
        Identity id{{}, {}, "mw4_eaton01", 12345};
        id.syncData = true;
        SimFiles files; std::size_t size = 0; std::set<std::string> effects;
        modFiles.clear(); testSimBytes.clear(); testAddsEquipment = equipment;
        for (const auto& piece : pieces) {
            vfs::Entry e; e.key = piece.key; e.mountName = piece.owner;
            e.provider = *piece.owner ? vfs::Provider::Mod : vfs::Provider::Loose;
            testSimBytes[e.key] = piece.bytes;
            readSimFile(e, files, size, effects);
        }
        finishMods(id);
        testAddsEquipment = false;
        return std::make_pair(id, files);
    };
    const auto refusal = [](const Identity& local, const Identity& peer) { return checkHello(hello(peer), local); };
    const auto sentence = [](std::string_view owner) { return "Both players need the same version of mod " + std::string(owner) + "."; };
    // Every owner, the former imports and a scratch layer included, keeps its files on its own PC and leaves the transfer on.
    for (const auto owner : {"mc1_campaign", "mw4_campaign", "mw4_mechs", "mw4_objects", "mw4_vehicles#scratch", "bt2018_mechs",
                             "mw5-vehicles", "community", "unmarked pack!"}) {
        const auto [id, files] = make({{owner, "data/objects/shared.csv", {1}}, {"", "data/objects/base.csv", {2}}});
        CHECK(id.syncData);
        CHECK(files.size() == 1);
        CHECK(files.contains("data/objects/base.csv"));
        CHECK(modKeys == std::set<std::string>{"data/objects/shared.csv"});
        REQUIRE(id.components.size() == 1);
        CHECK(id.components[0].name.starts_with(modComponentPrefix));
        auto other = id; other.content[0] = 1;   // a different base file is transferred, not refused
        CHECK(refusal(id, other).empty());
        CHECK(refusal(other, id).empty());
    }
    const auto [same, sameFiles] = make({{"community", "data/objects/shared.csv", {1}}, {"community#scratch", "data/objects/b.csv", {3}}});
    CHECK(same.components.size() == 1);   // the scratch layer belongs to its owner
    CHECK(refusal(same, make({{"community", "data/objects/shared.csv", {1}}, {"community", "data/objects/b.csv", {3}}}).first).empty());
    // Changed bytes under the same name, a missing mod, an extra mod and another equipment eligibility: each names the mod.
    const auto mod = [&](std::vector<Piece> pieces, bool equipment = false) { return make(pieces, equipment).first; };
    const auto base = mod({{"community", "data/objects/shared.csv", {1}}});
    for (const auto& other : {mod({{"community", "data/objects/shared.csv", {2}}}), mod({{"community", "data/objects/shared.csv", {1}}, {"community", "data/objects/extra.csv", {1}}}),
                              mod({{"community", "data/defs/equipment/a.fit", {1}}}, true)}) {
        CHECK(refusal(base, other) == sentence("community"));
        CHECK(refusal(other, base) == sentence("community"));
    }
    const auto none = mod({{"", "data/objects/base.csv", {2}}});
    CHECK(refusal(base, none) == sentence("community"));
    CHECK(refusal(none, base) == sentence("community"));
    CHECK(mod({{"community", "data/defs/equipment/a.fit", {1}}}, true) != mod({{"community", "data/defs/equipment/a.fit", {1}}}));
    CHECK(refusal(mod({{"unmarked pack!", "data/objects/a.csv", {1}}}), none) == "Both players need the same version of every mod.");
    CHECK(refusal(base, mod({{"other-mod", "data/objects/shared.csv", {1}}})) == sentence("community"));
    // The lobby reads in batches: the same split, and no mod byte in the file map that the two openings retain.
    lobbyEntries.clear(); lobbyFiles.clear(); lobbyReadIndex = lobbyReadBytes = 0; modFiles.clear();
    for (unsigned i = 0; i != 20; ++i) {
        vfs::Entry e; e.key = "data/objects/file" + std::to_string(i) + ".csv";
        if (i % 2) { e.provider = vfs::Provider::Mod; e.mountName = "community"; }
        lobbyEntries.push_back(e);
    }
    while (lobbyReadIndex < lobbyEntries.size()) readLobbyBatch(std::chrono::milliseconds(0));
    CHECK(lobbyFiles.size() == 10);
    CHECK(modFiles.at("community").size() == 10);
    for (const auto& [key, bytes] : lobbyFiles) CHECK_FALSE(modFiles.at("community").contains(key));
    lobbyEntries.clear(); lobbyFiles.clear(); lobbyReadIndex = lobbyReadBytes = 0;
    // More owners than the hello can carry stop the start instead of dropping some from the comparison.
    modFiles.clear();
    for (unsigned i = 0; i != maxModComponents + 1; ++i) modFiles["m" + std::to_string(i)]["data/objects/a.csv"] = {};
    Identity crowded;
    CHECK_THROWS(finishMods(crowded));
    modFiles.clear(); modKeys.clear();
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
void testLobbyPlayerNames() {
    std::vector<save::Bytes> sent;
    auto transport = std::make_unique<RecordedSession>(sent);
    auto* result = transport.get();
    result->ready = false;
    Identity peer; peer.mission = "mc2_01"; peer.playerName = "  Raven\x01\xE2\x80\xAE ";
    result->peer = peer;
    lobbyIdentity = Identity{}; lobbyIdentity.mission = "lobby"; lobbyIdentity.playerName = " Hawk ";
    lobby = {}; lobby.hosting = true; lobby.opened = true; lobby.mission = "mc2_01";
    lobbyBegan = std::chrono::steady_clock::now();
    lobbyTransport = std::move(transport);
    pumpLobby();
    CHECK(lobby.hostName == "Hawk");
    CHECK(lobby.guestName == "Raven");
    closeLobby();
    CHECK(lobby.hostName == "Host"); CHECK(lobby.guestName == "Player 2");
    std::vector<save::Bytes> sent2;
    auto guestTransport = std::make_unique<RecordedSession>(sent2);
    auto* guest = guestTransport.get();
    guest->ready = false;
    Identity emptyPeer; emptyPeer.mission = "mc2_01";
    guest->peer = emptyPeer;
    lobbyIdentity = Identity{}; lobbyIdentity.mission = "lobby";
    lobby = {}; lobby.hosting = false; lobby.opened = true; lobby.mission = "mc2_01";
    lobbyBegan = std::chrono::steady_clock::now();
    lobbyTransport = std::move(guestTransport);
    pumpLobby();
    CHECK(lobby.guestName == "Player 2");
    CHECK(lobby.hostName == "Host");
    closeLobby();
    lobbyBegan = {};
    lobbyIdentity = {};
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
void testLobbyMark() {
    namespace fs = std::filesystem;
    const auto dir = fs::current_path() / testScratch("net-mark-test");
    fs::create_directories(dir);
    CHECK(markLobbyDirectory(dir));
    CHECK(fs::exists(dir / "owner.pid"));
    fs::remove(dir / "owner.pid");
    fs::create_directory(dir / "owner.pid");   // the mark cannot be written: the lobby must not open from this folder
    CHECK_FALSE(markLobbyDirectory(dir));
    fs::remove_all(dir);
}
void testLobbyReadFailure() {
    CHECK(lobbyStopText(SessionStopped{transferLimitText}) == restartText);
    CHECK(lobbyReadText(testHookText) == testHookText);
    CHECK(lobbyStopText(SessionStopped{"cannot read data/oversized_vehicle.fit"}) == "cannot read data/oversized_vehicle.fit");
    CHECK(lobbyStopText(SessionStopped{}) == restartText);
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
    if constexpr (!simulationTarget) {
        openLobby(true, "", "mc2_01");
        CHECK(lobby.error == unsupportedTarget);
        CHECK_FALSE(lobbyTransport);
        closeLobby();
        return;
    }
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
    SUBCASE("a guest's Back before Ready sends the cancel code; a failed lobby or a host does not") {
        std::vector<save::Bytes> sent;
        for (const bool guestCase : {true, false}) for (const bool failed : {false, true}) {
            redirect();
            RecordedSession::closedWith = Session::closeLost;
            lobbyTransport = std::make_unique<RecordedSession>(sent);
            lobby.hosting = !guestCase;
            if (failed) lobby.error = "x";
            closeLobby();
            CHECK((RecordedSession::closedWith == Session::closeLeft) == (guestCase && !failed));
        }
    }
    SUBCASE("a new lobby removes only old, dead, own-machine digit-named session folders") {
        namespace fs = std::filesystem;
        const auto old = fs::file_time_type::clock::now() - std::chrono::hours(48);
        const auto host = mc2::platform::MachineName();
        REQUIRE_FALSE(host.empty());   // from the system, not from COMPUTERNAME / HOSTNAME, which a desktop start may lack
        const int gonePid = 2147483000, livePid = mc2::platform::ProcessId();
        // name, host line, pid: 111 removable; 222 recent; 333 live pid; 444 has a link inside; 555 has a recent file; 666 another machine; 777 no mark
        struct Entry { const char* name; std::string host; int pid; };
        const std::vector<Entry> entries = {{"111", host, gonePid}, {"222", host, gonePid}, {"333", host, livePid}, {"444", host, gonePid},
            {"555", host, gonePid}, {"666", host + "-other", gonePid}, {"777", "", 0}, {"keepme", host, gonePid}};
        for (const auto& e : entries) {
            fs::create_directories(root / "mp-sessions" / e.name);
            std::ofstream(root / "mp-sessions" / e.name / "stdout.log") << "x";
            if (e.pid) std::ofstream(root / "mp-sessions" / e.name / "owner.pid") << e.host << '\n' << e.pid << '\n';
        }
        fs::create_directories(root / "outside");
        std::error_code linkError;
        fs::create_directory_symlink(root / "outside", root / "mp-sessions" / "444" / "link", linkError);
        std::ofstream(root / "mp-sessions" / "555" / "new.log") << "x";   // one recent file in an old folder
        for (const auto& e : entries) {
            if (std::string_view(e.name) == "222") continue;
            for (const auto& file : fs::directory_iterator(root / "mp-sessions" / e.name))
                if (!fs::is_directory(file.symlink_status()) && file.path().filename() != "new.log") fs::last_write_time(file.path(), old);
            if (std::string_view(e.name) != "555") fs::last_write_time(root / "mp-sessions" / e.name, old);
        }
        fs::last_write_time(root / "mp-sessions" / "555", old);   // the folder's own date is old again: only the file inside protects it
        redirect();
        CHECK_FALSE(fs::exists(root / "mp-sessions" / "111"));
        for (const char* kept : {"222", "333", "555", "666", "777", "keepme"})
            CHECK(fs::exists(root / "mp-sessions" / kept));
        // A link inside: kept, and the link's target untouched. Windows without link rights cannot make one: say so, never skip silently.
        WARN_MESSAGE(!linkError, "symlink guard not exercised here: ", linkError.message());
        if (!linkError) CHECK(fs::exists(root / "mp-sessions" / "444"));
        CHECK(fs::exists(root / "outside"));
        CHECK(fs::exists(userDirectory / "owner.pid"));
        closeLobby(); restored();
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
        lobbyIdentity.executable = simCodeHash();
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
void testCoopSeats() {
    using mc2::owner::Seats;
    struct Cleanup { ~Cleanup() { endMission(); status = 0; } } cleanup;
    const auto stopReasonOf = [](auto&& call) { try { call(); } catch (const SessionStopped& stopped) { return stopped.reason; } return std::string(); };
    endMission();
    coopMatch = true;
    agreeSeats(0x03);
    CHECK((mc2::owner::matchSeats().commander == std::array<std::int32_t, 2>{0, 3}));
    mc2::owner::matchSeats() = {};
    CHECK(stopReasonOf([] { agreeSeats(0xff); }) == "This mission cannot be played in co-op: it has no free commander.");
    CHECK(mc2::owner::matchSeats() == Seats{});
    coopMatch = false;
    agreeSeats(0x03);
    CHECK(mc2::owner::matchSeats() == Seats{});
    // Every way out of endMission forgets the seats, the early returns included.
    const Seats both{{0, 3}};
    for (const auto from : {MissionOrigin::None, MissionOrigin::Lobby, MissionOrigin::CommandLine}) {
        origin = from; fromLobby = from == MissionOrigin::Lobby;
        mc2::owner::matchSeats() = both;
        endMission();
        CHECK(mc2::owner::matchSeats() == Seats{});
    }
    mc2::owner::matchSeats() = both;
    endMission();
    beginMission("mc2_01", 12345);
    CHECK(mc2::owner::matchSeats() == Seats{});
    endMission();
    // The gate is not made for a co-op mission without a guest.
    std::vector<save::Bytes> sent;
    session = std::make_unique<RecordedSession>(sent);
    coopMatch = true;
    CHECK(stopReasonOf([] { makeGate(); }) == "co-op seats not set before the first step");
    session = std::make_unique<RecordedSession>(sent);
    coopMatch = true;
    mc2::owner::matchSeats() = both;
    CHECK(makeGate());
}
void testMissionLifecycle() {
    if constexpr (!simulationTarget) {
        enabled = true;
        CHECK_THROWS_AS(beginMission("mc2_01", 12345), SessionStopped);
        CHECK_FALSE(session);
        CHECK_FALSE(active());
        status = 0;
        return;
    }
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
        lobbyIdentity.executable = simCodeHash();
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
        CHECK_FALSE(mc2::options::matchSettings);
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
    CHECK(missionIdentity.playerName.empty());   // a recorded hello carries no name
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
    // A peer dropping verification after the lobby cannot send even the first input.
    launch(firstSent);
    auto incompatible = missionIdentity;
    incompatible.capabilities.transfers = Capabilities::manifest;
    static_cast<RecordedSession*>(session.get())->incoming.push_back(hello(incompatible));
    bindQueue(queue, std::make_unique<RuntimeAdmission>(), {}, {});
    CHECK_THROWS_AS(prepareTick(true), SessionStopped);
    REQUIRE(stopNotice);
    CHECK(stopSentence(*takeStopNotice()).find("checking installed") != std::string::npos);
    clean();
    // A stopped lobby match: exit code stays 0, and one notice names the reason and the trace (227).
    status = 0;
    struct Case { const char* error; std::uint32_t remote; StopReason want; std::uint32_t told; };
    for (const auto& c : {Case{"MP peer disconnected", Session::closeLost, StopReason::Lost, Session::closeLost},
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
TEST_CASE("NetRuntime/host rules leave applied preferences alone even on a drop") {
    auto& prefs = mc2::options::runtimePreferences();
    const auto own = prefs;
    prefs.GameDifficulty = 2; prefs.useUnlimitedAmmo = false;
    auto host = localIdentity({}, "mc2_01");
    host.difficulty = 0; host.unlimitedAmmo = 1; host.realLos = false; host.cpuPhongRetire = false;
    host.aoeStyle = !prefs.useLeftRightMouseProfile;
    auto guest = localIdentity({}, "mc2_01");
    origin = MissionOrigin::CommandLine;
    SUBCASE("host") { hosting = true; applyMatchSettings(host, guest); }
    SUBCASE("guest") { hosting = false; applyMatchSettings(guest, host); CHECK(guest == host); }
    CHECK(prefs.GameDifficulty == 2); CHECK_FALSE(prefs.useUnlimitedAmmo);
    REQUIRE(mc2::options::matchSettings);
    CHECK(mc2::options::matchSettings->aoeStyle != prefs.useLeftRightMouseProfile);
    prefs.GameDifficulty = 3;
    CHECK(mc2::options::simulationDifficulty() == 0); CHECK(mc2::options::unlimitedAmmo());
    CHECK_FALSE(mc2::options::realLos(true)); CHECK_FALSE(mc2::options::retireCpuPhong(true));
    CHECK_THROWS_AS(fail("MP peer disconnected"), SessionStopped);
    CHECK_FALSE(mc2::options::matchSettings);
    CHECK(mc2::options::simulationDifficulty() == 3); CHECK_FALSE(mc2::options::unlimitedAmmo());
    CHECK(mc2::options::realLos(true)); CHECK(mc2::options::retireCpuPhong(true));
    prefs = own;
    status = 0;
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

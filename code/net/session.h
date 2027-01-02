#pragma once
#include "../save_archive.h"
#include "nat.h"
#include "turn.h"
#include "sim_rules.h"
#include <chrono>
#include <functional>
#include <memory>
#include <iosfwd>
#include <optional>
#include <map>
#include <set>
#include <deque>

namespace mc2::net {
inline constexpr std::uint32_t protocolVersion = 20;
// The first number whose games compare rules numbers; a smaller one plays only with its own build (0.2.5 and before).
inline constexpr std::uint32_t firstRulesVersion = 19;
// The host refuses a visitor with another number by closing the connection with its own number. Smaller numbers are close codes:
// the refusal exists since version 8, so no copy of the game that refuses this way has a smaller number.
inline constexpr std::uint32_t firstVersionCode = 8;
inline constexpr std::size_t maxPacketBytes = 256 * 1024;
using SimFiles = std::map<std::string, save::Bytes>;
bool simDataPath(std::string_view path);
// Names that sit in a synced simulation directory with a synced extension but fail simDataPath: non-empty error text
// (the offending names) when there are any. Such names are never silently left out of the sync or the hash.
std::string unsafeSimNamesError(const std::vector<std::string>& keys);
bool localSimAsset(std::string_view path);
// Twice the measured BT2018 sim set: 35,927,889 bytes, including model hash records.
inline constexpr std::size_t maxSimDataBytes = 71855778;
// A stock install with the MCO and MC2X packs lists 16,000 to 18,000 files (14,368 after one campaign).
inline constexpr std::size_t maxSimFiles = 24576;
save::Digest simDataHash(const SimFiles& files);
// The source digest is diagnostic only (trace, replay): two versions never have the same one.
std::string_view simSourceHash();
// What the hello compares in Identity::executable: the simulation switches that differ from their table value, nothing else.
// An untouched switch belongs to the rules number, so a version that adds a switch still meets an older one.
save::Digest simCodeHash();
save::Digest simSettingsDigest(std::vector<std::string> changed);   // the pure part: order does not matter
std::string simSettingsText();                                      // "NAME=value;..." of those switches, "none" when there is none (trace)
// The 16 hex digits a listed game shows: rules number and settings together, so "same rules" in the list means the hello will pass.
std::string simListKey(std::uint32_t rules, const save::Digest& settings);
// Dotted-quad IPv4 addresses of this machine, read fresh on every call; never touches ENet.
std::vector<std::string> lanAddresses();
// "0.0.0.0:<port>" for the port of a typed "ip:port" (23460 when it has none): the endpoint to pass to
// Session::open when the caller wants a host that listens on every interface.
std::string allInterfacesEndpoint(std::string_view endpoint);
class SimTransfer {
public:
    // A client keeps its downloaded files in a private mp-<process id>-... directory below cacheBase (UTF-8;
    // empty or unusable falls back to the system temp directory) and removes it, and the orphans of dead processes, itself.
    explicit SimTransfer(bool host, SimFiles files, std::string cacheBase = {});
    save::Bytes begin();
    // Host: ready for the next visitor; the digests of the files stay.
    void restart();
    SimFiles readFiles() const;
    // Throws when a cached file no longer matches the digest it was accepted with (the mount path, which reads from disk).
    void verifyCache(const std::function<void()>& checkpoint = {}) const;
    std::string cacheRoot;
    std::shared_ptr<void> cacheLease;
    save::Digest contentHash{};
    save::Bytes receive(std::span<const std::uint8_t> packet);
    save::Bytes stream();
    bool ready = false;
    std::string error;
    SimFiles files;
    const std::map<std::string, save::Digest>& verifiedDigests() const { return verifiedDigests_; }
private:
    bool host_;
    enum class Phase { Entry, Request, Chunk, Ack, Finish } phase_ = Phase::Entry;
    SimFiles accepted_;
    std::map<std::string, save::Digest> installedDigests_;
    std::map<std::string, save::Digest> verifiedDigests_;   // digest of each cached file when it was accepted
    save::Archive manifest_;
    struct Entry { std::string name; std::uint32_t size = 0; save::Digest digest{}; };
    std::vector<Entry> batch_;
    std::deque<Entry> needed_;
    std::string batchEnd_;
    std::string name_;
    std::shared_ptr<std::ostream> incoming_;
    save::Digest digest_{};
    std::uint32_t size_ = 0, offset_ = 0;
    std::size_t total_ = 0;
    save::Bytes next();
    save::Bytes chunk();
    void prepareChunk();
    static void entryFields(save::Archive& archive, Entry& entry);
};
inline constexpr std::uint32_t maxRosterTarget = 16;
struct Capabilities {
    // Masks advertise supported operations. Unknown bits never satisfy a requirement.
    static constexpr std::uint32_t installed = 1, manifest = 2;
    static constexpr std::uint32_t authored = 1, topUp = 2;
    std::uint32_t minRules = simulationRules, maxRules = simulationRules;
    std::uint32_t maxPlayers = 2;
    std::uint32_t transfers = installed | manifest, rosters = authored | topUp;
    std::uint32_t target = simulationTarget;   // which systems calculate alike (sim_rules.h); equal or no match
    bool operator==(const Capabilities&) const = default;
};
struct Identity {
    save::Digest executable{}, content{};
    std::string mission;
    std::uint32_t seed = 0;
    bool syncData = false; // required for this phase, never silently downgraded to installed data
    struct Component {
        std::string name;
        save::Digest digest{};
        bool operator==(const Component&) const = default;
    };
    std::vector<Component> components;
    std::uint32_t roster = 0; // --mp-roster N: the co-op roster top-up changes the initial mover population
    // Host values for this match only. The mouse profile is for script queries, never local input.
    std::uint32_t difficulty = 1, unlimitedAmmo = 1;
    bool cpuPhongRetire = true, realLos = true, aoeStyle = true;
    std::uint32_t cameraView = 2;
    float cameraFov = 0.0f; // zero selects the preset lens, for ABL only
    save::Digest destructionEffects{}; // availability of the TGL destruction effects on this PC
    std::string playerName;            // display text only: cleaned (lobbyCleanText, 24 characters) on both sides, never sim state
    std::string packs;                 // display text only: "name=version;" per mounted pack (cleanPacks), never sim state
    std::uint32_t dataKb = 0;          // the host's match files in KiB, shown to the guest before the download; display only
    Capabilities capabilities;
    bool validCamera() const { return cameraView <= 2 && cameraFov >= 0 && cameraFov <= 90; }
    bool operator==(const Identity&) const = default;
};
// A mod's effective simulation content travels only as one named digest, never as bytes. The owner name is shown to both
// players, so only plain names (0-9 a-z A-Z _ . -, at most 64) are used; any other owner gets a hashed, unnamed component.
inline constexpr std::string_view modComponentPrefix = "mod:";
std::string modComponentName(std::string_view owner);
save::Bytes hello(const Identity& identity, std::uint32_t version = protocolVersion);
std::string digestText(const save::Digest& digest);
// On success *accepted receives the peer's identity with capabilities narrowed
// to the rules and operations selected for this match. Failure leaves it untouched.
std::string checkHello(std::span<const std::uint8_t> packet, const Identity& local, Identity* accepted = nullptr,
    std::uint32_t version = protocolVersion);
// The player's sentence for two copies of the game with different numbers.
std::string versionsDiffer(std::uint32_t own, std::uint32_t other);
// Waiting room and sentence display name: lobbyCleanText, at most 24 characters; empty falls back to "Host" or "Player 2".
std::string playerDisplayName(std::string_view name, bool host);
inline constexpr std::uint32_t maxDifficulty = 3;
// The pack list as it travels: at most 16 entries "name=version;" of 0-9 a-z A-Z _ . - only, 400 characters.
std::string cleanPacks(std::string_view text);
// The player's sentence for two pack lists that differ (missing here, missing there, another version); empty when equal.
std::string packsDifference(std::string_view own, std::string_view other);
bool validMatchSettings(std::uint32_t difficulty, std::uint32_t unlimitedAmmo);

struct LobbyState {
    static bool isPacket(std::span<const std::uint8_t> packet);
    bool hosting = false, offered = false, localReady = false, peerReady = false, started = false;
    std::string mission = "mc2_01", error;
    std::string hostName = "Host", guestName = "Player 2";   // display names from the session hello; never sim state
    bool opened = false;    // the files are read and the connection is open
    bool preparing = false; // the mission files are being read (or a name looked up) before the connection opens; `mission` is what will be offered
    unsigned percent = 0;   // how far the read is
    bool refused = false;   // `error` says why the two games cannot play together
    std::string notice;     // host: a player was refused; the lobby stays open
    std::uint32_t notices = 0;   // refusals so far, so the same text twice is still seen as a second one
    bool rematch = false;   // the room after a finished mission: the same two players, the same connection
    bool returning = false; // rematch: the other player has not left the result page yet
    std::uint32_t closeCode = 0;   // rematch: how the other game closed, once `error` is set
    // The host's choices that change what the match is like; both players read them before they press ready.
    struct Rules {
        std::uint32_t difficulty = 1, unlimitedAmmo = 1;
        bool operator==(const Rules&) const = default;
    };
    Rules rules;
    std::string playedMission;   // rematch: the match just played, for PLAY AGAIN
    Rules playedRules;
    std::uint32_t dataKb = 0;   // the size of the host's game files of this match in KiB, once known (the guest: from the host's hello)
    std::string packsNote;   // the other player's mods against ours, once its hello is in; empty when they are the same
    std::uint32_t revision = 0;   // the host's offers count; a ready mark of another number belongs to an older offer
    using Clock = std::chrono::steady_clock;
    static constexpr unsigned countdownSeconds = 3;
    bool counting = false;   // a start was proposed: both show the count, and the host commits only when the guest agrees
    std::uint32_t proposal = 0;
    Clock::time_point deadline{};
    std::vector<save::Bytes> outbox;   // what the lobby owes the other game; the runtime sends it in order
    // Host: the go is out, the guest may be loading already, so the start can no longer be taken back from here.
    bool committed() const { return hosting && counting && goSent_; }
    bool canStart() const { return offered && localReady && peerReady && !counting && !started && error.empty(); }
    // Whole seconds left of the count (at least 1 while it runs); 0 once it has run out and the other game's answer is awaited.
    unsigned secondsLeft(Clock::time_point now) const;
    save::Bytes offer();
    // Host: another mission or other rules. Both ready marks go. Empty: nothing changed.
    save::Bytes change(std::string_view newMission, Rules newRules);
    save::Bytes ready(bool value);
    save::Bytes start(Clock::time_point now = Clock::now());
    // Host: the count has run out, so the commitment goes to the guest.
    void advance(Clock::time_point now = Clock::now());
    void receive(std::span<const std::uint8_t> packet, Clock::time_point now = Clock::now());
private:
    bool goSent_ = false;
    void stopCount();
};

// Both peers settle their frame cadence before four reliable timing probes.
struct LinkSetup {
    enum class Phase { Identity, Settling, Measuring, Ready, Stopped };
    struct Control { std::uint32_t kind = 0, value = 0; };
    bool hosting = false;
    Phase phase = Phase::Identity;
    std::uint32_t probe = 0, samples = 0, rtt = 0, jitter = 0, previous = 0, delay = 3;
    std::uint32_t lastFrame = 0, settledFrames = 0, settleBegan = 0;
    bool localSettled = false, peerSettled = false;
    std::string error;
    std::optional<Control> begin(std::uint32_t now);
    std::optional<Control> frame(std::uint32_t now);
    std::optional<Control> receive(Control message, std::uint32_t now);
    void stop(std::string_view reason);
};
std::uint32_t delayForRtt(std::uint32_t rtt, std::uint32_t jitter);
constexpr const char* progressTimeout(bool connected, std::uint64_t ageMs) {
    return ageMs >= (connected ? 120000u : 600000u)
        ? (connected ? "MP peer stalled (120 seconds without an agreed tick)" : "MP loading timeout (600 seconds)") : nullptr;
}

// Separate from the retail MultiPlayer object: no client/server sim forks.
class Session {
public:
    // Transport silence is independent of the 120-second agreed-tick policy.
    struct Timeouts {
        std::uint32_t minimum = 15000, maximum = 30000, teardown = 3000;
        // A host gives up a visitor whose hello has not been accepted after this long; an accepted visitor is dropped after 30 s without file data or a message while the transfer runs (Identity phase), never later.
        std::uint32_t join = 10000;
        std::uint32_t loadIdle = 60000;
    };
    Session();
    explicit Session(Timeouts timeouts);
    virtual ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    // Both sides need a numeric IPv4 "ip:port". A host listens on exactly that address ("0.0.0.0" = every
    // interface, see allInterfacesEndpoint); an empty endpoint is 127.0.0.1:23460. cacheBase is SimTransfer's.
    void open(bool host, std::string_view endpoint, Identity identity, SimFiles files = {}, std::string cacheBase = {});
    // Internet play: as open(), but the ENet socket is bound to bindEndpoint ("ip:port", port 0 = any) and a guest connects to
    // nobody yet: meet() finds the host's address and the guest then connects to the first one that answered.
    void openForMeeting(bool host, std::string_view bindEndpoint, Identity identity, SimFiles files = {}, std::string cacheBase = {});
    // Everything below returns at once, works on the ENet socket itself, and may be called at any time after open().
    struct NatReport {
        bool stunDone = false;           // the answer is complete (or given up)
        std::string publicEndpoint;      // "ip:port" a STUN server saw; empty while unknown or when none answered
        bool symmetric = false;          // the router chose another port for the second server
        PortBackend::State router = PortBackend::State::Idle;
        std::uint16_t routerPort = 0;    // the router's own UDP port for this socket, when it gave one
        std::vector<std::string> home;   // "ip:port" of this socket on the PC's own networks: a partner behind the same router needs them
        std::string reason;
        int stunAnswers = 0;             // of the two STUN servers
        bool lookingUp = false;          // the first probe has not finished: a slow name lookup is not a missing answer
    };
    // Asks the STUN servers ("host:port" or "ip:port"; none given = the two built in) and, when asked, the router for a port.
    void natStart(std::vector<std::string> stunServers = {}, bool routerPort = true);
    NatReport natReport() const;
    struct MeetingReport {
        Meeting::State state = Meeting::State::Failed;
        unsigned strangers = 0;          // Meeting::strangers
        std::string reached, reason;     // reason: the plain sentence, when the state is Failed
        bool active = false;
        bool relayWanted = false, relaySelected = false, relayCredentials = false, relayOffer = false;   // meetWithRelay only
        std::string turnFailure;         // fixed label of the relay server's refusal (log only); empty when none happened
        std::uint32_t turnFailureMs = 0; // after the meeting began
        std::string relayAddress;        // the host's relayed address, once it exists and is to be handed to the guest
    };
    // Sends the small packets to at most 8 "ip:port" addresses (given order, local ones first) for at most 10 seconds.
    void meet(std::uint64_t number, std::vector<std::string> partnerAddresses);
    // The same, and when the direct way is silent after 3 s also through the relay: one way is agreed and kept. The publicly seen address of the
    // partner is the last of the list. forceRelay: no direct packets (developer test, MC2_MP_STUN=relay).
    void meetWithRelay(std::uint64_t number, std::vector<std::string> partnerAddresses, bool forceRelay = false);
    // Host: the credentials of the list service. Guest: the relayed address ("ip:port") of the host.
    void configureRelay(TurnCredentials credentials, std::string_view offeredAddress);
    // The relay server as "ip:port" (an address, no name); natStart does not look one up.
    void relayServer(std::string_view address);
    // "ip:port" of a name, IPv4 only; empty when it does not resolve. Blocks: call it off the main thread.
    static std::string resolveIpv4(std::string_view name, std::uint16_t port);
    MeetingReport meetingReport() const;
    // Stops the packets, the STUN questions and the router mapping; the session stays open. keepMapping: the match starts, the
    // mapping stays until the session ends (a router may drop the live flow together with its rule).
    void natCancel(bool keepMapping = false);
    // Test only, before open(): this copy of the game says it has another protocol number.
    void useProtocol(std::uint32_t version);
    // Why the two games could not play together, in the player's words. On a host: the last refused visitor, until one is accepted.
    struct Refusal {
        std::string text;
        std::uint32_t count = 0;   // refusals of this session so far
    };
    virtual std::optional<Refusal> lastRefusal() const;
    // "ip:port" this host listens on; empty for a joining session or before open().
    std::string localEndpoint() const;
    // The UDP port of the ENet socket, also for a joining session; 0 before open(). For a meeting that bound port 0.
    std::uint16_t boundPort() const;
    bool dataReady() const;
    // The peer's identity once its hello was accepted (the host's match settings are read from it).
    virtual std::optional<Identity> peerIdentity() const;
    // Keys of this PC's own mod files: never in the transfer, kept local when the match data is mounted. Set after open().
    void setLocalKeys(std::set<std::string> keys);
    // Both gate on the published dataReady(); mounting is idempotent and matchFiles() is unavailable once mounted.
    SimFiles matchFiles() const;
    save::Digest mountMatchData();
    // As mountMatchData, but an empty result (no throw) when the transfer is not ready, decided under the same lock as the mount.
    std::optional<save::Digest> tryMountMatchData();
    // A lost link in a mission pauses the match for up to 60 s. seconds: left of them while the gap is open, else 0; attempt: how
    // many authenticated replacements this match had; expired: the time ran out; delivered: the last terminal record was acknowledged.
    // An empty entry in pump() marks an authenticated replacement, in receive order: the other game saw nothing of what was sent before.
    struct Recovery { unsigned seconds = 0, attempt = 0; bool expired = false, delivered = true; };
    virtual Recovery recovery() const;
    // The game caught up after replacement number `attempt`: the gap is closed and its 60 s are given back.
    virtual void recovered(unsigned attempt);
    virtual std::vector<save::Bytes> pump();
    virtual void send(std::span<const std::uint8_t> packet);
    // Transport negotiated, and (in a mission) both LOADED markers sent and received.
    virtual bool connected() const;
    struct LoadSnapshot {
        bool phaseReady, localLoaded, loadedSent;
        std::uint32_t loadEpoch, peerLoadedEpoch;
    };
    LoadSnapshot loadSnapshot() const;
    virtual void missionLoading(bool loading);
    void resultReady();
    // After a finished mission: this game is ready for the waiting room. The link changes back to its lobby form (unsigned records, no
    // load barrier) once the other game said the same; inRoom() turns true then, on both sides before either sends a lobby record.
    virtual void leaveMission();
    virtual bool inRoom() const;
    void loadCheckpoint();
    static constexpr const char* loadStalled = "The match stopped because loading made no progress for a minute.";
    std::uint32_t inputDelay() const;
    std::uint32_t rtt() const;
    std::uint32_t jitter() const;
    std::uint32_t measuredRtt() const;
    std::uint32_t measuredJitter() const;
    virtual std::string error() const;
    // Close codes: the number the ENet disconnect carries to the other side. They stay below 8; larger numbers are protocol versions.
    static constexpr std::uint32_t closeLost = 0, closeFault = 1, closeLeft = 2, closeDesync = 3, closeLoadStall = 4;
    // What the other side is told when this session is destroyed (closeLost unless set). A session that already failed told it closeFault.
    virtual void closeWith(std::uint32_t code);
    // The code the other side closed with; closeLost also stands for a silent peer and for "still connected".
    virtual std::uint32_t peerCloseCode() const;
    bool transportClosed() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}

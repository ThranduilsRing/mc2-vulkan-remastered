#pragma once
#include "../save_archive.h"
#include <memory>
#include <iosfwd>
#include <optional>
#include <map>
#include <deque>

namespace mc2::net {
inline constexpr std::uint32_t protocolVersion = 12;
inline constexpr std::uint32_t failureDisconnectCode = 1; // Codes below 8 are not protocol versions.
inline constexpr std::size_t maxPacketBytes = 256 * 1024;
using SimFiles = std::map<std::string, save::Bytes>;
bool simDataPath(std::string_view path);
// Names that sit in a synced simulation directory with a synced extension but fail simDataPath: non-empty error text
// (the offending names) when there are any. Such names are never silently left out of the sync or the hash.
std::string unsafeSimNamesError(const std::vector<std::string>& keys);
bool localSimAsset(std::string_view path);
// Twice the measured BT2018 sim set: 35,927,889 bytes, including model hash records.
inline constexpr std::size_t maxSimDataBytes = 71855778;
save::Digest simDataHash(const SimFiles& files);
// Build-generated identity of the legacy simulation's source trees.
save::Digest simCodeHash();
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
    SimFiles readFiles() const;
    // Throws when a cached file no longer matches the digest it was accepted with (the mount path, which reads from disk).
    void verifyCache() const;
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
struct Identity {
    save::Digest executable{}, content{};
    std::string mission;
    std::uint32_t seed = 0;
    bool syncData = false;
    struct Component {
        std::string name;
        save::Digest digest{};
        bool operator==(const Component&) const = default;
    };
    std::vector<Component> components;
    std::uint32_t roster = 0; // --mp-roster N: the co-op roster top-up changes the initial mover population
    // The host's difficulty (0..3) and unlimited-ammo (0/1) values: the joining peer adopts them for this match only,
    // so a differing value is not a handshake mismatch (checkHello refuses only an out-of-range one).
    std::uint32_t difficulty = 1, unlimitedAmmo = 1;
    bool operator==(const Identity&) const = default;
};
save::Bytes hello(const Identity& identity, std::uint32_t version = protocolVersion);
std::string digestText(const save::Digest& digest);
// Returns the specific incompatible field, or empty on an exact match.
// On success *accepted (when given) receives the peer's parsed identity.
std::string checkHello(std::span<const std::uint8_t> packet, const Identity& local, Identity* accepted = nullptr,
    std::uint32_t ownVersion = protocolVersion);
// Encoded in the existing component list; no new wire fields or protocol revision.
void setCpuPhongRetire(Identity& identity, bool value);
std::string cpuPhongRetireMismatch(const Identity& local, const Identity& remote);
inline constexpr std::uint32_t maxDifficulty = 3;
bool validMatchSettings(std::uint32_t difficulty, std::uint32_t unlimitedAmmo);

struct LobbyState {
    static bool isPacket(std::span<const std::uint8_t> packet);
    bool hosting = false, offered = false, localReady = false, peerReady = false, started = false;
    std::string mission = "mc2_01", error, notice;
    bool canStart() const { return offered && localReady && peerReady && !started && error.empty(); }
    save::Bytes offer();
    save::Bytes ready(bool value);
    save::Bytes start();
    void receive(std::span<const std::uint8_t> packet);
};

// Both peers settle their frame cadence before four reliable timing probes.
struct LinkSetup {
    enum class Phase { Identity, Settling, Measuring, Ready, Stopped };
    struct Control { std::uint32_t kind = 0, value = 0; };
    bool hosting = false;
    Phase phase = Phase::Identity;
    std::uint32_t probe = 0, samples = 0, rtt = 0, jitter = 0, previous = 0, delay = 3;
    std::uint32_t lastFrame = 0, settledFrames = 0;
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
    };
    Session();
    explicit Session(Timeouts timeouts);
    Session(Timeouts timeouts, std::uint32_t testVersion);
    virtual ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    // Both sides need a numeric IPv4 "ip:port". A host listens on exactly that address ("0.0.0.0" = every
    // interface, see allInterfacesEndpoint); an empty endpoint is 127.0.0.1:23460. cacheBase is SimTransfer's.
    void open(bool host, std::string_view endpoint, Identity identity, SimFiles files = {}, std::string cacheBase = {});
    // "ip:port" this host listens on; empty for a joining session or before open().
    std::string localEndpoint() const;
    bool dataReady() const;
    // The peer's identity once its hello was accepted (the host's difficulty and ammo values are read from it).
    std::optional<Identity> peerIdentity() const;
    // Both gate on the published dataReady(); mounting is idempotent and matchFiles() is unavailable once mounted.
    SimFiles matchFiles() const;
    save::Digest mountMatchData();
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
    std::uint32_t inputDelay() const;
    std::uint32_t rtt() const;
    std::uint32_t jitter() const;
    std::uint32_t measuredRtt() const;
    std::uint32_t measuredJitter() const;
    struct Refusal { std::uint32_t version = 0; std::string reason; };
    virtual Refusal lastRefusal() const;
    virtual std::string error() const;
    bool transportClosed() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}

#include "session.h"
#include "sim_code_identity.h"
#include "Gates/gate_cold.h"
#include "../../mclib/vfs.h"
#include <filesystem>
#include <fstream>
#include <enet/enet.h>
#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <unistd.h>
#endif
#include <charconv>
#include <stdexcept>
#include <algorithm>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <chrono>

namespace mc2::net {
namespace {
enum class Wire : std::uint8_t { Hello = 1, Sync, Timing, Loaded, Application };
}
std::vector<std::string> lanAddresses() {
    std::vector<std::string> result;
    if (enet_initialize() != 0) return result;
    char hostname[256]{};
    addrinfo hints{}, *addresses = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (gethostname(hostname, sizeof(hostname)) == 0 && getaddrinfo(hostname, nullptr, &hints, &addresses) == 0) {
        for (auto* entry = addresses; entry; entry = entry->ai_next) {
            ENetAddress address{};
            address.host = reinterpret_cast<const sockaddr_in*>(entry->ai_addr)->sin_addr.s_addr;
            char ip[64]{};
            if (enet_address_get_host_ip(&address, ip, sizeof(ip)) == 0 &&
                std::string_view(ip).substr(0, 4) != "127." && std::ranges::find(result, ip) == result.end()) result.emplace_back(ip);
        }
        freeaddrinfo(addresses);
    }
    enet_deinitialize();
    return result;
}
namespace {
constexpr std::uint32_t magic = 0x314e324d; // M2N1, little endian fields
constexpr std::uint32_t loadedMagic = 0x44414f4c; // LOAD, reserved transport control
void fields(save::Archive& a, std::uint32_t& tag, std::uint32_t& version, Identity& id) {
    a(tag, version, id.executable, id.content);
    std::vector<std::uint8_t> name(id.mission.begin(), id.mission.end());
    a.sequence(name, 128);
    if (a.reading()) id.mission.assign(name.begin(), name.end());
    a(id.seed, id.syncData);
    a.sequence(id.components, 256, [](save::Archive& archive, Identity::Component& component) {
        std::vector<std::uint8_t> name(component.name.begin(), component.name.end());
        archive.sequence(name, 128);
        if (archive.reading()) component.name.assign(name.begin(), name.end());
        archive(component.digest);
    });
}
}
std::string digestText(const save::Digest& digest) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (const auto byte : digest) { result += hex[byte >> 4]; result += hex[byte & 15]; }
    return result;
}
save::Bytes hello(const Identity& identity) {
    save::Archive a;
    auto id = identity;
    auto tag = magic, version = protocolVersion;
    fields(a, tag, version, id);
    if (!a.good() || id.mission.empty()) throw std::runtime_error("invalid MP identity");
    return a.bytes();
}
std::string checkHello(std::span<const std::uint8_t> packet, const Identity& local) {
    if (packet.size() > 48 * 1024) return "handshake size";
    save::Archive a(packet);
    Identity remote;
    std::uint32_t tag = 0, version = 0;
    fields(a, tag, version, remote);
    if (!a.finish() || tag != magic || remote.mission.empty()) return "malformed handshake";
    if (version != protocolVersion) return "protocol version mismatch";
    if (remote.executable != local.executable) return "simulation code version mismatch; install a compatible simulation build";
    if (remote.syncData != local.syncData) return "simulation data sync capability mismatch";
    if (!local.syncData && remote.content != local.content) {
        std::string reason = "content SHA-256 mismatch";
        for (const auto& component : local.components) {
            const auto peer = std::ranges::find(remote.components, component.name, &Identity::Component::name);
            if (peer == remote.components.end() || peer->digest != component.digest)
                reason += "\n" + component.name + " local=" + digestText(component.digest) +
                    " peer=" + (peer == remote.components.end() ? "missing" : digestText(peer->digest));
        }
        for (const auto& component : remote.components)
            if (std::ranges::find(local.components, component.name, &Identity::Component::name) == local.components.end())
                reason += "\n" + component.name + " local=missing peer=" + digestText(component.digest);
        return reason;
    }
    if (remote.mission != local.mission) return "mission mismatch";
    if (remote.seed != local.seed) return "seed mismatch";
    return {};
}
std::uint32_t delayForRtt(std::uint32_t rtt, std::uint32_t jitter) {
    const auto budget = static_cast<std::uint64_t>(rtt) + 2ull * jitter;
    return static_cast<std::uint32_t>(std::clamp<std::uint64_t>((budget * 30 + 999) / 1000 + 2, 3, 12));
}
bool simDataPath(std::string_view path) {
    // Geometry and clips supply simulation sockets and clocks. Sync their sources;
    // textures remain cosmetic (embedded textures travel with an imported model).
    // a sim-affecting mod is identified by its effective bytes rather than its label.
    struct Row { std::string_view directory, extensions; };
    static constexpr Row rows[] = {
        {"data/missions/", "|fit|csv|abl|abi|abx|pak|"},
        {"data/objects/", "|fit|csv|pak|"},
        {"data/terrain/", "|fit|pak|"},
        {"data/defs/rules/", "|fit|json|"},
        {"data/defs/units/", "|fit|json|"},
        {"data/defs/chassis/", "|fit|"},
        {"data/defs/weapons/", "|fit|json|"},
        {"data/defs/armor/", "|fit|json|"},
        {"data/defs/equipment/", "|fit|csv|json|"},
        {"data/tgl/", "|ini|tgl|agl|ase|glb|fbx|bin|json|"},
        {"data/anim_overrides/", "|json|ase|agl|"},
    };
    if (path.find("..") != path.npos || path.find_first_of("\\:") != path.npos) return false;
    if (std::ranges::any_of(path, [](unsigned char c) { return c < 32 || (c >= 'A' && c <= 'Z'); })) return false;
    const auto dot = path.rfind('.');
    if (dot == path.npos) return false;
    const auto extension = "|" + std::string(path.substr(dot + 1)) + "|";
    for (const auto& row : rows)
        if (path.starts_with(row.directory) && row.extensions.find(extension) != row.extensions.npos) return true;
    return false;
}
bool localSimAsset(std::string_view path) {
    return path.starts_with("data/tgl/") || path.starts_with("data/anim_overrides/");
}
save::Digest simCodeHash() {
    constexpr std::string_view version = MC2_SIM_CODE_HASH;
    save::Archive identity;
    save::Bytes source(version.begin(), version.end()); identity(source);
    for (const std::string_view name : {MC2_SIM_GATE_NAMES}) {
        const auto info = gate::lookupName(name);
        if (!info) throw std::runtime_error("unknown simulation gate");
        save::Bytes key(name.begin(), name.end()); identity(key);
        // Omit cache bookkeeping; retain the resolved value and classifications
        // used by presence/state/rule-override readers of the same gate.
        auto value = gate::detail::load(info->index) & ((1ull << 50) - 1); identity(value);
        if (info->kind == gate::Kind::String) {
            const auto text = gate::detail::strRead(info->index);
            save::Bytes bytes(text.begin(), text.end()); identity(bytes);
        }
    }
    if (!identity.good()) throw std::runtime_error("simulation configuration exceeds identity limit");
    return save::sha256(identity.bytes());
}
save::Digest simDataHash(const SimFiles& files) {
    save::Archive a;
    for (const auto& [name, bytes] : files) {
        save::Bytes text(name.begin(), name.end());
        auto digest = save::sha256(bytes);
        a(text, digest);
    }
    if (!a.good()) throw std::runtime_error("simulation manifest exceeds limit");
    return save::sha256(a.bytes());
}
namespace {
constexpr std::uint32_t simEntry = 0x53494d01, simRequest = 0x53494d02,
    simChunk = 0x53494d03, simAck = 0x53494d04, simFinish = 0x53494d05;
struct MatchCache {
    std::filesystem::path root;
    explicit MatchCache(std::filesystem::path path) : root(std::move(path)) {}
    ~MatchCache() { std::error_code ec; std::filesystem::remove_all(root, ec); }
};
constexpr std::uint32_t simChunkBytes = 60 * 1024;
constexpr std::size_t simTotalBytes = maxSimDataBytes;
save::Bytes simControl(std::uint32_t kind) { save::Archive a; a(kind); return a.bytes(); }
}
SimTransfer::SimTransfer(bool host, SimFiles source) : files(std::move(source)), host_(host) {
    for (const auto& [name, bytes] : files) {
        total_ += bytes.size();
        if (!simDataPath(name) || name.size() > 512 || bytes.size() > save::maxFileBytes || total_ > simTotalBytes)
            throw std::runtime_error("invalid or oversized simulation data");
        installedDigests_.emplace(name, save::sha256(bytes));
    }
    if (!host_) {
        // A private install-local cache, held alive by the mounted VFS snapshot.
        for (unsigned i = 0; ; ++i) {
            const auto path = std::filesystem::absolute("cache/mp-" + std::to_string(enet_time_get()) + "-" + std::to_string(i));
            std::filesystem::create_directories(path.parent_path());
            if (!std::filesystem::create_directory(path)) continue;
            cacheRoot = path.generic_string();
            cacheLease = std::make_shared<MatchCache>(path);
            break;
        }
    }
    if (files.size() > 8192) throw std::runtime_error("simulation manifest exceeds file limit");
    total_ = 0;
}
save::Bytes SimTransfer::begin() { return host_ ? next() : save::Bytes{}; }
void SimTransfer::entryFields(save::Archive& a, Entry& entry) {
    save::Bytes text(entry.name.begin(), entry.name.end());
    a.sequence(text, 512); a(entry.size, entry.digest);
    if (a.reading()) entry.name.assign(text.begin(), text.end());
}
void SimTransfer::prepareChunk() {
    const auto& entry = needed_.front();
    name_ = entry.name; size_ = entry.size; digest_ = entry.digest; offset_ = 0;
    incoming_.reset();
    if (!host_) {
        const auto path = std::filesystem::path(cacheRoot) / name_;
        std::filesystem::create_directories(path.parent_path());
        auto stream = std::make_shared<std::ofstream>(path, std::ios::binary | std::ios::trunc); // path-audit: loose-only; private match cache
        if (!*stream) throw std::runtime_error("cannot create match cache file");
        incoming_ = std::move(stream);
    }
}
save::Bytes SimTransfer::next() {
    if (!needed_.empty()) { prepareChunk(); return chunk(); }
    auto it = batchEnd_.empty() ? files.begin() : files.upper_bound(batchEnd_);
    if (it == files.end()) {
        phase_ = Phase::Finish;
        save::Archive a;
        auto kind = simFinish;
        if (!manifest_.good()) throw std::runtime_error("simulation manifest exceeds limit");
        auto digest = save::sha256(manifest_.bytes());
        a(kind, digest);
        return a.bytes();
    }
    batch_.clear();
    for (; it != files.end() && batch_.size() < 128; ++it) {
        const auto& [name, bytes] = *it;
        batch_.push_back({name, static_cast<std::uint32_t>(bytes.size()), installedDigests_.at(name)});
        save::Bytes text(name.begin(), name.end());
        manifest_(text, batch_.back().digest);
        batchEnd_ = name;
    }
    save::Archive a;
    auto kind = simEntry;
    a(kind); a.sequence(batch_, 128, entryFields);
    phase_ = Phase::Request;
    return a.bytes();
}
save::Bytes SimTransfer::chunk() {
    const auto& source = files.at(name_);
    const auto count = (std::min)(simChunkBytes, size_ - offset_);
    save::Bytes bytes(source.begin() + offset_, source.begin() + offset_ + count);
    offset_ += count;
    save::Archive a;
    auto kind = simChunk;
    a(kind); a.sequence(bytes, simChunkBytes);
    phase_ = Phase::Ack;
    return a.bytes();
}
save::Bytes SimTransfer::stream() {
    return host_ && phase_ == Phase::Ack && offset_ < size_ ? chunk() : save::Bytes{};
}
save::Bytes SimTransfer::receive(std::span<const std::uint8_t> packet) {
    try {
    if (!error.empty()) return {};
    auto bad = [&]() -> save::Bytes { error = "invalid simulation data transfer"; return {}; };
    if (ready || packet.size() > maxPacketBytes) return bad();
    save::Archive a(packet);
    std::uint32_t kind = 0;
    a(kind);
    if (host_) {
        if (phase_ == Phase::Request && kind == simRequest) {
            save::Bytes needed;
            a.sequence(needed, 128);
            if (!a.finish() || needed.size() != batch_.size()) return bad();
            for (std::size_t i = 0; i < needed.size(); ++i) {
                if (needed[i] > 1) return bad();
                if (needed[i]) needed_.push_back(batch_[i]);
            }
            return next();
        }
        if (phase_ == Phase::Ack && kind == simAck && a.finish()) {
            if (offset_ != size_) return bad();
            needed_.pop_front();
            return next();
        }
        if (phase_ == Phase::Finish && kind == simAck && a.finish()) { contentHash = simDataHash(files); ready = true; return {}; }
        return bad();
    }
    if (phase_ == Phase::Entry && kind == simEntry) {
        a.sequence(batch_, 128, entryFields);
        if (!a.finish() || batch_.empty() || accepted_.size() + batch_.size() > 8192) return bad();
        save::Bytes needed;
        for (const auto& entry : batch_) {
            if (!simDataPath(entry.name) || (!batchEnd_.empty() && entry.name <= batchEnd_) ||
                entry.size > save::maxFileBytes || total_ + entry.size > simTotalBytes) return bad();
            batchEnd_ = entry.name; total_ += entry.size;
            save::Bytes text(entry.name.begin(), entry.name.end());
            auto digest = entry.digest;
            manifest_(text, digest);
            const auto local = files.find(entry.name);
            bool missing = true;
            if (local != files.end()) {
                auto& [name, bytes] = *local;
                missing = bytes.size() != entry.size || installedDigests_.at(name) != entry.digest;
                if (!missing) {
                    if (localSimAsset(name)) accepted_.emplace(name, std::move(bytes));
                    else {
                        const auto path = std::filesystem::path(cacheRoot) / name;
                        std::filesystem::create_directories(path.parent_path());
                        std::ofstream output(path, std::ios::binary); // path-audit: loose-only; private match cache
                        output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                        output.flush();
                        if (!output) { error = "cannot write match cache"; return {}; }
                        accepted_.emplace(name, save::Bytes{});
                    }
                }
                save::Bytes{}.swap(bytes);
            }
            // These legacy decoders are not a network trust boundary. Never
            // request their input unless the installed bytes already match.
            if (missing && localSimAsset(entry.name)) {
                error = "matching local model and animation assets required: " + entry.name;
                return {};
            }
            needed.push_back(missing ? 1 : 0);
            if (missing) needed_.push_back(entry);
        }
        if (!needed_.empty()) { prepareChunk(); phase_ = Phase::Chunk; }
        save::Archive reply;
        kind = simRequest;
        reply(kind); reply.sequence(needed, 128);
        return reply.bytes();
    }
    if (phase_ == Phase::Chunk && kind == simChunk) {
        save::Bytes bytes;
        a.sequence(bytes, simChunkBytes);
        if (!a.finish() || bytes.size() > size_ - offset_ || (bytes.empty() && size_)) return bad();
        incoming_->write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (!*incoming_) { error = "cannot write match cache"; return {}; }
        offset_ += static_cast<std::uint32_t>(bytes.size());
        if (offset_ == size_) {
            incoming_->flush();
            if (!*incoming_) { error = "cannot flush match cache"; return {}; }
            incoming_.reset();
            std::ifstream input(std::filesystem::path(cacheRoot) / name_, std::ios::binary); // path-audit: loose-only; private match cache
            save::Bytes verified(size_);
            if (!input.read(reinterpret_cast<char*>(verified.data()), size_) || save::sha256(verified) != digest_) {
                error = "simulation data SHA-256 mismatch"; return {};
            }
            accepted_.emplace(name_, save::Bytes{});
            needed_.pop_front();
            if (needed_.empty()) phase_ = Phase::Entry;
            else prepareChunk();
            return simControl(simAck);
        }
        return {};
    }
    if (phase_ == Phase::Entry && kind == simFinish) {
        save::Digest digest{};
        a(digest);
        if (!a.finish() || !manifest_.good() || digest != save::sha256(manifest_.bytes())) return bad();
        contentHash = digest; files = std::move(accepted_); ready = true;
        return simControl(simAck);
    }
    return bad();
    } catch (const std::exception& exception) {
        error = "simulation cache failure: " + std::string(exception.what()); return {};
    }
}
SimFiles SimTransfer::readFiles() const {
    auto result = files;
    if (!cacheRoot.empty()) for (auto& [name, bytes] : result) {
        if (localSimAsset(name)) continue;
        std::ifstream input(std::filesystem::path(cacheRoot) / name, std::ios::binary | std::ios::ate); // path-audit: loose-only; private match cache
        if (!input || input.tellg() < 0 || input.tellg() > static_cast<std::streamoff>(save::maxFileBytes)) throw std::runtime_error("invalid match cache file");
        bytes.resize(static_cast<std::size_t>(input.tellg())); input.seekg(0);
        if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) throw std::runtime_error("cannot read match cache");
    }
    return result;
}
bool LobbyState::isPacket(std::span<const std::uint8_t> packet) {
    return packet.size() >= 4 && packet[0] >= 1 && packet[0] <= 3 &&
        packet[1] == 'B' && packet[2] == 'O' && packet[3] == 'L';
}
save::Bytes LobbyState::offer() {
    if (!hosting) return {};
    save::Archive a;
    std::uint32_t kind = 0x4c4f4202;
    std::vector<std::uint8_t> name(mission.begin(), mission.end());
    a(kind); a.sequence(name, 32);
    offered = true;
    return a.bytes();
}
save::Bytes LobbyState::ready(bool value) {
    if (!offered || started || !error.empty()) return {};
    localReady = value;
    save::Archive a;
    std::uint32_t kind = 0x4c4f4201;
    a(kind, value);
    return a.bytes();
}
save::Bytes LobbyState::start() {
    if (!hosting || !canStart()) return {};
    started = true;
    save::Archive a;
    std::uint32_t kind = 0x4c4f4203;
    a(kind);
    return a.bytes();
}
void LobbyState::receive(std::span<const std::uint8_t> packet) {
    if (!error.empty()) return;
    save::Archive a(packet);
    std::uint32_t kind = 0;
    a(kind);
    if (kind == 0x4c4f4202 && !hosting && !offered) {
        std::vector<std::uint8_t> name;
        a.sequence(name, 32);
        const std::string selected(name.begin(), name.end());
        if (selected.size() != 6 || selected.substr(0, 4) != "mc2_" ||
            selected.substr(4) < "01" || selected.substr(4) > "24") a.reject("stock mission required");
        if (a.finish()) { mission = selected; offered = true; return; }
    } else if (kind == 0x4c4f4201 && offered) {
        bool value = false;
        a(value);
        if (a.finish()) { if (!started) peerReady = value; return; }
    } else if (kind == 0x4c4f4203 && !hosting && offered && peerReady && !started) {
        if (a.finish()) { started = true; return; }
    }
    error = "MP invalid lobby message or premature start";
}
void LinkSetup::stop(std::string_view reason) {
    if (error.empty()) error = reason;
    phase = Phase::Stopped;
}
std::optional<LinkSetup::Control> LinkSetup::begin(std::uint32_t now) {
    if (phase != Phase::Identity) { stop("MP duplicate identity"); return {}; }
    phase = Phase::Settling;
    lastFrame = now;
    return {};
}
std::optional<LinkSetup::Control> LinkSetup::frame(std::uint32_t now) {
    if (phase != Phase::Settling) return {};
    settledFrames = now - lastFrame < 50 ? settledFrames + 1 : 0;
    lastFrame = now;
    if (!localSettled && settledFrames >= 30) {
        localSettled = true;
        return Control{7, 0};
    }
    if (localSettled && peerSettled) {
        phase = Phase::Measuring;
        probe = now;
        if (hosting) return Control{3, probe};
    }
    return {};
}
std::optional<LinkSetup::Control> LinkSetup::receive(Control message, std::uint32_t now) {
    if (phase == Phase::Settling && message.kind == 7 && !peerSettled && message.value == 0) {
        peerSettled = true;
        return {};
    }
    // The host may send its first probe in the same service batch as our ready ACK.
    if (phase == Phase::Settling && !hosting && localSettled && peerSettled && message.kind == 3)
        phase = Phase::Measuring;
    if (phase == Phase::Settling) { stop("MP invalid timing negotiation"); return {}; }
    if (phase != Phase::Measuring) { stop("MP unexpected setup packet"); return {}; }
    if (!hosting && message.kind == 3 && samples < 4) { ++samples; return Control{4, message.value}; }
    if (hosting && message.kind == 4 && samples < 4 && message.value == probe) {
        const auto measured = now - probe;
        if (samples) {
            const auto variation = measured > previous ? measured - previous : previous - measured;
            jitter = samples == 1 ? variation : (std::min)(jitter, variation);
        }
        previous = measured;
        // The minimum pair excludes one-off post-load frame stalls from input latency.
        rtt = samples == 0 ? measured : (std::min)(rtt, measured);
        if (++samples < 4) { probe = now; return Control{3, probe}; }
        delay = delayForRtt(rtt, jitter);
        return Control{5, delay};
    }
    if (!hosting && message.kind == 5 && samples == 4 && message.value >= 3 && message.value <= 12) {
        delay = message.value;
        phase = Phase::Ready;
        return Control{6, delay};
    }
    if (hosting && message.kind == 6 && samples == 4 && message.value == delay) {
        phase = Phase::Ready;
        return {};
    }
    stop("MP invalid timing negotiation");
    return {};
}
struct Session::Impl {
    // open() initializes before publishing to worker; destruction joins before cleanup.
    // mutex protects every field below, all ENet calls, setup, identity and packet queues.
    // worker itself is owner-thread-only; no reference into protected state escapes.
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::thread worker;
    bool stopping = false;
    std::vector<save::Bytes> received;
    std::size_t queuedBytes = 0;
    std::uint32_t loadEpoch = 0, peerLoadedEpoch = 0;
    bool localLoaded = false, loadedSent = false, missionTransportReady = false;
    ENetHost* host = nullptr;
    ENetPeer* peer = nullptr;
    Identity identity;
    std::unique_ptr<SimTransfer> transfer;
    bool transferStarted = false, transferReady = false, closing = false;
    std::string error;
    bool initialized = false;
    LinkSetup setup;
    Session::Timeouts timeouts;
    std::chrono::steady_clock::time_point teardownDeadline{};
    bool loaded() const {
        return !loadEpoch ||
            (localLoaded && loadedSent && peerLoadedEpoch == loadEpoch);
    }
    void service(std::unique_lock<std::mutex>& lock);
    ~Impl() {
        { std::lock_guard lock(mutex); stopping = true; }
        wake.notify_one();
        if (worker.joinable()) worker.join();
        std::unique_lock lock(mutex);
        closing = true;
        teardownDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeouts.teardown);
        if (peer && peer->state != ENET_PEER_STATE_DISCONNECTED) enet_peer_disconnect_later(peer, 0);
        while (peer && peer->state != ENET_PEER_STATE_DISCONNECTED) {
            service(lock);
            if (peer->state != ENET_PEER_STATE_DISCONNECTED)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (host) enet_host_destroy(host);
        if (initialized) enet_deinitialize();
    }
    void fail(std::string message) {
        if (!error.empty()) return;
        error = std::move(message);
        setup.stop(error);
        teardownDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeouts.teardown);
        if (peer) { enet_peer_disconnect(peer, 1); enet_host_flush(host); }
    }
    void transmit(std::span<const std::uint8_t> bytes, Wire type = Wire::Application) {
        save::Bytes framed{static_cast<std::uint8_t>(type)};
        framed.insert(framed.end(), bytes.begin(), bytes.end());
        auto* outgoing = enet_packet_create(framed.data(), framed.size(), ENET_PACKET_FLAG_RELIABLE);
        if (!outgoing) { fail("ENet packet allocation failed"); return; }
        // Only file payloads use the bulk channel; control barriers retain ordering.
        const bool bulk = type == Wire::Sync && bytes.size() >= 4 && bytes[0] == 3;
        if (enet_peer_send(peer, bulk ? 1 : 0, outgoing) < 0) {
            enet_packet_destroy(outgoing); fail("ENet send failed");
        }
    }
    void control(std::optional<LinkSetup::Control> message) {
        if (!message) return;
        save::Archive a;
        a(message->kind, message->value);
        transmit(a.bytes(), Wire::Timing);
    }
};
Session::Session() : Session(Timeouts{}) {}
Session::Session(Timeouts timeouts) : impl_(std::make_unique<Impl>()) {
    if (!timeouts.minimum || timeouts.minimum > timeouts.maximum || timeouts.maximum > 30000 ||
        !timeouts.teardown || timeouts.teardown > 3000) throw std::invalid_argument("invalid MP transport timeouts");
    impl_->timeouts = timeouts;
}
Session::~Session() = default;
void Session::open(bool hosting, std::string_view endpoint, Identity identity, SimFiles files) {
    if (impl_->host) throw std::runtime_error("MP session already open");
    (void)hello(identity); // Reject invalid local identities inside the startup error boundary.
    if (enet_initialize() != 0) throw std::runtime_error("ENet initialization failed");
    impl_->initialized = true;
    impl_->identity = std::move(identity);
    if (impl_->identity.syncData) impl_->transfer = std::make_unique<SimTransfer>(hosting, std::move(files));
    impl_->setup.hosting = hosting;
    if (endpoint.empty()) endpoint = "127.0.0.1:23460";
    const auto colon = endpoint.find(':');
    const std::string ip(endpoint.substr(0, colon));
    unsigned port = 23460;
    if (colon != std::string_view::npos) {
        auto value = endpoint.substr(colon + 1);
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), port);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) port = 0;
    }
    ENetAddress address{};
    if (!port || port > 65535 || enet_address_set_host_ip(&address, ip.c_str()) != 0 ||
        (!hosting && address.host == ENET_HOST_ANY)) throw std::runtime_error("invalid MP endpoint (numeric IP:port required)");
    address.port = static_cast<enet_uint16>(port);
    if (hosting) address.host = ENET_HOST_ANY;
    impl_->host = enet_host_create(hosting ? &address : nullptr, 1, 2, 0, 0);
    if (!impl_->host) throw std::runtime_error("ENet host creation failed");
    impl_->host->maximumPacketSize = maxPacketBytes + 1;
    impl_->host->maximumWaitingData = 8 * 1024 * 1024;
    if (!hosting) {
        impl_->peer = enet_host_connect(impl_->host, &address, 2, protocolVersion);
        if (!impl_->peer) throw std::runtime_error("ENet connect failed");
        enet_peer_timeout(impl_->peer, 8, impl_->timeouts.minimum, impl_->timeouts.maximum);
        enet_peer_ping_interval(impl_->peer, (std::max)(1u, (std::min)(250u, impl_->timeouts.minimum / 2)));
    }
    impl_->worker = std::thread([s = impl_.get()] {
        std::unique_lock lock(s->mutex);
        while (!s->stopping) {
            try { s->service(lock); }
            catch (const std::exception& error) { s->fail(error.what()); }
            s->wake.wait_for(lock, std::chrono::milliseconds(5), [s] { return s->stopping; });
        }
    });
}
void Session::Impl::service(std::unique_lock<std::mutex>& lock) {
    auto& s = *this;
    if (!s.host) return;
    if (s.closing || !s.error.empty()) {
        if (!s.peer || s.peer->state == ENET_PEER_STATE_DISCONNECTED) return;
        ENetEvent closing{};
        for (unsigned count = 0; count < 128 && enet_host_service(s.host, &closing, 0) > 0; ++count)
            if (closing.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(closing.packet);
        if (std::chrono::steady_clock::now() >= s.teardownDeadline) enet_peer_reset(s.peer);
        enet_host_flush(s.host);
        return;
    }
    ENetEvent event{};
    // Nonblocking, bounded work; frames and the owner desktop keep running during a stall.
    for (unsigned count = 0; count < 128; ++count) {
        const auto result = enet_host_service(s.host, &event, 0);
        if (result < 0) { s.fail("ENet service failed"); break; }
        if (!result) break;
        if (event.type == ENET_EVENT_TYPE_CONNECT) {
            if (s.setup.hosting && event.data != protocolVersion) {
                enet_peer_disconnect_now(event.peer, protocolVersion);
                continue;
            }
            s.peer = event.peer;
            enet_peer_timeout(s.peer, 8, s.timeouts.minimum, s.timeouts.maximum);
            enet_peer_ping_interval(s.peer, (std::max)(1u, (std::min)(250u, s.timeouts.minimum / 2)));
            const auto packet = hello(s.identity);
            s.transmit(packet, Wire::Hello);
        } else if (event.type == ENET_EVENT_TYPE_RECEIVE) {
            if (event.peer != s.peer) { enet_packet_destroy(event.packet); continue; }
            const std::span<const std::uint8_t> frame(event.packet->data, event.packet->dataLength);
            const auto type = frame.empty() ? Wire{} : static_cast<Wire>(frame[0]);
            const auto packet = frame.empty() ? frame : frame.subspan(1);
            if (type == Wire::Sync && s.transferStarted && !s.transferReady) {
                    // The worker owns the unfinished transfer; publish readiness only after relocking.
                    save::Bytes reply;
                    lock.unlock();
                    try { reply = s.transfer->receive(packet); }
                    catch (...) { lock.lock(); enet_packet_destroy(event.packet); throw; }
                    lock.lock();
                    if (!s.transfer->error.empty()) s.fail(s.transfer->error);
                    else {
                        if (!reply.empty()) s.transmit(reply, Wire::Sync);
                        s.transferReady = s.transfer->ready;
                        if (s.transferReady) s.control(s.setup.begin(enet_time_get()));
                    }
            } else if (type == Wire::Hello && s.setup.phase == LinkSetup::Phase::Identity && !s.transferStarted) {
                    auto mismatch = checkHello(packet, s.identity);
                    if (!mismatch.empty() && s.setup.hosting) {
                        enet_peer_disconnect_later(s.peer, protocolVersion);
                        s.peer = nullptr; // An incompatible visitor must not consume the host lobby.
                    } else if (!mismatch.empty()) s.fail(std::move(mismatch));
                    else if (s.transfer) {
                        s.transferStarted = true;
                        const auto first = s.transfer->begin();
                        if (!first.empty()) s.transmit(first, Wire::Sync);
                    } else s.control(s.setup.begin(enet_time_get()));
            } else if (type == Wire::Timing && s.setup.phase != LinkSetup::Phase::Identity && s.setup.phase != LinkSetup::Phase::Stopped) {
                save::Archive a(packet);
                LinkSetup::Control message;
                a(message.kind, message.value);
                if (!a.finish()) s.fail("MP malformed timing negotiation");
                else {
                    s.control(s.setup.receive(message, enet_time_get()));
                    if (!s.setup.error.empty()) s.fail(s.setup.error);
                }
            } else if (type == Wire::Loaded && s.setup.phase == LinkSetup::Phase::Ready) {
                save::Archive a(packet);
                std::uint32_t kind = 0, epoch = 0;
                a(kind, epoch);
                if (!a.finish() || kind != loadedMagic || !epoch || epoch > s.loadEpoch + 1) s.fail("MP invalid LOADED marker");
                else s.peerLoadedEpoch = epoch; // May arrive before the lobby main thread starts loading.
            } else if (type != Wire::Application || s.setup.phase != LinkSetup::Phase::Ready) s.fail("MP invalid message type for session phase");
            else if (packet.size() > maxPacketBytes) s.fail("MP packet exceeds limit");
            else if (s.queuedBytes + packet.size() > 2 * maxPacketBytes) s.fail("MP receive queue exceeds limit");
            else { s.received.emplace_back(packet.begin(), packet.end()); s.queuedBytes += packet.size(); }
            enet_packet_destroy(event.packet);
            if (!s.error.empty()) break;
        } else if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
            if (event.peer != s.peer) continue;
            if (s.setup.hosting && s.setup.phase == LinkSetup::Phase::Identity && !s.transferStarted) {
                s.peer = nullptr; continue;
            }
            s.fail("MP peer disconnected"); break;
        }
    }
    if (s.error.empty() && s.peer && s.transferStarted && !s.transferReady) {
        // Bound the queued bulk window; ENet handles retransmission and congestion control.
        while (enet_list_size(&s.peer->outgoingCommands) +
                enet_list_size(&s.peer->outgoingSendReliableCommands) +
                enet_list_size(&s.peer->sentReliableCommands) < 2048) {
            const auto chunk = s.transfer->stream();
            if (chunk.empty()) break;
            s.transmit(chunk, Wire::Sync);
        }
    }
    if (s.error.empty() && s.setup.phase == LinkSetup::Phase::Ready && s.loadEpoch) {
        if (s.localLoaded && !s.loadedSent) {
            save::Archive a;
            auto kind = loadedMagic;
            a(kind, s.loadEpoch);
            s.transmit(a.bytes(), Wire::Loaded);
            s.loadedSent = true;
        }
        if (s.loaded() && !s.missionTransportReady) {
            s.missionTransportReady = true;
        }
    }
    enet_host_flush(s.host);
}
std::vector<save::Bytes> Session::pump() {
    auto& s = *impl_;
    std::lock_guard lock(s.mutex);
    // Timing still measures real main-thread frames, not the worker's polling cadence.
    if (s.host && s.error.empty()) s.control(s.setup.frame(enet_time_get()));
    std::vector<save::Bytes> received;
    received.swap(s.received);
    s.queuedBytes = 0;
    return received;
}
void Session::send(std::span<const std::uint8_t> packet) {
    auto& s = *impl_;
    std::lock_guard lock(s.mutex);
    if (!s.error.empty()) return;
    if (s.setup.phase != LinkSetup::Phase::Ready) { s.fail("MP session is not connected"); return; }
    if (packet.empty() || packet.size() > maxPacketBytes) { s.fail("invalid MP packet size"); return; }
    s.transmit(packet);
    enet_host_flush(s.host);
}
bool Session::connected() const { std::lock_guard lock(impl_->mutex); return impl_->setup.phase == LinkSetup::Phase::Ready && impl_->loaded(); }
bool Session::dataReady() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->transferReady && impl_->error.empty();
}
SimFiles Session::matchFiles() const {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->transfer || !impl_->transfer->ready) throw std::runtime_error("simulation data not ready");
    return impl_->transfer->readFiles();
}
save::Digest Session::mountMatchData() {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->transfer || !impl_->transfer->ready) throw std::runtime_error("simulation data not ready");
    auto& transfer = *impl_->transfer;
    vfs::setMatchData(std::move(transfer.files), simDataPath, localSimAsset, transfer.cacheRoot, transfer.cacheLease);
    return transfer.contentHash;
}
Session::LoadSnapshot Session::loadSnapshot() const {
    std::lock_guard lock(impl_->mutex);
    return {impl_->setup.phase == LinkSetup::Phase::Ready, impl_->localLoaded,
        impl_->loadedSent, impl_->loadEpoch, impl_->peerLoadedEpoch};
}
void Session::missionLoading(bool loading) {
    std::lock_guard lock(impl_->mutex);
    if (loading) {
        ++impl_->loadEpoch;
        impl_->localLoaded = impl_->loadedSent = impl_->missionTransportReady = false;
    } else impl_->localLoaded = true;
}
std::uint32_t Session::inputDelay() const { std::lock_guard lock(impl_->mutex); return impl_->setup.delay; }
std::uint32_t Session::rtt() const { std::lock_guard lock(impl_->mutex); return impl_->peer ? impl_->peer->roundTripTime : 0; }
std::uint32_t Session::jitter() const { std::lock_guard lock(impl_->mutex); return impl_->peer ? impl_->peer->roundTripTimeVariance : 0; }
std::uint32_t Session::measuredRtt() const { std::lock_guard lock(impl_->mutex); return impl_->setup.rtt; }
std::uint32_t Session::measuredJitter() const { std::lock_guard lock(impl_->mutex); return impl_->setup.jitter; }
std::string Session::error() const { std::lock_guard lock(impl_->mutex); return impl_->error; }
bool Session::transportClosed() const {
    std::lock_guard lock(impl_->mutex);
    return !impl_->peer || impl_->peer->state == ENET_PEER_STATE_DISCONNECTED;
}
}

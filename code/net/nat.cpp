#include "nat.h"
#include "relay_path.h"
#include <plum/plum.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <random>
#include <thread>
#include <utility>

namespace mc2::net {
namespace {
constexpr std::uint32_t stunCookie = 0x2112A442;
constexpr std::array<std::uint8_t, 4> meetingMagic{'M', 'C', '2', 'M'};
constexpr std::uint8_t meetingProbe = 1, meetingReply = 2;
std::uint16_t be16(const std::uint8_t* p) { return static_cast<std::uint16_t>((p[0] << 8) | p[1]); }
std::uint32_t be32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) | (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}
}

std::optional<Endpoint> parseEndpoint(std::string_view text) {
    Endpoint endpoint;
    std::uint32_t ip = 0;
    for (int part = 0; part < 4; ++part) {
        unsigned value = 0;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        if (result.ec != std::errc{} || result.ptr == text.data() || value > 255) return std::nullopt;
        ip = (ip << 8) | value;
        text.remove_prefix(static_cast<std::size_t>(result.ptr - text.data()));
        if (text.empty() || text.front() != (part < 3 ? '.' : ':')) return std::nullopt;
        text.remove_prefix(1);
    }
    unsigned port = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), port);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || !port || port > 65535) return std::nullopt;
    endpoint.ip = ip;
    endpoint.port = static_cast<std::uint16_t>(port);
    return endpoint;
}
std::string endpointText(Endpoint e) {
    return std::to_string(e.ip >> 24) + "." + std::to_string((e.ip >> 16) & 255) + "." + std::to_string((e.ip >> 8) & 255) + "." +
        std::to_string(e.ip & 255) + ":" + std::to_string(e.port);
}

std::vector<std::uint8_t> stunRequest(const StunTransaction& transaction) {
    std::vector<std::uint8_t> packet{0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xA4, 0x42};
    packet.insert(packet.end(), transaction.begin(), transaction.end());
    return packet;
}
std::optional<Endpoint> stunParse(std::span<const std::uint8_t> packet, const StunTransaction& transaction) {
    if (packet.size() < stunHeaderBytes || be16(packet.data()) != 0x0101 || be32(packet.data() + 4) != stunCookie ||
        !std::equal(transaction.begin(), transaction.end(), packet.begin() + 8)) return std::nullopt;
    const std::size_t length = be16(packet.data() + 2);
    if (length % 4 || length > packet.size() - stunHeaderBytes) return std::nullopt;
    std::optional<Endpoint> plain;
    for (std::size_t at = stunHeaderBytes; at + 4 <= stunHeaderBytes + length;) {
        const unsigned type = be16(packet.data() + at);
        const std::size_t size = be16(packet.data() + at + 2);
        const std::size_t padded = (size + 3) & ~std::size_t{3};
        if (at + 4 + size > stunHeaderBytes + length) return std::nullopt;
        const std::uint8_t* value = packet.data() + at + 4;
        if ((type == 0x0020 || type == 0x0001) && size >= 8 && value[1] == 1) {
            Endpoint endpoint;
            endpoint.port = be16(value + 2);
            endpoint.ip = be32(value + 4);
            if (type == 0x0020) { endpoint.port ^= static_cast<std::uint16_t>(stunCookie >> 16); endpoint.ip ^= stunCookie; }
            if (!endpoint.port) return std::nullopt;
            if (type == 0x0020) return endpoint;
            plain = endpoint;
        }
        at += 4 + padded;
    }
    return plain;
}

StunProbe::StunProbe(Endpoint first, Endpoint second, std::uint32_t nowMs, std::uint64_t seed, bool awaitLookup)
    : server_{first, second}, begin_(nowMs), lastSent_(nowMs), created_(nowMs), awaitLookup_(awaitLookup) {
    std::mt19937_64 random(seed);
    for (auto& id : transaction_)
        for (auto& byte : id) byte = static_cast<std::uint8_t>(random());
}
void StunProbe::setServer(std::size_t i, Endpoint server, std::uint32_t nowMs) {
    const bool first = awaitLookup_ && state_ == State::Asking && !server_[0].port && !server_[1].port && server.port;
    server_[i] = server;
    sent_ = false;
    if (!first) return;
    if (nowMs - created_ >= lookupLimitMs) {
        state_ = State::Failed;
        reason_ = "The STUN server names could not be looked up.";
    } else {
        begin_ = nowMs;   // the three seconds count from the first address, a second one cannot restart them
    }
}
void StunProbe::step(std::uint32_t nowMs, std::vector<Datagram>& out) {
    if (state_ != State::Asking) return;
    if (awaitLookup_ && !server_[0].port && !server_[1].port) {
        if (nowMs - created_ >= lookupLimitMs) {
            state_ = State::Failed;
            reason_ = "The STUN server names could not be looked up.";
        }
        return;
    }
    const std::uint32_t age = nowMs - begin_;
    if (age >= limitMs) {
        state_ = publicEndpoint() ? State::Done : State::Failed;
        if (state_ == State::Failed) reason_ = "No STUN server answered.";
        else if (!(mapped_[0] && mapped_[1])) reason_ = "Only one STUN server answered; a changing port could not be checked.";
        return;
    }
    if (sent_ && nowMs - lastSent_ < retryMs) return;
    sent_ = true;
    lastSent_ = nowMs;
    for (int i = 0; i < 2; ++i)
        if (server_[i].port && !mapped_[i]) out.push_back({server_[i], stunRequest(transaction_[i])});
}
bool StunProbe::onPacket(Endpoint from, std::span<const std::uint8_t> packet) {
    if (state_ != State::Asking) return false;
    for (int i = 0; i < 2; ++i) {
        if (!server_[i].port || !(from == server_[i]) || mapped_[i]) continue;
        const auto mapped = stunParse(packet, transaction_[i]);
        if (!mapped) continue;
        mapped_[i] = mapped;
        if (mapped_[0] && mapped_[1]) state_ = State::Done;
        return true;
    }
    return false;
}

std::string meetingFailureText(bool localSymmetric) {
    if (localSymmetric)
        return "Your router gives every connection its own port, so the other player cannot find you. Try without a VPN, "
               "on another network, or open the UDP port in the router.";
    return "The other player did not answer within 10 seconds. Are you on the same home network, using a VPN, or is a router port closed?";
}
Meeting::Meeting(std::uint64_t number, std::vector<Endpoint> partner, std::uint32_t nowMs, bool localSymmetric)
    : number_(number), partner_(std::move(partner)), begin_(nowMs), lastSent_(nowMs), mark_(std::random_device{}()) {
    if (partner_.size() > maxAddresses) partner_.resize(maxAddresses);
    if (partner_.empty()) { state_ = State::Failed; reason_ = "There is no address of the other player to try."; }
    failure_ = meetingFailureText(localSymmetric);
}
void Meeting::step(std::uint32_t nowMs, std::vector<Datagram>& out) {
    if (state_ == State::Failed || state_ == State::Cancelled) return;
    if (nowMs - begin_ >= limitMs) {
        if (state_ == State::Probing) { state_ = State::Failed; reason_ = failure_; }
        return;
    }
    if (sent_ && nowMs - lastSent_ < intervalMs) return;
    sent_ = true;
    lastSent_ = nowMs;
    std::vector<std::uint8_t> packet(meetingMagic.begin(), meetingMagic.end());
    packet.push_back(meetingProbe);
    for (int shift = 56; shift >= 0; shift -= 8) packet.push_back(static_cast<std::uint8_t>(number_ >> shift));
    for (int shift = 24; shift >= 0; shift -= 8) packet.push_back(static_cast<std::uint8_t>(mark_ >> shift));
    for (const auto& to : partner_) out.push_back({to, packet});
}
bool Meeting::isPacket(std::span<const std::uint8_t> packet) {
    return packet.size() == packetBytes && std::equal(meetingMagic.begin(), meetingMagic.end(), packet.begin()) &&
        (packet[4] == meetingProbe || packet[4] == meetingReply);
}
bool Meeting::onPacket(Endpoint from, std::span<const std::uint8_t> packet, std::vector<Datagram>& out) {
    if (!isPacket(packet)) return false;
    if (state_ == State::Cancelled || state_ == State::Failed) return true;
    std::uint64_t number = 0;
    for (int i = 0; i < 8; ++i) number = (number << 8) | packet[5 + i];
    if (number != number_) return true;
    std::uint32_t mark = 0;
    for (int i = 0; i < 4; ++i) mark = (mark << 8) | packet[13 + i];
    if (packet[4] == meetingProbe && mark == mark_) return true;   // our own probe came back
    if (std::find(partner_.begin(), partner_.end(), from) == partner_.end()) { ++strangers_; return true; }
    if (!reached_) { reached_ = from; if (state_ == State::Probing) state_ = State::Reached; }
    if (packet[4] == meetingProbe) {
        std::vector<std::uint8_t> reply(packet.begin(), packet.end());
        reply[4] = meetingReply;
        out.push_back({from, std::move(reply)});
    }
    return true;
}
void Meeting::cancel() { if (state_ == State::Probing) state_ = State::Cancelled; }

void NatAgent::startStun(Endpoint first, Endpoint second, std::uint32_t nowMs, std::uint64_t seed, bool awaitLookup) { stun_.emplace(first, second, nowMs, seed, awaitLookup); stunAskedAt_ = nowMs; }
void NatAgent::startMeeting(std::uint64_t number, std::vector<Endpoint> partner, std::uint32_t nowMs) {
    route.reset();
    meeting_.emplace(number, std::move(partner), nowMs, localSymmetric());
}
void NatAgent::startRoute(std::shared_ptr<RelayPath> path) { meeting_.reset(); pending_.clear(); route = std::move(path); }
void NatAgent::cancel() { route.reset(); stun_.reset(); meeting_.reset(); pending_.clear(); }
std::vector<Datagram> NatAgent::step(std::uint32_t nowMs) {
    if (route && !route->failed()) {
        route->step(nowMs, pending_);
        return std::exchange(pending_, {});
    }
    const bool meetingOn = meeting_ && (meeting_->state() == Meeting::State::Probing || meeting_->state() == Meeting::State::Reached);
    if (stun_ && !meetingOn && stun_->state() != StunProbe::State::Asking && nowMs - stunAskedAt_ >= stunRefreshMs) {
        symmetric_ = stun_->symmetric();
        startStun(stun_->server(0), stun_->server(1), nowMs, std::random_device{}());
    }
    if (stun_) stun_->step(nowMs, pending_);
    if (meeting_) meeting_->step(nowMs, pending_);
    return std::exchange(pending_, {});
}
bool NatAgent::onPacket(Endpoint from, std::span<const std::uint8_t> packet) {
    if (stun_ && stun_->onPacket(from, packet)) return true;
    return meeting_ ? meeting_->onPacket(from, packet, pending_) : Meeting::isPacket(packet);
}

void PortMapper::start(std::uint16_t internalPort) {
    if (started_ || !backend_) return;
    started_ = true;
    backend_->start(internalPort);
}
void PortMapper::stop(std::uint32_t boundMs) {
    if (!started_) return;
    started_ = false;
    backend_->stop(boundMs);
}

namespace {
struct PlumAttempt {
    std::uint16_t port;
    std::atomic<PortBackend::State> state{PortBackend::State::Pending};
    std::atomic<std::uint16_t> external{0};
};
void plumCallback(int, plum_state_t state, const plum_mapping_t* mapping) {
    auto& attempt = *static_cast<PlumAttempt*>(mapping->user_ptr);
    if (state == PLUM_STATE_SUCCESS) {
        attempt.external = mapping->external_port;
        attempt.state = mapping->mapping_protocol == PLUM_MAPPING_PROTOCOL_DIRECT ? PortBackend::State::Direct : PortBackend::State::Open;
    } else if (state == PLUM_STATE_FAILURE) attempt.state = PortBackend::State::Failed;
}
void plumQuiet(plum_log_level_t, const char*) {}

// libplum has one process-wide client. Keep its callback target alive through cleanup.
struct PlumWorker {
    std::mutex mutex;
    std::condition_variable wake;
    std::shared_ptr<PlumAttempt> wanted;
    bool stopping = false;
    std::mutex doneMutex;
    std::condition_variable doneWake;
    bool done = false;
    std::thread thread{[this] { run(); }};

    ~PlumWorker() {
        requestStop();
        thread.join();
    }
    void requestStop() {
        { std::lock_guard lock(mutex); stopping = true; }
        wake.notify_one();
    }
    // True when the thread has ended within the bound.
    bool waitDone(std::uint32_t boundMs) {
        std::unique_lock lock(doneMutex);
        return doneWake.wait_for(lock, std::chrono::milliseconds(boundMs), [&] { return done; });
    }
    void run() {
        runLoop();
        std::lock_guard lock(doneMutex);   // notified under the lock: the owner may destroy this the moment it sees done
        done = true;
        doneWake.notify_all();
    }
    void runLoop() {
        std::unique_lock lock(mutex);
        for (;;) {
            wake.wait(lock, [&] { return stopping || wanted; });
            if (stopping) return;
            auto attempt = wanted;
            lock.unlock();
            plum_config_t config{};
            config.log_level = PLUM_LOG_LEVEL_NONE;
            config.log_callback = plumQuiet;
            config.discover_timeout = 1000;
            if (plum_init(&config) == PLUM_ERR_SUCCESS) {
                plum_mapping_t mapping{};
                mapping.protocol = PLUM_IP_PROTOCOL_UDP;
                mapping.internal_port = attempt->port;
                mapping.user_ptr = attempt.get();
                const int id = plum_create_mapping(&mapping, plumCallback);
                if (id >= 0) {
                    lock.lock();
                    wake.wait(lock, [&] { return stopping || wanted != attempt; });
                    lock.unlock();
                    plum_destroy_mapping(id);
                }
                plum_cleanup();
            }
            lock.lock();
            if (wanted == attempt) {
                attempt->state = PortBackend::State::Failed;
                wanted.reset();
            }
        }
    }
};
std::shared_ptr<PlumWorker> plumWorker;
class PlumBackend final : public PortBackend {
public:
    ~PlumBackend() override { stop(0); }
    void start(std::uint16_t internalPort) override {
        if (!plumWorker) plumWorker = std::make_shared<PlumWorker>();
        worker_ = plumWorker;
        attempt_ = std::make_shared<PlumAttempt>();
        attempt_->port = internalPort;
        { std::lock_guard lock(plumWorker->mutex); plumWorker->wanted = attempt_; }
        plumWorker->wake.notify_one();
    }
    State state() override { return attempt_ ? attempt_->state.load() : State::Idle; }
    std::uint16_t externalPort() override { return attempt_ ? attempt_->external.load() : 0; }
    void stop(std::uint32_t) override {
        if (auto owner = worker_.lock()) {
            std::lock_guard lock(owner->mutex);
            if (owner->wanted == attempt_) owner->wanted.reset();
            owner->wake.notify_one();
        }
        attempt_.reset();
    }
private:
    std::weak_ptr<PlumWorker> worker_;
    std::shared_ptr<PlumAttempt> attempt_;
};
}
void shutdownPortMapping() {
    auto worker = std::move(plumWorker);
    plumWorker.reset();
    if (!worker) return;
    worker->requestStop();
    // A router that takes the removal but stalls its reply must not hold the game open: past the bound the worker is left to the process end.
    if (!worker->waitDone(1000)) new std::shared_ptr<PlumWorker>(std::move(worker));
}
std::unique_ptr<PortBackend> makePlumBackend() { return std::make_unique<PlumBackend>(); }
}

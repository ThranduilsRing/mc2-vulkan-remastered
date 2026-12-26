#include "nat.h"
#include <plum/plum.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <future>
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

StunProbe::StunProbe(Endpoint first, Endpoint second, std::uint32_t nowMs, std::uint64_t seed)
    : server_{first, second}, begin_(nowMs), lastSent_(nowMs) {
    std::mt19937_64 random(seed);
    for (auto& id : transaction_)
        for (auto& byte : id) byte = static_cast<std::uint8_t>(random());
}
void StunProbe::step(std::uint32_t nowMs, std::vector<Datagram>& out) {
    if (state_ != State::Asking) return;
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
        if (!mapped_[i]) out.push_back({server_[i], stunRequest(transaction_[i])});
}
bool StunProbe::onPacket(Endpoint from, std::span<const std::uint8_t> packet) {
    if (state_ != State::Asking) return false;
    for (int i = 0; i < 2; ++i) {
        if (!(from == server_[i]) || mapped_[i]) continue;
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
    : number_(number), partner_(std::move(partner)), begin_(nowMs), lastSent_(nowMs) {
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
    for (const auto& to : partner_) out.push_back({to, packet});
}
bool Meeting::isPacket(std::span<const std::uint8_t> packet) {
    return packet.size() == packetBytes && std::equal(meetingMagic.begin(), meetingMagic.end(), packet.begin()) &&
        (packet[4] == meetingProbe || packet[4] == meetingReply);
}
bool Meeting::onPacket(Endpoint from, std::span<const std::uint8_t> packet, std::vector<Datagram>& out) {
    if (!isPacket(packet)) return false;
    if (state_ == State::Cancelled || state_ == State::Failed) return true;
    if (std::find(partner_.begin(), partner_.end(), from) == partner_.end()) return true;
    std::uint64_t number = 0;
    for (int i = 0; i < 8; ++i) number = (number << 8) | packet[5 + i];
    if (number != number_) return true;
    if (!reached_) { reached_ = from; if (state_ == State::Probing) state_ = State::Reached; }
    if (packet[4] == meetingProbe) {
        std::vector<std::uint8_t> reply(packet.begin(), packet.end());
        reply[4] = meetingReply;
        out.push_back({from, std::move(reply)});
    }
    return true;
}
void Meeting::cancel() { if (state_ == State::Probing) state_ = State::Cancelled; }

void NatAgent::startStun(Endpoint first, Endpoint second, std::uint32_t nowMs, std::uint64_t seed) { stun_.emplace(first, second, nowMs, seed); }
void NatAgent::startMeeting(std::uint64_t number, std::vector<Endpoint> partner, std::uint32_t nowMs) {
    meeting_.emplace(number, std::move(partner), nowMs, stun_ && stun_->symmetric());
}
void NatAgent::cancel() { if (meeting_) meeting_->cancel(); }
std::vector<Datagram> NatAgent::step(std::uint32_t nowMs) {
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
// One mapping at a time. libplum is asked on its own thread: discovery of the router can take seconds.
struct PlumShared {
    std::mutex mutex;
    PortBackend::State state = PortBackend::State::Idle;
    std::uint16_t external = 0;
    int id = -1;
    bool stopRequested = false;
};
std::shared_ptr<PlumShared> plumShared() {
    static auto shared = std::make_shared<PlumShared>();
    return shared;
}
void plumCallback(int, plum_state_t state, const plum_mapping_t* mapping) {
    auto shared = plumShared();
    std::lock_guard lock(shared->mutex);
    if (state == PLUM_STATE_SUCCESS && mapping) { shared->state = PortBackend::State::Open; shared->external = mapping->external_port; }
    else if (state == PLUM_STATE_FAILURE) shared->state = PortBackend::State::Failed;
}
void plumQuiet(plum_log_level_t, const char*) {}
class PlumBackend final : public PortBackend {
public:
    ~PlumBackend() override { stop(1000); }
    void start(std::uint16_t internalPort) override {
        auto shared = plumShared();
        { std::lock_guard lock(shared->mutex); shared->state = State::Pending; shared->external = 0; shared->stopRequested = false; }
        worker_ = std::thread([shared, internalPort] {
            plum_config_t config{};
            config.log_level = PLUM_LOG_LEVEL_NONE;
            config.log_callback = plumQuiet;
            if (plum_init(&config) != PLUM_ERR_SUCCESS) {
                std::lock_guard lock(shared->mutex); shared->state = State::Failed; return;
            }
            plum_mapping_t mapping{};
            mapping.protocol = PLUM_IP_PROTOCOL_UDP;
            mapping.internal_port = internalPort;
            mapping.external_port = 0;
            const int id = plum_create_mapping(&mapping, plumCallback);
            std::lock_guard lock(shared->mutex);
            if (id < 0) shared->state = State::Failed; else shared->id = id;
        });
    }
    State state() override { auto s = plumShared(); std::lock_guard lock(s->mutex); return s->state; }
    std::uint16_t externalPort() override { auto s = plumShared(); std::lock_guard lock(s->mutex); return s->external; }
    void stop(std::uint32_t boundMs) override {
        if (!worker_.joinable()) return;
        auto done = std::make_shared<std::promise<void>>();
        auto finished = done->get_future();
        std::thread([done, worker = std::move(worker_)]() mutable {
            auto shared = plumShared();
            worker.join();
            int id;
            { std::lock_guard lock(shared->mutex); id = std::exchange(shared->id, -1); shared->state = State::Idle; shared->external = 0; }
            if (id >= 0) plum_destroy_mapping(id);
            plum_cleanup();
            done->set_value();
        }).detach();
        finished.wait_for(std::chrono::milliseconds(boundMs));
    }
private:
    std::thread worker_;
};
}
std::unique_ptr<PortBackend> makePlumBackend() { return std::make_unique<PlumBackend>(); }
}

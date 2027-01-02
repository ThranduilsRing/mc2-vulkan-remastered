#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <compare>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Two players behind home routers: public port (STUN), router port (libplum), meeting (small packets from the ENet socket).
// Nothing here opens a socket or blocks: the caller moves the packets and passes the clock (milliseconds, any origin).
namespace mc2::net {
// IPv4 address and port in host byte order.
struct Endpoint {
    std::uint32_t ip = 0;
    std::uint16_t port = 0;
    auto operator<=>(const Endpoint&) const = default;
};
// "a.b.c.d:port"; nothing else (no names, no port 0).
std::optional<Endpoint> parseEndpoint(std::string_view text);
std::string endpointText(Endpoint endpoint);

struct Datagram {
    Endpoint to;
    std::vector<std::uint8_t> bytes;
};

// RFC 5389 Binding request/response, IPv4 only.
inline constexpr std::size_t stunHeaderBytes = 20;
using StunTransaction = std::array<std::uint8_t, 12>;
std::vector<std::uint8_t> stunRequest(const StunTransaction& transaction);
// The (XOR-)mapped address of a success response for exactly this transaction, else nothing.
std::optional<Endpoint> stunParse(std::span<const std::uint8_t> packet, const StunTransaction& transaction);

// Asks two STUN servers from the same socket: another port from the second one means the router picks a port per
// destination ("symmetric"), and a partner cannot guess it.
class StunProbe {
public:
    static constexpr std::uint32_t retryMs = 250, limitMs = 3000, lookupLimitMs = 6000;
    enum class State { Asking, Done, Failed };
    // awaitLookup: the servers are still being looked up, so the address of the first one starts the limitMs clock (and the lookup
    // has lookupLimitMs of its own). A refresh probe never waits for a lookup.
    StunProbe(Endpoint first, Endpoint second, std::uint32_t nowMs, std::uint64_t seed, bool awaitLookup = false);
    void step(std::uint32_t nowMs, std::vector<Datagram>& out);
    // True when the datagram was an answer to one of the two questions (and so is not for ENet).
    bool onPacket(Endpoint from, std::span<const std::uint8_t> packet);
    State state() const { return state_; }
    void setServer(std::size_t i, Endpoint server, std::uint32_t nowMs);
    // The initial probe has not finished: names may still be looked up, or the first question is out.
    bool lookingUp() const { return awaitLookup_ && state_ == State::Asking; }
    Endpoint server(std::size_t i) const { return server_[i]; }
    // The first available answer, also while the other server is pending.
    std::optional<Endpoint> publicEndpoint() const { return mapped_[0] ? mapped_[0] : mapped_[1]; }
    // Done with both answers and two different ports.
    bool symmetric() const { return state_ == State::Done && mapped_[0] && mapped_[1] && !(*mapped_[0] == *mapped_[1]); }
    // How many of the two servers answered.
    int answers() const { return (mapped_[0] ? 1 : 0) + (mapped_[1] ? 1 : 0); }
    const std::string& reason() const { return reason_; }
private:
    Endpoint server_[2];
    StunTransaction transaction_[2]{};
    std::optional<Endpoint> mapped_[2];
    std::uint32_t begin_, lastSent_, created_;
    bool sent_ = false, awaitLookup_ = false;
    State state_ = State::Asking;
    std::string reason_;
};

// Both sides send a small packet with the number of the match to the other side's addresses and take the first that
// answers. Only the given addresses are ever written to or believed.
class Meeting {
public:
    static constexpr std::size_t maxAddresses = 8;
    static constexpr std::uint32_t intervalMs = 100, limitMs = 10000;
    static constexpr std::size_t packetBytes = 17;   // magic 4, kind 1, number 8, the asking side's mark 4
    enum class State { Probing, Reached, Failed, Cancelled };
    Meeting(std::uint64_t number, std::vector<Endpoint> partner, std::uint32_t nowMs, bool localSymmetric = false);
    void step(std::uint32_t nowMs, std::vector<Datagram>& out);
    // True for any packet of this form (kept away from ENet whoever sent it); a probe from a given address is answered.
    bool onPacket(Endpoint from, std::span<const std::uint8_t> packet, std::vector<Datagram>& out);
    static bool isPacket(std::span<const std::uint8_t> packet);
    void cancel();
    State state() const { return state_; }
    // The first address that answered with the right number.
    std::optional<Endpoint> reached() const { return reached_; }
    const std::string& reason() const { return reason_; }
    const std::vector<Endpoint>& partner() const { return partner_; }
    unsigned strangers() const { return strangers_; }   // packets with the right number from an address that was not given
private:
    std::uint64_t number_;
    std::vector<Endpoint> partner_;
    std::uint32_t begin_, lastSent_;
    std::uint32_t mark_;   // a probe that carries it is our own: some given address belongs to this PC
    bool sent_ = false;
    unsigned strangers_ = 0;
    State state_ = State::Probing;
    std::optional<Endpoint> reached_;
    std::string reason_, failure_;
};
std::string meetingFailureText(bool localSymmetric);

class RelayPath;
// What a move through the pieces above looks like to the caller (Session): one object, one place for the ENet intercept.
class NatAgent {
public:
    // A meeting that may also go through the relay replaces the plain one while it is set (the caller makes it with startRoute).
    std::shared_ptr<RelayPath> route;
    void startRoute(std::shared_ptr<RelayPath> path);
    void startStun(Endpoint first, Endpoint second, std::uint32_t nowMs, std::uint64_t seed, bool awaitLookup = false);
    void setStunServer(std::size_t i, Endpoint server, std::uint32_t nowMs) { if (stun_) stun_->setServer(i, server, nowMs); }
    void startMeeting(std::uint64_t number, std::vector<Endpoint> partner, std::uint32_t nowMs);
    void cancel();
    // A finished question is asked again this often while no meeting runs: it keeps the router's idle port open and shows a changed one.
    static constexpr std::uint32_t stunRefreshMs = 25000;
    // Datagrams to send now.
    std::vector<Datagram> step(std::uint32_t nowMs);
    // True: the datagram was ours; give ENet nothing.
    bool onPacket(Endpoint from, std::span<const std::uint8_t> packet);
    const StunProbe* stun() const { return stun_ ? &*stun_ : nullptr; }
    bool localSymmetric() const { return stun_ && (stun_->state() == StunProbe::State::Asking ? symmetric_ : stun_->symmetric()); }
    const Meeting* meeting() const { return meeting_ ? &*meeting_ : nullptr; }
private:
    std::optional<StunProbe> stun_;
    std::optional<Meeting> meeting_;
    std::vector<Datagram> pending_;
    std::uint32_t stunAskedAt_ = 0;
    bool symmetric_ = false;   // the last finished question, for a meeting that starts while the next one is asked
};

// The router's own port for this socket; every call returns at once. Failure is normal.
class PortBackend {
public:
    enum class State { Idle, Pending, Open, Direct, Failed };
    virtual ~PortBackend() = default;
    virtual void start(std::uint16_t internalPort) = 0;
    virtual State state() = 0;
    virtual std::uint16_t externalPort() = 0;
    // Removes the mapping; may take a moment, never longer than the bound it is given.
    virtual void stop(std::uint32_t boundMs) = 0;
};
// libplum: UPnP, NAT-PMP, PCP, off the calling thread.
std::unique_ptr<PortBackend> makePlumBackend();
void shutdownPortMapping();
class PortMapper {
public:
    explicit PortMapper(std::unique_ptr<PortBackend> backend = makePlumBackend()) : backend_(std::move(backend)) {}
    ~PortMapper() { stop(); }
    PortMapper(const PortMapper&) = delete;
    PortMapper& operator=(const PortMapper&) = delete;
    void start(std::uint16_t internalPort);
    void stop(std::uint32_t boundMs = 1000);
    PortBackend::State state() const { return started_ ? backend_->state() : PortBackend::State::Idle; }
    std::uint16_t externalPort() const {
        const auto s = state();
        return s == PortBackend::State::Open || s == PortBackend::State::Direct ? backend_->externalPort() : 0;
    }
private:
    std::unique_ptr<PortBackend> backend_;
    bool started_ = false;
};
}

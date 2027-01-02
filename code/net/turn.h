#pragma once
#include "nat.h"
#include "turn_crypto.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A small TURN client (RFC 8656, long-term credentials, UDP, IPv4) for the ENet socket. It owns no socket, resolves no name and reads no
// clock: the caller moves the packets and passes the time in milliseconds. A credential is never logged or traced.
namespace mc2::net {
struct TurnCredentials {
    std::string username, credential;
    bool valid() const { return !username.empty() && username.size() <= 256 && !credential.empty() && credential.size() <= 512; }
};

namespace turnwire {
using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;
inline constexpr std::uint32_t cookie = 0x2112A442u;
inline constexpr std::uint16_t Allocate = 0x0003, Refresh = 0x0004, Send = 0x0016, Data = 0x0017, CreatePermission = 0x0008, ChannelBind = 0x0009,
    Username = 0x0006, Integrity = 0x0008, ErrorCode = 0x0009, ChannelNumber = 0x000C, Lifetime = 0x000D, XorPeer = 0x0012, Payload = 0x0013,
    Realm = 0x0014, Nonce = 0x0015, XorRelayed = 0x0016, RequestedTransport = 0x0019, XorMapped = 0x0020, Fingerprint = 0x8028;
std::uint16_t read16(const std::uint8_t* p);
std::uint32_t read32(const std::uint8_t* p);
void put16(Bytes& out, std::uint16_t value);
void put32(Bytes& out, std::uint32_t value);
StunTransaction transaction();
Bytes begin(std::uint16_t type, const StunTransaction& id);
void attribute(Bytes& out, std::uint16_t type, View value);
void text(Bytes& out, std::uint16_t type, std::string_view value);
void number(Bytes& out, std::uint16_t type, std::uint32_t value);
void address(Bytes& out, std::uint16_t type, Endpoint endpoint);
void finish(Bytes& out);
void sign(Bytes& out, const turncrypto::Key& key);

struct Message {
    std::uint16_t type = 0;
    StunTransaction id{};
    std::optional<Endpoint> peer, relayed, mapped;
    std::optional<std::uint32_t> lifetime;
    unsigned error = 0;
    std::string realm, nonce, username;
    View data{};
    bool hasData = false;
    std::optional<std::uint16_t> channel;
    bool udpRequested = false;
    std::size_t integrityOffset = 0;
    View integrity{};
};
// Nothing for a packet that is not well formed.
std::optional<Message> parse(View packet);
bool verify(View packet, const Message& message, const turncrypto::Key& key);
}

class TurnClient {
public:
    using Bytes = turnwire::Bytes;
    using View = turnwire::View;
    static constexpr std::uint16_t channelNumber = 0x4000;
    enum class State { Idle, Allocating, Permitting, Ready, Binding, Bound, Failed, Closed };
    // Why it failed, for the log only (never the sentence); it stays after close().
    enum class Failure { None, SignInRefused, SignInExpired, ConnectionRefused, Other };
    struct Incoming { Endpoint peer; View payload; };
    // The server is asked on its own port first; 3478 that stays silent for 2 s is followed by 443 (a fresh question).
    void start(Endpoint server, Endpoint advertisedGuest, TurnCredentials credentials, std::uint32_t now);
    void step(std::uint32_t now, std::vector<Datagram>& out);
    // For datagrams from server() only: control answers are consumed here, data comes back as the guest's own address and payload.
    std::optional<Incoming> receive(View packet, std::uint32_t now);
    // The caller has checked a meeting packet that came through this server: the guest's real port, bound to a channel.
    bool learn(Endpoint peer, std::uint32_t now);
    Datagram wrap(Endpoint peer, View payload) const;
    // The allocation is deleted (one datagram); nothing more is sent afterwards.
    void close(std::vector<Datagram>& out);
    State state() const { return state_; }
    Endpoint server() const { return server_; }
    Endpoint relayed() const { return relay_; }
    Endpoint peer() const { return peer_; }
    bool usable() const { return state_ == State::Ready || state_ == State::Binding || state_ == State::Bound; }
    bool failed() const { return state_ == State::Failed; }
    const std::string& reason() const { return reason_; }
    Failure failure() const { return failure_; }
private:
    struct Request {
        std::uint16_t method = 0;
        StunTransaction id{};
        Bytes bytes;
        std::uint32_t started = 0, sent = 0;
        unsigned attempts = 0, staleRetries = 0;
        bool authenticated = false;
    };
    void request(std::uint16_t method, std::uint32_t now, unsigned staleRetries = 0);
    Bytes build(std::uint16_t method, const StunTransaction& id, bool deleting = false) const;
    void fail(std::string reason, Failure failure = Failure::Other);
    void allocationLifetime(std::uint32_t seconds, std::uint32_t now);
    Endpoint server_{}, advertised_{}, relay_{}, peer_{};
    TurnCredentials credentials_;
    std::string realm_, nonce_;
    turncrypto::Key key_{};
    State state_ = State::Idle;
    std::optional<Request> active_;
    std::uint32_t allocatedAt_ = 0, allocationMs_ = 0, permissionAt_ = 0, channelAt_ = 0, started_ = 0;
    bool alternateTried_ = false, authenticated_ = false, bound_ = false, bindAttempted_ = false;
    std::string reason_;
    Failure failure_ = Failure::None;
};
}

#include "turn.h"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace mc2::net {
namespace turnwire {
std::uint16_t read16(const std::uint8_t* p) { return static_cast<std::uint16_t>((static_cast<unsigned>(p[0]) << 8) | p[1]); }
std::uint32_t read32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) | (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}
void put16(Bytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}
void put32(Bytes& out, std::uint32_t value) {
    put16(out, static_cast<std::uint16_t>(value >> 16));
    put16(out, static_cast<std::uint16_t>(value));
}
StunTransaction transaction() {
    StunTransaction id{};
    turncrypto::randomBytes(id);
    return id;
}
Bytes begin(std::uint16_t type, const StunTransaction& id) {
    Bytes out;
    out.reserve(256);
    put16(out, type);
    put16(out, 0);
    put32(out, cookie);
    out.insert(out.end(), id.begin(), id.end());
    return out;
}
namespace {
void setLength(Bytes& out, std::size_t n) {
    if (out.size() < 20 || n > 65535) throw std::length_error("relay message too large");
    out[2] = static_cast<std::uint8_t>(n >> 8);
    out[3] = static_cast<std::uint8_t>(n);
}
std::optional<Endpoint> decodeAddress(View value) {
    if (value.size() != 8 || value[1] != 1) return std::nullopt;
    Endpoint e{read32(value.data() + 4) ^ cookie, static_cast<std::uint16_t>(read16(value.data() + 2) ^ 0x2112u)};
    if (!e.ip || !e.port) return std::nullopt;
    return e;
}
bool stringValue(View input, std::string& out, std::size_t maximum) {
    if (input.empty() || input.size() > maximum || !out.empty()) return false;
    for (auto c : input)
        if (c == 0 || c == '\r' || c == '\n') return false;
    out.assign(reinterpret_cast<const char*>(input.data()), input.size());
    return true;
}
}
void attribute(Bytes& out, std::uint16_t type, View value) {
    if (value.size() > 65535) throw std::length_error("relay attribute too large");
    put16(out, type);
    put16(out, static_cast<std::uint16_t>(value.size()));
    out.insert(out.end(), value.begin(), value.end());
    while (out.size() % 4) out.push_back(0);
}
void text(Bytes& out, std::uint16_t type, std::string_view value) {
    attribute(out, type, {reinterpret_cast<const std::uint8_t*>(value.data()), value.size()});
}
void number(Bytes& out, std::uint16_t type, std::uint32_t value) {
    put16(out, type);
    put16(out, 4);
    put32(out, value);
}
void address(Bytes& out, std::uint16_t type, Endpoint endpoint) {
    put16(out, type);
    put16(out, 8);
    put16(out, 1);
    put16(out, static_cast<std::uint16_t>(endpoint.port ^ 0x2112u));
    put32(out, endpoint.ip ^ cookie);
}
void finish(Bytes& out) {
    if (out.size() < 20) throw std::length_error("invalid relay header");
    setLength(out, out.size() - 20);
}
// The length field counts the integrity attribute (24 bytes) that follows; the hash covers everything before it.
void sign(Bytes& out, const turncrypto::Key& key) {
    if (out.size() < 20) throw std::length_error("invalid relay header");
    setLength(out, out.size() - 20 + 24);
    const auto mac = turncrypto::hmacSha1(key, out);
    attribute(out, Integrity, mac);
}

std::optional<Message> parse(View packet) {
    if (packet.size() < 20 || packet.size() > 4096 || (packet[0] & 0xC0u) != 0 || read32(packet.data() + 4) != cookie) return std::nullopt;
    const std::size_t declared = read16(packet.data() + 2);
    if (declared % 4 != 0 || declared != packet.size() - 20) return std::nullopt;
    Message m;
    m.type = read16(packet.data());
    std::copy_n(packet.begin() + 8, 12, m.id.begin());
    bool fingerprint = false;
    for (std::size_t pos = 20; pos < packet.size();) {
        if (packet.size() - pos < 4 || fingerprint) return std::nullopt;
        const auto kind = read16(packet.data() + pos);
        const std::size_t n = read16(packet.data() + pos + 2);
        const auto start = pos;
        pos += 4;
        const std::size_t padded = (n + 3u) & ~std::size_t{3};
        if (padded > packet.size() - pos) return std::nullopt;
        const View v = packet.subspan(pos, n);
        pos += padded;
        // Nothing after the integrity attribute is believed, except the fingerprint.
        if (m.integrityOffset && kind != Fingerprint) return std::nullopt;
        switch (kind) {
        case Username: if (!stringValue(v, m.username, 256)) return std::nullopt; break;
        case Realm: if (!stringValue(v, m.realm, 256)) return std::nullopt; break;
        case Nonce: if (!stringValue(v, m.nonce, 768)) return std::nullopt; break;
        case ErrorCode:
            if (n < 4 || m.error || v[3] > 99) return std::nullopt;
            m.error = (v[2] & 7u) * 100u + v[3];
            break;
        case Lifetime:
            if (n != 4 || m.lifetime) return std::nullopt;
            m.lifetime = read32(v.data());
            break;
        case XorPeer: if (m.peer || !(m.peer = decodeAddress(v))) return std::nullopt; break;
        case XorRelayed: if (m.relayed || !(m.relayed = decodeAddress(v))) return std::nullopt; break;
        case XorMapped: if (m.mapped || !(m.mapped = decodeAddress(v))) return std::nullopt; break;
        case Payload:
            if (m.hasData) return std::nullopt;
            m.hasData = true;
            m.data = v;
            break;
        case Integrity:
            if (n != 20 || m.integrityOffset) return std::nullopt;
            m.integrityOffset = start;
            m.integrity = v;
            break;
        case ChannelNumber:
            if (n != 4 || m.channel) return std::nullopt;
            m.channel = read16(v.data());
            break;
        case RequestedTransport:
            if (n != 4) return std::nullopt;
            m.udpRequested = v[0] == 17;
            break;
        case Fingerprint:
            if (n != 4) return std::nullopt;
            fingerprint = true;
            break;
        default:
            // Only the long-term MD5 / HMAC-SHA1 way is spoken; an unknown required attribute must not change that silently.
            if (kind < 0x8000) return std::nullopt;
            break;
        }
    }
    return m;
}

bool verify(View packet, const Message& m, const turncrypto::Key& key) {
    if (m.integrityOffset < 20 || m.integrityOffset + 24 > packet.size() || m.integrity.size() != 20) return false;
    Bytes prefix(packet.begin(), packet.begin() + static_cast<std::ptrdiff_t>(m.integrityOffset));
    setLength(prefix, prefix.size() - 20 + 24);
    return turncrypto::equal(turncrypto::hmacSha1(key, prefix), m.integrity);
}
}

using namespace turnwire;

void TurnClient::fail(std::string reason, Failure failure) {
    active_.reset();
    state_ = State::Failed;
    reason_ = std::move(reason);
    failure_ = failure;
}

void TurnClient::start(Endpoint server, Endpoint advertisedGuest, TurnCredentials credentials, std::uint32_t now) {
    *this = TurnClient{};
    if (!server.ip || !server.port || !advertisedGuest.ip || !advertisedGuest.port || !credentials.valid()) {
        fail("The relay is not set up.");
        return;
    }
    server_ = server;
    advertised_ = advertisedGuest;
    credentials_ = std::move(credentials);
    started_ = now;
    state_ = State::Allocating;
    request(Allocate, now);
}

TurnClient::Bytes TurnClient::build(std::uint16_t method, const StunTransaction& id, bool deleting) const {
    auto out = begin(method, id);
    switch (method) {
    case Allocate: number(out, RequestedTransport, 17u << 24); break;
    case Refresh: number(out, Lifetime, deleting ? 0u : 600u); break;
    case CreatePermission: address(out, XorPeer, peer_.port ? peer_ : advertised_); break;
    case ChannelBind:
        number(out, ChannelNumber, static_cast<std::uint32_t>(channelNumber) << 16);
        address(out, XorPeer, peer_);
        break;
    default: throw std::logic_error("unknown relay request");
    }
    if (authenticated_) {
        text(out, Username, credentials_.username);
        text(out, Realm, realm_);
        text(out, Nonce, nonce_);
        sign(out, key_);
    } else {
        finish(out);
    }
    return out;
}

void TurnClient::request(std::uint16_t method, std::uint32_t now, unsigned staleRetries) {
    Request r;
    r.method = method;
    r.id = transaction();
    r.started = now;
    r.staleRetries = staleRetries;
    r.authenticated = authenticated_;
    r.bytes = build(method, r.id);
    active_ = std::move(r);
}

void TurnClient::allocationLifetime(std::uint32_t seconds, std::uint32_t now) {
    if (seconds < 10) {
        fail("The relay did not grant a usable connection.");
        return;
    }
    allocatedAt_ = now;
    allocationMs_ = (std::min)(seconds, 86400u) * 1000u;
}

void TurnClient::step(std::uint32_t now, std::vector<Datagram>& out) {
    if (state_ == State::Idle || state_ == State::Closed || state_ == State::Failed) return;
    if (relay_.port && now - allocatedAt_ >= allocationMs_) {
        fail("The relay connection ran out.");
        return;
    }
    // Port 3478 silent for 2 s: the same question on 443, a different five-tuple, so the old challenge is dropped.
    if (!relay_.port && !alternateTried_ && server_.port == 3478 && now - started_ >= 2000 && !authenticated_) {
        alternateTried_ = true;
        server_.port = 443;
        realm_.clear();
        nonce_.clear();
        request(Allocate, now);
    }
    if (!active_ && usable()) {
        if (now - allocatedAt_ >= allocationMs_ / 2) request(Refresh, now);
        else if (bound_ && now - channelAt_ >= 180000) request(ChannelBind, now);   // a bind renews the permission too
        else if (!bound_ && now - permissionAt_ >= 180000) request(CreatePermission, now);
    }
    if (!active_) return;
    auto& r = *active_;
    // Renewals can span the match recovery window while the allocation is still valid.
    const std::uint32_t timeout = r.method == Allocate ? 4500u :
        r.method == ChannelBind && !bound_ ? 2500u : usable() ? 65000u : 12000u;
    if (now - r.started >= timeout) {
        if (r.method == ChannelBind && !bound_) {   // Send and Data indications still work
            active_.reset();
            state_ = State::Ready;
            return;
        }
        fail("The relay did not answer.");
        return;
    }
    static constexpr std::uint32_t retry[] = {250, 500, 1000, 2000, 2000};
    if (r.attempts && now - r.sent < retry[(std::min)(r.attempts - 1, 4u)]) return;
    out.push_back({server_, r.bytes});
    r.sent = now;
    ++r.attempts;
}

std::optional<TurnClient::Incoming> TurnClient::receive(View packet, std::uint32_t now) {
    if (state_ == State::Failed || state_ == State::Closed || state_ == State::Idle || packet.size() < 4) return std::nullopt;
    const auto first = read16(packet.data());
    if (first >= 0x4000 && first <= 0x7FFF) {
        if (first != channelNumber || !peer_.port || !bindAttempted_ || !usable()) return std::nullopt;
        const std::size_t n = read16(packet.data() + 2);
        if (!n || n > 1500 || n > packet.size() - 4) return std::nullopt;
        const auto trailing = packet.size() - 4 - n;
        if (trailing != 0 && trailing != ((4u - (n % 4u)) % 4u)) return std::nullopt;   // over UDP the padding is optional
        return Incoming{peer_, packet.subspan(4, n)};
    }
    const auto parsed = parse(packet);
    if (!parsed) return std::nullopt;
    const auto& m = *parsed;
    if (m.type == Data) {
        if (!usable() || !m.peer || !m.hasData || m.data.empty() || m.data.size() > 1500 || m.peer->ip != advertised_.ip) return std::nullopt;
        if (peer_.port && *m.peer != peer_) return std::nullopt;
        return Incoming{*m.peer, m.data};
    }
    if (!active_ || m.id != active_->id) return std::nullopt;
    const Request r = *active_;
    const auto success = static_cast<std::uint16_t>(r.method | 0x0100);
    const auto error = static_cast<std::uint16_t>(r.method | 0x0110);
    if (m.type != success && m.type != error) return std::nullopt;
    if (m.type == error && m.error == 401 && r.method == Allocate && !r.authenticated) {
        if (m.realm.empty() || m.nonce.empty()) return std::nullopt;
        realm_ = m.realm;
        nonce_ = m.nonce;
        key_ = turncrypto::md5(credentials_.username + ":" + realm_ + ":" + credentials_.credential);
        authenticated_ = true;
        request(Allocate, now);
        return std::nullopt;
    }
    if (m.type == error && m.error == 438 && r.authenticated) {
        if (m.nonce.empty() || m.realm != realm_ || r.staleRetries >= 2) {
            fail("The relay sign-in ran out.", Failure::SignInExpired);
            return std::nullopt;
        }
        // A stale-nonce answer may come without integrity; if it has one it must be right.
        if (m.integrityOffset && !verify(packet, m, key_)) return std::nullopt;
        nonce_ = m.nonce;
        request(r.method, now, r.staleRetries + 1);
        return std::nullopt;
    }
    if (m.type == error && m.error == 401 && r.authenticated) {
        fail("The relay refused the sign-in.", Failure::SignInRefused);
        return std::nullopt;
    }
    if (!r.authenticated || !verify(packet, m, key_)) return std::nullopt;
    active_.reset();
    if (m.type == error) {
        if (r.method == ChannelBind && !bound_ && (m.error == 400 || m.error == 420)) {
            state_ = State::Ready;
            return std::nullopt;
        }
        fail("The relay refused the connection.", Failure::ConnectionRefused);
        return std::nullopt;
    }
    switch (r.method) {
    case Allocate:
        if (!m.relayed || !m.lifetime) {
            fail("The relay gave no address.");
            break;
        }
        relay_ = *m.relayed;
        allocationLifetime(*m.lifetime, now);
        if (failed()) break;
        state_ = State::Permitting;
        request(CreatePermission, now);
        break;
    case CreatePermission:
        permissionAt_ = now;
        state_ = bound_ ? State::Bound : State::Ready;
        break;
    case ChannelBind:
        bound_ = true;
        channelAt_ = permissionAt_ = now;
        state_ = State::Bound;
        break;
    case Refresh:
        if (!m.lifetime) {
            fail("The relay did not renew the connection.");
            break;
        }
        allocationLifetime(*m.lifetime, now);
        break;
    }
    return std::nullopt;
}

bool TurnClient::learn(Endpoint peer, std::uint32_t now) {
    if (!usable() || !peer.port || peer.ip != advertised_.ip) return false;
    if (peer_.port) return peer_ == peer;
    peer_ = peer;
    if (!active_) {
        bindAttempted_ = true;
        state_ = State::Binding;
        request(ChannelBind, now);
    }
    return true;
}

Datagram TurnClient::wrap(Endpoint peer, View payload) const {
    if (!usable() || payload.empty() || payload.size() > 1500 || peer.ip != advertised_.ip || (peer_.port && peer != peer_))
        throw std::runtime_error("invalid relay destination");
    Bytes out;
    if (bound_) {
        out.reserve(payload.size() + 4);
        put16(out, channelNumber);
        put16(out, static_cast<std::uint16_t>(payload.size()));
        out.insert(out.end(), payload.begin(), payload.end());
    } else {
        out = begin(Send, transaction());
        address(out, XorPeer, peer);
        attribute(out, Payload, payload);
        finish(out);
    }
    return {server_, std::move(out)};
}

void TurnClient::close(std::vector<Datagram>& out) {
    if (state_ == State::Closed) return;
    if (relay_.port && authenticated_) out.push_back({server_, build(Refresh, transaction(), true)});
    active_.reset();
    state_ = State::Closed;
    credentials_ = {};
    key_.fill(0);
    nonce_.clear();
    realm_.clear();
}
}

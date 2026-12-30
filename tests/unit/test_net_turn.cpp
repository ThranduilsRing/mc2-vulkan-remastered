// Trigger paths: code/net/turn.cpp, code/net/turn_crypto.cpp, code/net/relay_path.cpp, code/net/session.cpp, 3rdparty/enet.
#include "doctest.h"
#include "net/relay_path.h"
#include "net/session.h"
#include <enet/enet.h>
#include <chrono>
#include <deque>
#include <string>
#include <thread>
using namespace mc2::net;
using namespace mc2::net::turnwire;

namespace {
std::string hex(std::span<const std::uint8_t> bytes) {
    std::string out;
    for (auto b : bytes) { out += "0123456789abcdef"[b >> 4]; out += "0123456789abcdef"[b & 15]; }
    return out;
}
Bytes bytesOf(std::string_view text) { return Bytes(text.begin(), text.end()); }

// A TURN server that speaks the long-term credential way: 401 with realm and nonce first, 438 for a stale nonce, signed answers.
struct FakeTurn {
    Endpoint server{0x7f000001u, 3478}, relay{0x7f000001u, 49000};
    std::string username = "test-user", password = "test-password", realm = "unit.test", nonce = "nonce-a";
    turncrypto::Key key = turncrypto::md5(username + ":" + realm + ":" + password);
    bool allocated = false, permitted = false, bound = false, staleNext = false, rejectBind = false;
    unsigned allocations = 0, refreshes = 0, permissions = 0, bindings = 0, challenges = 0;
    Endpoint permittedPeer{}, boundPeer{};
    Bytes response(const Message& m, bool success) { return begin(static_cast<std::uint16_t>(m.type | (success ? 0x0100 : 0x0110)), m.id); }
    Bytes challenge(const Message& m, unsigned code) {
        ++challenges;
        auto out = response(m, false);
        number(out, ErrorCode, ((code / 100u) << 8) | (code % 100u));
        text(out, Realm, realm);
        text(out, Nonce, nonce);
        finish(out);
        return out;
    }
    Bytes control(View packet) {
        const auto parsed = parse(packet);
        REQUIRE(parsed.has_value());
        const auto& m = *parsed;
        if (!m.integrityOffset) return challenge(m, 401);
        if (m.username != username || m.realm != realm || !verify(packet, m, key)) return challenge(m, 401);
        if (staleNext) { staleNext = false; nonce += "-renewed"; return challenge(m, 438); }
        if (m.nonce != nonce) return challenge(m, 438);
        auto out = response(m, true);
        switch (m.type) {
        case Allocate:
            REQUIRE(m.udpRequested);
            allocated = true; ++allocations;
            address(out, XorRelayed, relay);
            address(out, XorMapped, Endpoint{0x7f000001u, 40100});
            number(out, Lifetime, 600);
            break;
        case CreatePermission:
            REQUIRE(allocated); REQUIRE(m.peer.has_value());
            permitted = true; permittedPeer = *m.peer; ++permissions;
            break;
        case ChannelBind:
            REQUIRE(allocated); REQUIRE(m.peer.has_value()); REQUIRE(m.channel.has_value());
            if (rejectBind) { auto e = response(m, false); number(e, ErrorCode, 4u << 8); sign(e, key); return e; }
            CHECK(*m.channel == TurnClient::channelNumber);
            ++bindings; bound = true; boundPeer = permittedPeer = *m.peer;
            break;
        case Refresh:
            REQUIRE(m.lifetime.has_value());
            ++refreshes;
            if (*m.lifetime == 0) allocated = permitted = bound = false;
            number(out, Lifetime, *m.lifetime);
            break;
        default: FAIL("unexpected TURN method");
        }
        sign(out, key);
        return out;
    }
    // A datagram from a guest to the relayed address, as the client gets it.
    Bytes fromGuest(Endpoint peer, View payload) {
        if (!allocated || !permitted || peer.ip != permittedPeer.ip) return {};
        Bytes out;
        if (bound && peer == boundPeer) {
            put16(out, TurnClient::channelNumber);
            put16(out, static_cast<std::uint16_t>(payload.size()));
            out.insert(out.end(), payload.begin(), payload.end());
            return out;
        }
        out = begin(Data, transaction());
        address(out, XorPeer, peer);
        attribute(out, Payload, payload);
        finish(out);
        return out;
    }
    // What the client sent for the guest: the payload and where it goes.
    std::pair<Endpoint, Bytes> toGuest(View packet) {
        if (packet.size() >= 4 && read16(packet.data()) == TurnClient::channelNumber) {
            REQUIRE(bound);
            const auto n = read16(packet.data() + 2);
            REQUIRE(packet.size() == 4u + n);
            return {boundPeer, Bytes(packet.begin() + 4, packet.end())};
        }
        const auto m = parse(packet);
        REQUIRE(m.has_value());
        REQUIRE(m->type == Send);
        REQUIRE(m->hasData);
        REQUIRE(m->peer.has_value());
        REQUIRE(m->peer->ip == permittedPeer.ip);
        return {*m->peer, Bytes(m->data.begin(), m->data.end())};
    }
};
void exchangeControl(TurnClient& client, FakeTurn& server, std::uint32_t now) {
    std::vector<Datagram> out;
    client.step(now, out);
    for (const auto& d : out) {
        CHECK(d.to == server.server);
        client.receive(server.control(d.bytes), now + 1);
    }
}
void allocate(TurnClient& client, FakeTurn& server, Endpoint advertised) {
    client.start(server.server, advertised, {server.username, server.password}, 0);
    exchangeControl(client, server, 0);
    exchangeControl(client, server, 10);
    exchangeControl(client, server, 20);
    REQUIRE(client.usable());
    REQUIRE(server.allocated);
    REQUIRE(server.permitted);
}
const Endpoint guestAdvertised{0x7f000001u, 41000}, guestActual{0x7f000001u, 51003};
}

TEST_CASE("net turn the hashes are the known ones") {
    CHECK(hex(turncrypto::md5("")) == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(hex(turncrypto::md5("abc")) == "900150983cd24fb0d6963f7d28e17f72");
    const auto key = bytesOf("Jefe"), data = bytesOf("what do ya want for nothing?");   // RFC 2202 case 2
    CHECK(hex(turncrypto::hmacSha1(key, data)) == "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79");
    std::array<std::uint8_t, 12> a{}, b{};
    turncrypto::randomBytes(a); turncrypto::randomBytes(b);
    CHECK(a != b);
}

TEST_CASE("net turn Allocate with a 401 challenge, permission by address, the guest's port learned from the first datagram, then a channel") {
    FakeTurn server; TurnClient client;
    allocate(client, server, guestAdvertised);
    CHECK(client.relayed() == server.relay);
    CHECK(server.allocations == 1); CHECK(server.permissions == 1);
    CHECK(server.challenges == 1);
    const Bytes probe{'M', 'C', '2', 'R', 1, 2, 3};
    const auto received = client.receive(server.fromGuest(guestActual, probe), 30);
    REQUIRE(received);
    CHECK(received->peer == guestActual);
    CHECK(Bytes(received->payload.begin(), received->payload.end()) == probe);
    REQUIRE(client.learn(guestActual, 31));
    const auto indication = client.wrap(guestActual, probe);   // before the bind: a Send indication
    CHECK(read16(indication.bytes.data()) == Send);
    CHECK(server.toGuest(indication.bytes).second == probe);
    exchangeControl(client, server, 32);
    REQUIRE(client.state() == TurnClient::State::Bound);
    CHECK(server.boundPeer == guestActual);
    const auto channel = client.wrap(guestActual, probe);   // after it: ChannelData, 4 bytes more
    CHECK(read16(channel.bytes.data()) == TurnClient::channelNumber);
    CHECK(channel.bytes.size() == probe.size() + 4);
    CHECK(server.toGuest(channel.bytes).second == probe);
    const auto decoded = client.receive(server.fromGuest(guestActual, probe), 40);
    REQUIRE(decoded);
    CHECK(decoded->peer == guestActual);
    // ChannelData with and without the padding to four bytes, a wrong channel, a wrong length, another port, another address
    auto padded = server.fromGuest(guestActual, probe); padded.resize(padded.size() + 1);
    CHECK(client.receive(padded, 41));
    auto wrongChannel = server.fromGuest(guestActual, probe); wrongChannel[1] = 0x01;
    CHECK_FALSE(client.receive(wrongChannel, 42));
    auto wrongLength = server.fromGuest(guestActual, probe); wrongLength[3] = 99;
    CHECK_FALSE(client.receive(wrongLength, 43));
    CHECK_FALSE(client.receive(client.wrap(guestActual, probe).bytes, 44));   // not a Data indication
    auto other = begin(Data, transaction());
    address(other, XorPeer, Endpoint{0x7f000001u, 51004}); attribute(other, Payload, probe); finish(other);
    CHECK_FALSE(client.receive(other, 45));   // same address, another port after the choice
    auto stranger = begin(Data, transaction());
    address(stranger, XorPeer, Endpoint{0x7f000002u, 51003}); attribute(stranger, Payload, probe); finish(stranger);
    CHECK_FALSE(client.receive(stranger, 46));
}

TEST_CASE("net turn a wrong credential, a forged or damaged answer and a lost request") {
    {
        FakeTurn server; TurnClient client;
        client.start(server.server, guestAdvertised, {server.username, "wrong-password"}, 0);
        exchangeControl(client, server, 0); exchangeControl(client, server, 10);
        CHECK(client.failed()); CHECK_FALSE(server.allocated);
    }
    {
        FakeTurn server; TurnClient client;
        client.start(server.server, guestAdvertised, {server.username, server.password}, 0);
        exchangeControl(client, server, 0);
        std::vector<Datagram> out;
        client.step(10, out);
        REQUIRE(out.size() == 1);
        auto answer = server.control(out[0].bytes);
        answer.back() ^= 1;   // the integrity check fails
        client.receive(answer, 11);
        CHECK_FALSE(client.usable()); CHECK(client.relayed().port == 0);
        auto truncated = server.control(out[0].bytes);
        truncated.resize(truncated.size() - 4);
        client.receive(truncated, 12);
        CHECK_FALSE(client.usable());
    }
    {
        FakeTurn server; TurnClient client;
        client.start(server.server, guestAdvertised, {server.username, server.password}, 0);
        std::vector<Datagram> first, early, retry;
        client.step(0, first); client.step(100, early); client.step(250, retry);
        REQUIRE(first.size() == 1);
        CHECK(early.empty());
        REQUIRE(retry.size() == 1);
        CHECK(retry[0].bytes == first[0].bytes);   // the same transaction again
    }
    {
        TurnClient client;
        client.start({}, guestAdvertised, {"u", "p"}, 0);
        CHECK(client.failed());
        client.start(FakeTurn{}.server, guestAdvertised, {"u", std::string(513, 'x')}, 0);
        CHECK(client.failed());
    }
}

TEST_CASE("net turn a stale nonce is answered with a fresh signed request, refresh and channel run apart, a refused channel keeps indications") {
    FakeTurn server; TurnClient client;
    allocate(client, server, guestActual);
    REQUIRE(client.learn(guestActual, 30));
    exchangeControl(client, server, 31);
    REQUIRE(server.bindings == 1);
    exchangeControl(client, server, 181000);
    CHECK(server.bindings == 2);
    server.staleNext = true;
    exchangeControl(client, server, 301000);
    exchangeControl(client, server, 301010);
    CHECK_FALSE(client.failed());
    CHECK(server.refreshes == 1);
    CHECK(client.usable());
    FakeTurn other; TurnClient second;
    allocate(second, other, guestActual);
    other.rejectBind = true;
    REQUIRE(second.learn(guestActual, 30));
    exchangeControl(second, other, 31);
    CHECK(second.usable());
    const Bytes payload{1, 2, 3, 4, 5};
    const auto out = second.wrap(guestActual, payload);
    CHECK(read16(out.bytes.data()) == Send);
    CHECK(other.toGuest(out.bytes).second == payload);
    std::vector<Datagram> gone;   // teardown: an authenticated zero lifetime, once
    client.close(gone);
    REQUIRE(gone.size() == 1);
    server.control(gone.front().bytes);
    CHECK_FALSE(server.allocated);
    gone.clear(); client.close(gone);
    CHECK(gone.empty());
}

TEST_CASE("net turn port 3478 silent for 2 s: the same question goes to 443, an answer from the old one is not believed") {
    FakeTurn server; TurnClient client;
    client.start(server.server, guestAdvertised, {server.username, server.password}, 0);
    std::vector<Datagram> out;
    for (std::uint32_t now = 0; now < 2600; now += 100) client.step(now, out);
    REQUIRE_FALSE(out.empty());
    CHECK(out.front().to.port == 3478);
    CHECK(out.back().to.port == 443);
    CHECK(client.server().port == 443);
    client.receive(server.control(out.front().bytes), 2700);   // the late answer to the first question
    CHECK(client.state() == TurnClient::State::Allocating);
    // a counter that wraps at 2^32 keeps its timers
    FakeTurn wrap; TurnClient late;
    late.start(wrap.server, guestAdvertised, {wrap.username, wrap.password}, 0xFFFFFF00u);
    exchangeControl(late, wrap, 0xFFFFFF00u); exchangeControl(late, wrap, 0xFFFFFF10u); exchangeControl(late, wrap, 0xFFFFFF20u);
    REQUIRE(late.usable());
    exchangeControl(late, wrap, 0xFFFFFF20u + 301000u);
    CHECK(wrap.refreshes == 1);
}

namespace {
// Two RelayPaths and a fake TURN server in one simulated network; no direct way unless asked for.
struct Sim {
    FakeTurn turn;
    Endpoint hostAddress{0x0a000001u, 23460}, guestSeen{0x7f000001u, 51003};
    RelayPath host, guest;
    bool direct = false, offerSent = false;
    unsigned dropEvery = 0, counter = 0, enetToHost = 0, enetToGuest = 0;
    std::uint32_t now = 0;
    std::deque<std::tuple<Endpoint, Endpoint, Bytes>> wire;   // from, to, bytes
    Sim(bool force = false, std::uint64_t hostNumber = 42, std::uint64_t guestNumber = 42)
        : host(true, hostNumber, {guestAdvertised}, guestAdvertised, 0, force), guest(false, guestNumber, {hostAddress}, hostAddress, 0, force) {
        turn.relay = Endpoint{0x7f000001u, 49000};
        host.server(turn.server);
        host.credentials({turn.username, turn.password});
    }
    void post(Endpoint from, const Datagram& d) { wire.emplace_back(from, d.to, d.bytes); }
    void receive(RelayPath& path, bool toHost, Endpoint from, const Bytes& bytes) {
        Endpoint at = from; RelayPath::View view(bytes);
        if (!path.receive(at, view, now)) (toHost ? enetToHost : enetToGuest)++;
    }
    void run(std::uint32_t ms) {
        for (const auto end = now + ms; now < end; now += 10) {
            std::vector<Datagram> h, g;
            host.step(now, h); guest.step(now, g);
            if (!offerSent && host.publishable().port) { guest.offer(host.publishable()); offerSent = true; }   // the list service
            for (const auto& d : h) post(hostAddress, d);
            for (const auto& d : g) post(guestSeen, d);
            std::deque<std::tuple<Endpoint, Endpoint, Bytes>> arriving; arriving.swap(wire);
            for (auto& [from, to, bytes] : arriving) {
                if (dropEvery && ++counter % dropEvery == 0) continue;
                if (to == turn.server && from == hostAddress) {
                    const bool data = bytes.size() >= 4 && ((bytes[0] & 0xC0) == 0x40 || read16(bytes.data()) == Send);
                    if (data) { const auto [peer, payload] = turn.toGuest(bytes); wire.emplace_back(turn.relay, peer, payload); }
                    else wire.emplace_back(turn.server, hostAddress, turn.control(bytes));
                } else if (to == turn.relay) {
                    if (const auto wrapped = turn.fromGuest(from, bytes); !wrapped.empty()) wire.emplace_back(turn.server, hostAddress, wrapped);
                } else if (direct && to == hostAddress) receive(host, true, from, bytes);
                else if (direct && to == guestAdvertised) receive(guest, false, hostAddress, bytes);
                else if (to == hostAddress) receive(host, true, from, bytes);
                else if (to == guestSeen) receive(guest, false, from, bytes);
            }
        }
    }
};
}

TEST_CASE("net relay path no direct way: after 3 s the relay is used, one way is agreed by both and kept; ENet bytes go through it") {
    Sim sim;
    sim.run(2900);
    CHECK(sim.turn.allocations == 0);   // not before 3 s
    CHECK(sim.host.assistanceWanted(2900) == false);
    sim.run(4000);
    CHECK(sim.turn.allocations == 1);
    REQUIRE(sim.host.route() == RelayPath::Route::Relay);
    REQUIRE(sim.guest.route() == RelayPath::Route::Relay);
    CHECK(sim.host.ready()); CHECK(sim.guest.ready());
    CHECK(sim.host.target() == sim.guestSeen);   // the host's peer is the guest's real address
    CHECK(sim.guest.target() == sim.turn.relay);
    const Bytes payload{9, 8, 7, 6, 5};
    sim.post(sim.hostAddress, sim.host.outgoing(sim.guestSeen, payload));
    sim.post(sim.guestSeen, sim.guest.outgoing(sim.turn.relay, payload));
    sim.run(100);
    CHECK(sim.enetToHost == 1); CHECK(sim.enetToGuest == 1);
    CHECK_THROWS(sim.host.outgoing(Endpoint{1, 2}, payload));
    sim.host.connected(); sim.guest.connected();
    sim.run(20000);
    CHECK_FALSE(sim.host.failed()); CHECK_FALSE(sim.guest.failed());   // the 10 s end does not apply once ENet is connected
    std::vector<Datagram> out;
    sim.host.close(out);
    REQUIRE(out.size() == 1);
    sim.turn.control(out[0].bytes);
    CHECK_FALSE(sim.turn.allocated);
}

TEST_CASE("net relay path a working direct way is chosen without the relay; nothing works: it ends with the plain reason; another number is ignored") {
    {
        Sim sim; sim.direct = true;
        sim.run(2900);
        CHECK(sim.host.route() == RelayPath::Route::Direct); CHECK(sim.guest.route() == RelayPath::Route::Direct);
        CHECK(sim.host.ready()); CHECK(sim.guest.ready());
        sim.run(5000);
        CHECK(sim.turn.allocations == 0);
    }
    {
        Sim sim(false, 42, 43);   // the two sides do not share a number
        sim.direct = true;
        sim.run(9000);
        CHECK(sim.host.route() == RelayPath::Route::None);
        CHECK(sim.guest.route() == RelayPath::Route::None);
    }
    {
        Sim sim;
        sim.turn.username = "other";   // the relay refuses the host
        sim.run(10100);
        CHECK(sim.host.failed()); CHECK(sim.guest.failed());
        CHECK(sim.host.reason() == meetingFailureText(false));
        CHECK_FALSE(sim.host.ready());
        CHECK(sim.turn.allocations == 0);
    }
}

TEST_CASE("net relay path lost packets and forced relay: still one way, the relay only") {
    Sim lossy;
    lossy.dropEvery = 3;
    lossy.run(15000);
    CHECK(lossy.host.route() == RelayPath::Route::Relay);
    CHECK(lossy.guest.route() == RelayPath::Route::Relay);
    CHECK(lossy.host.ready()); CHECK(lossy.guest.ready());
    Sim forced(true);
    forced.direct = true;   // the direct way works but the test switch skips it
    forced.run(1500);
    CHECK(forced.host.route() == RelayPath::Route::Relay);
    CHECK(forced.guest.route() == RelayPath::Route::Relay);
}

namespace {
ENetSocket udpSocket(Endpoint& bound) {
    ENetAddress a{}; enet_address_set_host_ip(&a, "127.0.0.1"); a.port = 0;
    ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    REQUIRE(s != ENET_SOCKET_NULL);
    REQUIRE(enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1) == 0);
    REQUIRE(enet_socket_bind(s, &a) == 0);
    REQUIRE(enet_socket_get_address(s, &a) == 0);
    bound = Endpoint{0x7f000001u, a.port};
    return s;
}
bool receiveFrom(ENetSocket s, Endpoint& from, Bytes& bytes) {
    ENetAddress a{}; std::uint8_t buffer[2048]; ENetBuffer b; b.data = buffer; b.dataLength = sizeof buffer;
    const int n = enet_socket_receive(s, &a, &b, 1);
    if (n <= 0) return false;
    from = Endpoint{ENET_NET_TO_HOST_32(a.host), a.port};
    bytes.assign(buffer, buffer + n);
    return true;
}
void sendTo(ENetSocket s, Endpoint to, const Bytes& bytes) {
    ENetAddress a{ENET_HOST_TO_NET_32(to.ip), to.port}; ENetBuffer b; b.data = const_cast<std::uint8_t*>(bytes.data()); b.dataLength = bytes.size();
    enet_socket_send(s, &a, &b, 1);
}
// FakeTurn on two real loopback sockets: the control socket (the host's side) and the relayed one (the guest's side).
struct LoopbackTurn {
    FakeTurn protocol; ENetSocket control, relay; Endpoint client{};
    unsigned sends = 0, channels = 0, fromGuest = 0;
    LoopbackTurn() { control = udpSocket(protocol.server); relay = udpSocket(protocol.relay); }
    ~LoopbackTurn() { enet_socket_destroy(control); enet_socket_destroy(relay); }
    void pump() {
        Endpoint from; Bytes bytes;
        while (receiveFrom(control, from, bytes)) {
            client = from;
            if ((bytes[0] & 0xC0) == 0x40 || (bytes.size() >= 2 && read16(bytes.data()) == Send)) {
                (bytes[0] == 0 ? sends : channels)++;
                const auto [peer, payload] = protocol.toGuest(bytes);
                sendTo(relay, peer, payload);
            } else {
                sendTo(control, client, protocol.control(bytes));
            }
        }
        while (receiveFrom(relay, from, bytes)) {
            ++fromGuest;
            if (const auto wrapped = protocol.fromGuest(from, bytes); !wrapped.empty() && client.port) sendTo(control, client, wrapped);
        }
    }
};
template<class P, class S> bool until(P done, S step, unsigned ms = 15000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!done() && std::chrono::steady_clock::now() < deadline) { step(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    return done();
}
unsigned freeUdpPort() {
    Endpoint e; ENetSocket s = udpSocket(e); enet_socket_destroy(s);
    return e.port;
}
}

TEST_CASE("net relay a real pair on loopback through the fake relay: ENet connects, 900 steps and a large packet arrive identical, both message kinds are used") {
    REQUIRE(enet_initialize() == 0);
    LoopbackTurn turn;
    const auto hostPort = freeUdpPort(); auto guestPort = freeUdpPort();
    while (guestPort == hostPort) guestPort = freeUdpPort();
    const std::string hostText = "127.0.0.1:" + std::to_string(hostPort), guestText = "127.0.0.1:" + std::to_string(guestPort);
    Session host, guest;
    const Identity identity{{}, {}, "mc2_01", 7};
    host.openForMeeting(true, hostText, identity);
    guest.openForMeeting(false, guestText, identity);
    host.relayServer(endpointText(turn.protocol.server));
    host.meetWithRelay(42, {guestText}, true);
    guest.meetWithRelay(42, {hostText}, true);
    host.configureRelay({turn.protocol.username, turn.protocol.password}, "");
    guest.configureRelay({}, endpointText(turn.protocol.relay));
    REQUIRE(until([&] { return host.connected() && guest.connected(); }, [&] { turn.pump(); host.pump(); guest.pump(); }));
    CHECK(host.meetingReport().relaySelected); CHECK(guest.meetingReport().relaySelected);
    CHECK(host.error().empty()); CHECK(guest.error().empty());
    unsigned differences = 0;
    for (unsigned step = 0; step < 900; ++step) {
        const std::uint8_t a = static_cast<std::uint8_t>(step), b = static_cast<std::uint8_t>(step * 7 + 3);
        const std::uint8_t fromHost[] = {a, static_cast<std::uint8_t>(step >> 8)}, fromGuest[] = {b, static_cast<std::uint8_t>(step >> 8)};
        host.send(fromHost); guest.send(fromGuest);
        bool gotHost = false, gotGuest = false;
        until([&] { return gotHost && gotGuest; }, [&] {
            turn.pump();
            for (auto& packet : guest.pump()) { if (packet.size() != 2 || packet[0] != a || packet[1] != fromHost[1]) ++differences; gotGuest = true; }
            for (auto& packet : host.pump()) { if (packet.size() != 2 || packet[0] != b || packet[1] != fromGuest[1]) ++differences; gotHost = true; }
        });
        if (!gotHost || !gotGuest) ++differences;
    }
    CHECK(differences == 0);
    std::vector<std::uint8_t> big(60000);   // far over the relay's datagram size: ENet cuts it and puts it together again
    for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<std::uint8_t>(i * 31 + 5);
    host.send(big);
    bool arrived = false;
    until([&] { return arrived; }, [&] { turn.pump(); host.pump(); for (auto& packet : guest.pump()) arrived = packet == big; });
    CHECK(arrived);
    CHECK(turn.protocol.allocations == 1);
    CHECK(turn.protocol.bindings >= 1);
    CHECK(turn.sends > 0); CHECK(turn.channels > 0);   // indications before the channel, ChannelData after it
    CHECK(turn.fromGuest > 0);
    CHECK(host.error().empty()); CHECK(guest.error().empty());
}

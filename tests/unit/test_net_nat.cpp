// Trigger paths: code/net/nat.cpp, code/net/nat.h, code/net/session.cpp, 3rdparty/libplum.
#include "doctest.h"
#include "net/session.h"
#include <enet/enet.h>
#include <chrono>
#include <deque>
#include <map>
#include <set>
#include <thread>
using namespace mc2::net;

namespace {
Endpoint ep(const char* text) { auto e = parseEndpoint(text); REQUIRE(e); return *e; }
// A home router: restricted cone (an answer only from an address the inside host wrote to) or symmetric (one port per destination).
struct Router {
    std::uint32_t publicIp; bool symmetric; std::uint16_t nextPort = 40000;
    struct Map { Endpoint inside, remote; std::uint16_t outside; };
    std::vector<Map> maps; std::set<std::pair<std::uint16_t, std::pair<std::uint32_t, std::uint16_t>>> allowed;
    Endpoint out(Endpoint inside, Endpoint remote) {
        const Map* found = nullptr;
        for (const auto& m : maps) if (m.inside == inside && (!symmetric || m.remote == remote)) found = &m;
        if (!found) { maps.push_back({inside, remote, nextPort++}); found = &maps.back(); }
        allowed.insert({found->outside, {remote.ip, remote.port}});
        return {publicIp, found->outside};
    }
    std::optional<Endpoint> in(Endpoint from, std::uint16_t outside) const {
        if (!allowed.count({outside, {from.ip, from.port}})) return std::nullopt;
        for (const auto& m : maps) if (m.outside == outside) return m.inside;
        return std::nullopt;
    }
};
struct Node { Endpoint inside; Router* router; NatAgent agent; std::vector<Endpoint> received; };
struct World {
    Endpoint stun1 = ep("192.0.2.1:3478"), stun2 = ep("192.0.2.2:19302");
    struct Packet { Endpoint from, to; std::vector<std::uint8_t> bytes; };
    std::vector<Router*> routers; std::vector<Node*> nodes; std::deque<Packet> wire;
    std::uint32_t now = 1000; unsigned sentToOutsiders = 0;
    void send(Node& n, const Datagram& d) { wire.push_back({n.router->out(n.inside, d.to), d.to, d.bytes}); }
    void run(unsigned milliseconds) {
        for (const auto end = now + milliseconds; now < end; now += 10) {
            for (auto* n : nodes) for (const auto& d : n->agent.step(now)) send(*n, d);
            std::deque<Packet> arriving; arriving.swap(wire);
            for (auto& p : arriving) {
                if (p.to == stun1 || p.to == stun2) {   // a STUN server: the address it saw, XOR-mapped
                    std::vector<std::uint8_t> r{0x01, 0x01, 0x00, 0x0C, 0x21, 0x12, 0xA4, 0x42};
                    r.insert(r.end(), p.bytes.begin() + 8, p.bytes.begin() + 20);
                    const std::uint32_t ip = p.from.ip ^ 0x2112A442, port = p.from.port ^ 0x2112u;
                    for (auto b : std::initializer_list<unsigned>{0x00, 0x20, 0x00, 0x08, 0, 1, port >> 8, port & 255,
                         ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255}) r.push_back(static_cast<std::uint8_t>(b));
                    wire.push_back({p.to, p.from, r});
                    continue;
                }
                for (auto* n : nodes)
                    if (n->router->publicIp == p.to.ip)
                        if (const auto inside = n->router->in(p.from, p.to.port); inside && *inside == n->inside) {
                            n->received.push_back(p.from);
                            n->agent.onPacket(p.from, p.bytes);
                        }
            }
        }
    }
};
unsigned freePort() {
    REQUIRE(enet_initialize() == 0);
    ENetAddress a{}; enet_address_set_host_ip(&a, "127.0.0.1"); a.port = 0;
    ENetHost* probe = enet_host_create(ENET_ADDRESS_TYPE_IPV4, &a, 1, 1, 0, 0);
    REQUIRE(probe);
    const unsigned port = probe->address.port;
    enet_host_destroy(probe);
    enet_deinitialize();
    return port;
}
unsigned freePort6() {
    REQUIRE(enet_initialize() == 0);
    ENetAddress a{}; REQUIRE(enet_address_set_host_ip(&a, "::1") == 0); a.port = 0;
    ENetHost* probe = enet_host_create(ENET_ADDRESS_TYPE_IPV6, &a, 1, 1, 0, 0);
    REQUIRE(probe);
    const unsigned port = probe->address.port;
    enet_host_destroy(probe);
    enet_deinitialize();
    return port;
}
template<class P, class S> bool until(P done, S step, unsigned ms = 7500) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!done() && std::chrono::steady_clock::now() < deadline) { step(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    return done();
}
}

TEST_CASE("net nat STUN: a request and a response are RFC 5389, a stranger's or forged answer is not taken") {
    const StunTransaction id{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const auto request = stunRequest(id);
    REQUIRE(request.size() == 20);
    CHECK(request[0] == 0x00); CHECK(request[1] == 0x01); CHECK(request[4] == 0x21); CHECK(request[7] == 0x42);
    StunProbe probe(ep("192.0.2.1:3478"), ep("192.0.2.2:19302"), 0, 5);
    std::vector<Datagram> out;
    probe.step(0, out);
    REQUIRE(out.size() == 2);
    CHECK(out[0].to == ep("192.0.2.1:3478"));
    std::vector<std::uint8_t> bad = out[0].bytes; bad[0] = 0x01; bad[1] = 0x01;   // a success header but no address
    CHECK_FALSE(probe.onPacket(ep("192.0.2.1:3478"), bad));
    CHECK_FALSE(probe.onPacket(ep("203.0.113.9:3478"), bad));
    CHECK(probe.state() == StunProbe::State::Asking);
    std::vector<Datagram> again;
    probe.step(100, again); CHECK(again.empty());     // not before the retry time
    probe.step(250, again); CHECK(again.size() == 2);
    probe.step(3000, again);
    CHECK(probe.state() == StunProbe::State::Failed);
}
TEST_CASE("net nat a router that keeps one port is found, its public port is known and the two servers agree") {
    Router router{ep("203.0.113.1:1").ip, false};
    Node node{ep("192.168.1.10:23460"), &router, {}, {}};
    World world; world.nodes = {&node};
    node.agent.startStun(world.stun1, world.stun2, world.now, 9);
    world.run(1000);
    REQUIRE(node.agent.stun()->state() == StunProbe::State::Done);
    CHECK_FALSE(node.agent.stun()->symmetric());
    CHECK(node.agent.stun()->publicEndpoint() == Endpoint{router.publicIp, 40000});
}
TEST_CASE("net nat a router that picks a port per destination is reported as symmetric") {
    Router router{ep("203.0.113.1:1").ip, true};
    Node node{ep("192.168.1.10:23460"), &router, {}, {}};
    World world; world.nodes = {&node};
    node.agent.startStun(world.stun1, world.stun2, world.now, 9);
    world.run(1000);
    REQUIRE(node.agent.stun()->state() == StunProbe::State::Done);
    CHECK(node.agent.stun()->symmetric());
}
TEST_CASE("net nat no STUN answer ends with a reason and the game goes on") {
    Router router{ep("203.0.113.1:1").ip, false};
    Node node{ep("192.168.1.10:23460"), &router, {}, {}};
    World world; world.nodes = {&node};
    node.agent.startStun(ep("198.51.100.77:3478"), ep("198.51.100.78:3478"), world.now, 9);   // nobody there
    world.run(3500);
    CHECK(node.agent.stun()->state() == StunProbe::State::Failed);
    CHECK_FALSE(node.agent.stun()->reason().empty());
    CHECK_FALSE(node.agent.stun()->publicEndpoint());
}
TEST_CASE("net nat two routers that answer only after an outgoing packet: both sides reach each other inside 10 seconds") {
    Router ra{ep("203.0.113.1:1").ip, false}, rb{ep("198.51.100.2:1").ip, false};
    Node a{ep("192.168.1.10:23460"), &ra, {}, {}}, b{ep("192.168.7.20:50000"), &rb, {}, {}};
    World world; world.nodes = {&a, &b};
    a.agent.startStun(world.stun1, world.stun2, world.now, 1); b.agent.startStun(world.stun1, world.stun2, world.now, 2);
    world.run(500);
    const auto publicA = *a.agent.stun()->publicEndpoint(), publicB = *b.agent.stun()->publicEndpoint();
    // A packet from outside, before A wrote anything to that address, is dropped by the router.
    CHECK_FALSE(ra.in(publicB, publicA.port));
    a.agent.startMeeting(0x1122334455667788ull, {publicB, ep("10.0.0.5:23460")}, world.now);
    b.agent.startMeeting(0x1122334455667788ull, {publicA}, world.now);
    world.run(1000);
    REQUIRE(a.agent.meeting()->reached());
    REQUIRE(b.agent.meeting()->reached());
    CHECK(*a.agent.meeting()->reached() == publicB);
    CHECK(*b.agent.meeting()->reached() == publicA);
    CHECK(a.agent.meeting()->state() == Meeting::State::Reached);
}
TEST_CASE("net nat a symmetric router ends the meeting with the plain reason after 10 seconds") {
    Router ra{ep("203.0.113.1:1").ip, true}, rb{ep("198.51.100.2:1").ip, false};
    Node a{ep("192.168.1.10:23460"), &ra, {}, {}}, b{ep("192.168.7.20:50000"), &rb, {}, {}};
    World world; world.nodes = {&a, &b};
    a.agent.startStun(world.stun1, world.stun2, world.now, 1); b.agent.startStun(world.stun1, world.stun2, world.now, 2);
    world.run(500);
    REQUIRE(a.agent.stun()->symmetric());
    a.agent.startMeeting(77, {*b.agent.stun()->publicEndpoint()}, world.now);
    b.agent.startMeeting(77, {*a.agent.stun()->publicEndpoint()}, world.now);   // the port that only the STUN server was shown
    world.run(10100);
    CHECK(a.agent.meeting()->state() == Meeting::State::Failed);
    CHECK(a.agent.meeting()->reason() == meetingFailureText(true));
    CHECK(b.agent.meeting()->state() == Meeting::State::Failed);
    CHECK(b.agent.meeting()->reason() == meetingFailureText(false));
    CHECK_FALSE(a.agent.meeting()->reached());
}
TEST_CASE("net nat the meeting writes to the given addresses only, at most 8, every 100 ms, at most 10 s; strangers are not believed") {
    std::vector<Endpoint> partner;
    for (int i = 1; i <= 12; ++i) partner.push_back({0x0A000000u + static_cast<std::uint32_t>(i), 23460});
    Meeting meeting(5, partner, 0);
    unsigned datagrams = 0; std::set<Endpoint> targets;
    for (std::uint32_t t = 0; t <= 12000; t += 10) {
        std::vector<Datagram> out; meeting.step(t, out);
        for (const auto& d : out) { ++datagrams; targets.insert(d.to); CHECK(d.bytes.size() == Meeting::packetBytes); }
    }
    CHECK(targets.size() == 8);
    CHECK(datagrams == 8 * 100);            // one round at 0, 100 ... 9900 ms
    CHECK(targets.count(partner[8]) == 0);
    CHECK(meeting.state() == Meeting::State::Failed);
    Meeting live(5, {ep("10.0.0.1:1000")}, 0);
    std::vector<Datagram> out; live.step(0, out);
    auto packet = out.at(0).bytes;
    CHECK(live.onPacket(ep("10.0.0.2:1000"), packet, out));   // someone else: kept away from ENet, not believed, not answered
    CHECK(out.size() == 1);
    auto wrong = packet; wrong[12] ^= 1;
    CHECK(live.onPacket(ep("10.0.0.1:1000"), wrong, out));
    CHECK_FALSE(live.reached());
    const std::uint8_t enetLike[] = {0x80, 0x01, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44};
    CHECK_FALSE(live.onPacket(ep("10.0.0.1:1000"), enetLike, out));
    CHECK(live.onPacket(ep("10.0.0.1:1000"), packet, out));
    CHECK(live.reached() == ep("10.0.0.1:1000"));
    CHECK(out.size() == 2);                                    // the one answer
    live.cancel();
    CHECK(live.state() == Meeting::State::Reached);
    Meeting cancelled(5, {ep("10.0.0.1:1000")}, 0);
    cancelled.cancel(); out.clear(); cancelled.step(500, out);
    CHECK(out.empty());
    CHECK(cancelled.state() == Meeting::State::Cancelled);
}
TEST_CASE("net nat the router port: failure is normal, removal happens once, the caller never waits") {
    struct Fake : PortBackend {
        State s = State::Idle; int starts = 0, stops = 0; std::uint16_t port = 0;
        void start(std::uint16_t p) override { ++starts; port = p; s = State::Pending; }
        State state() override { return s; }
        std::uint16_t externalPort() override { return 4000; }
        void stop(std::uint32_t) override { ++stops; s = State::Idle; }
    };
    auto fake = std::make_unique<Fake>(); auto* raw = fake.get();
    {
        PortMapper mapper(std::move(fake));
        CHECK(mapper.state() == PortBackend::State::Idle);
        mapper.start(23460); mapper.start(23460);
        CHECK(raw->starts == 1);
        CHECK(mapper.externalPort() == 0);
        raw->s = PortBackend::State::Failed;   // no router, no UPnP: no error, no port
        CHECK(mapper.externalPort() == 0);
        raw->s = PortBackend::State::Open;
        CHECK(mapper.externalPort() == 4000);
    }
    CHECK(raw->stops == 1);
}
TEST_CASE("net nat a real pair on loopback meets, connects with ENet and keeps 900 steps identical; foreign packets change nothing") {
    const auto hostPort = freePort(); unsigned guestPort = freePort();
    while (guestPort == hostPort) guestPort = freePort();
    const std::string hostText = "127.0.0.1:" + std::to_string(hostPort), guestText = "127.0.0.1:" + std::to_string(guestPort);
    REQUIRE(enet_initialize() == 0);
    ENetAddress stranger{}; enet_address_set_host_ip(&stranger, "127.0.0.1"); stranger.port = 0;
    ENetSocket foreign = enet_socket_create(ENET_ADDRESS_TYPE_IPV4, ENET_SOCKET_TYPE_DATAGRAM);
    REQUIRE(enet_socket_bind(foreign, &stranger) == 0);
    Session host, guest;
    const Identity identity{{}, {}, "mc2_01", 7};
    host.openForMeeting(true, hostText, identity);
    guest.openForMeeting(false, guestText, identity);
    CHECK_FALSE(guest.connected());
    CHECK(guest.meetingReport().state == Meeting::State::Failed);   // no meeting started yet
    CHECK_FALSE(guest.meetingReport().active);
    // junk and a well-formed probe from a stranger reach the host's ENet socket
    ENetAddress target{}; enet_address_set_host_ip(&target, "127.0.0.1"); target.port = static_cast<enet_uint16>(hostPort);
    const std::uint8_t junk[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    const std::uint8_t forged[] = {'M', 'C', '2', 'M', 1, 0, 0, 0, 0, 0, 0, 0, 42};
    for (const auto* bytes : {junk, forged}) {
        ENetBuffer buffer; buffer.data = const_cast<std::uint8_t*>(bytes); buffer.dataLength = 13;
        enet_socket_send(foreign, &target, &buffer, 1);
    }
    host.meet(42, {guestText, "127.0.0.1:9", hostText});   // 9 is nobody's; the third is the host itself
    guest.meet(42, {hostText});
    REQUIRE(until([&] { return guest.meetingReport().state == Meeting::State::Reached && host.meetingReport().state == Meeting::State::Reached; }, [] {}));
    CHECK(guest.meetingReport().reached == hostText);
    REQUIRE(until([&] { return host.connected() && guest.connected(); }, [&] { host.pump(); guest.pump(); }));
    CHECK(host.error().empty()); CHECK(guest.error().empty());
    unsigned differences = 0;
    for (unsigned step = 0; step < 900; ++step) {
        const std::uint8_t a = static_cast<std::uint8_t>(step), b = static_cast<std::uint8_t>(step * 7 + 3);
        const std::uint8_t fromHost[] = {a, static_cast<std::uint8_t>(step >> 8)}, fromGuest[] = {b, static_cast<std::uint8_t>(step >> 8)};
        host.send(fromHost); guest.send(fromGuest);
        bool gotHost = false, gotGuest = false;
        until([&] { return gotHost && gotGuest; }, [&] {
            for (auto& packet : guest.pump()) { if (packet.size() != 2 || packet[0] != a || packet[1] != fromHost[1]) ++differences; gotGuest = true; }
            for (auto& packet : host.pump()) { if (packet.size() != 2 || packet[0] != b || packet[1] != fromGuest[1]) ++differences; gotHost = true; }
        });
        if (!gotHost || !gotGuest) ++differences;
    }
    CHECK(differences == 0);
    CHECK(host.error().empty()); CHECK(guest.error().empty());
    enet_socket_destroy(foreign);
}

TEST_CASE("net nat endpoints carry IPv4 and IPv6, bracket IPv6 text and canonicalize mapped IPv4") {
    const auto v4 = ep("192.0.2.1:4000");
    const auto v6Parsed = parseEndpoint("[2001:db8::1]:4000");
    REQUIRE(v6Parsed);
    const auto v6 = *v6Parsed;
    CHECK(v4.family == AddressFamily::IPv4);
    CHECK(v6.family == AddressFamily::IPv6);
    CHECK(endpointText(v4) == "192.0.2.1:4000");
    CHECK(endpointText(v6) == "[2001:db8::1]:4000");
    CHECK(parseEndpoint(endpointText(v6)) == v6);
    CHECK(*parseEndpoint("[2001:0db8:0:0:0:0:0:1]:4000") == v6);
    CHECK(*parseEndpoint("[::ffff:192.0.2.1]:4000") == v4);   // canonical mapped source
    CHECK(*parseEndpoint("[::FFFF:c000:0201]:4000") == v4);
    CHECK(ep("0.0.0.0:4000") != *parseEndpoint("[::]:4000"));
    CHECK(*parseEndpoint("[::1]:4000") != *parseEndpoint("[::2]:4000"));
    for (const auto* bad : {"2001:db8::1:4000", "[::1]", "[::1]:0", "[::1]:65536", "[2001:db8::1]:4x",
             "[192.0.2.1]:4000", "2001:db8:::1:4000", "[::1::2]:4000", "[12345::1]:4000", "192.0.2.1:0"})
        CHECK_FALSE(parseEndpoint(bad));
}
TEST_CASE("net nat the meeting works over IPv6 endpoints and tells addresses of one family apart") {
    const auto a = *parseEndpoint("[2001:db8::1]:23460");
    const auto b = *parseEndpoint("[2001:db8::2]:23460");
    const auto v4 = ep("0.0.0.0:23460");
    CHECK(a != b);
    CHECK(a != v4);
    Meeting meeting(9, {b}, 0);
    std::vector<Datagram> out;
    meeting.step(0, out);
    REQUIRE(out.size() == 1);
    CHECK(out[0].to == b);
    CHECK(out[0].to.family == AddressFamily::IPv6);
    const auto probe = out[0].bytes;
    CHECK(meeting.onPacket(a, probe, out));   // another host: kept away, not believed, not answered
    CHECK_FALSE(meeting.reached());
    CHECK(out.size() == 1);
    CHECK(meeting.onPacket(b, probe, out));
    CHECK(meeting.reached() == b);
    CHECK(out.size() == 2);
    CHECK(out[1].to == b);
    CHECK(out[1].bytes[4] == 2);   // reply
}
TEST_CASE("net nat a real IPv6 pair on loopback meets, connects and keeps 1800 steps identical without IPv4 STUN") {
    const auto hostPort = freePort6(); unsigned guestPort = freePort6();
    while (guestPort == hostPort) guestPort = freePort6();
    const std::string hostText = "[::1]:" + std::to_string(hostPort), guestText = "[::1]:" + std::to_string(guestPort);
    Session host, guest;
    const Identity identity{{}, {}, "mc2_01", 7};
    host.openForMeeting(true, hostText, identity);
    guest.openForMeeting(false, guestText, identity);
    host.natStart();
    guest.natStart();
    const auto report = host.natReport();
    CHECK(report.stunDone);
    CHECK(report.publicEndpoint.empty());
    CHECK_FALSE(report.reason.empty());   // IPv4 STUN is skipped on an IPv6-only socket; IPv6 does not wait for it
    host.meet(43, {guestText, "127.0.0.1:9"});
    guest.meet(43, {hostText});
    REQUIRE(until([&] { return guest.meetingReport().state == Meeting::State::Reached && host.meetingReport().state == Meeting::State::Reached; }, [] {}));
    CHECK(guest.meetingReport().reached == hostText);
    REQUIRE(until([&] { return host.connected() && guest.connected(); }, [&] { host.pump(); guest.pump(); }));
    CHECK(host.error().empty()); CHECK(guest.error().empty());
    unsigned differences = 0;
    for (unsigned step = 0; step < 1800; ++step) {
        const std::uint8_t a = static_cast<std::uint8_t>(step), b = static_cast<std::uint8_t>(step * 7 + 3);
        const std::uint8_t fromHost[] = {a, static_cast<std::uint8_t>(step >> 8)}, fromGuest[] = {b, static_cast<std::uint8_t>(step >> 8)};
        host.send(fromHost); guest.send(fromGuest);
        bool gotHost = false, gotGuest = false;
        until([&] { return gotHost && gotGuest; }, [&] {
            for (auto& packet : guest.pump()) { if (packet.size() != 2 || packet[0] != a || packet[1] != fromHost[1]) ++differences; gotGuest = true; }
            for (auto& packet : host.pump()) { if (packet.size() != 2 || packet[0] != b || packet[1] != fromGuest[1]) ++differences; gotHost = true; }
        });
        if (!gotHost || !gotGuest) ++differences;
    }
    CHECK(differences == 0);
    CHECK(host.error().empty()); CHECK(guest.error().empty());
}

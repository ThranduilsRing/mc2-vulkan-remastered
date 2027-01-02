// Trigger paths: code/net/, code/tactical_order_queue.*, code/mission_update.cpp.
#include "doctest.h"
#include "net/session.h"
#include "net/runtime.h"
#include "net/match_ui.h"
#include "../../mclib/vfs.h"
#include <enet/enet.h>
#include "../../mclib/file.h"
#include "Gates/gate_cold.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif
using namespace mc2;
namespace mc2::net {
void testLobbyPeerLoss();
void testLobbyPlayerNames();
void testLobbyMountFailure();
void testLobbyReadFailure();
void testLobbyMark();
void testLobbyReadBatching();
void testContentLoadFailure();
void testMissionLifecycle();
void testTerminalRow();
void testCoopSeats();
void testModFilesStayLocal();
void testUserDirectoryLifecycle();
void testResumeMarker();
void testResumeGap();
bool testResumeChannel();
bool testResumeClock();
}
TEST_CASE("NetLobby/front-end eligibility rejects campaign logistics") {
    CHECK(net::lobbyFrontEndEligible(true));
    CHECK_FALSE(net::lobbyFrontEndEligible(false));
}
TEST_CASE("NetLobby/a computer name resolves with no session open") {
    CHECK(net::Session::resolveIpv4("localhost", 23460).ends_with(":23460"));
}
TEST_CASE("NetStop/every stop has one id and one plain sentence, an unknown one the general sentence") {
    using net::Session; using net::StopReason;
    struct Row { const char* error; std::uint32_t code; StopReason reason; const char *id, *begins; bool log; };
    constexpr Row rows[] = {
        {"MP peer disconnected", Session::closeLost, StopReason::Lost, "lost", "The connection to the other player was lost.", false},
        {"MP peer disconnected", Session::closeLeft, StopReason::Left, "left", "The other player left the match.", false},
        {"MP peer disconnected", Session::closeFault, StopReason::Fault, "fault", "The match was stopped by a problem.", true},
        {"MP peer disconnected", 7, StopReason::Fault, "fault", "The match was stopped by a problem.", true},
        {"MP peer disconnected", Session::closeDesync, StopReason::Desync, "desync", "The two games no longer matched", true},
        {"MP_DESYNC tick=600", Session::closeLost, StopReason::Desync, "desync", "The two games no longer matched", true},
        {"MP terminal step or outcome mismatch", Session::closeLost, StopReason::Desync, "desync", "The two games no longer matched", true},
        {"protocol version mismatch", 0, StopReason::Version, "version", "The two games cannot use the same multiplayer rules.", false},
        {"The two players have different simulation settings. Use the same mods and start options on both PCs.", 0, StopReason::Version, "version", "The two games cannot use the same multiplayer rules.", false},
        {"MP content load errors; see [CONTENT] filenames in the log", 0, StopReason::Fault, "fault", "The match was stopped by a problem.", true},
        {"MP peer stalled (120 seconds without an agreed tick)", 0, StopReason::PeerStall, "peer_stall", "The match stopped because the other player's game made no agreed progress", false},
        {"MP loading timeout (600 seconds)", 0, StopReason::Fault, "fault", "The match was stopped by a problem.", true},
        {Session::loadStalled, Session::closeLoadStall, StopReason::LoadStall, "load_stall", Session::loadStalled, false},
        {net::unconfirmedOutcome, 0, StopReason::Unconfirmed, "unconfirmed", "The match ended, but the other player's game did not confirm", false},
        {"something new", 0, StopReason::Fault, "fault", "The match was stopped by a problem.", true},
    };
    for (const auto& row : rows) {
        CAPTURE(row.error);
        CAPTURE(row.code);
        const auto reason = net::stopReason(row.error, row.code);
        CHECK(reason == row.reason);
        CHECK(std::string(net::stopReasonId(reason)) == row.id);
        const auto text = net::stopSentence({reason, "C:/games/mp-sessions/1/session.trace", {}});
        CHECK(text.starts_with(row.begins));
        CHECK((text.find("session.trace") != text.npos) == row.log);
    }
    CHECK(net::stopSentence({StopReason::Self, "x", {}}).empty());   // the player who left needs no explanation
    CHECK(net::stopSentence({StopReason::Left, "x", {}, "Raven"}) == "Raven left the match.");
    CHECK(net::stopSentence({StopReason::Left, "x", {}, "Host"}) == "Host left the match.");
    CHECK(net::stopSentence({StopReason::Lost, "x", {}, "Raven"}) == "The connection to Raven was lost.");
}
TEST_CASE("NetStop/the options key never holds a match up") {
    // {asked, asked before, page open, match, lobby} -> {open, run the mission, notice}
    struct Row { net::OptionsRequest in; bool open, run, notice; };
    constexpr Row rows[] = {
        {{false, false, false, false, false}, false, true, false},
        {{true, false, false, false, false}, true, false, false},    // solo: as before, the opening frame runs no mission
        {{true, true, true, false, false}, true, false, false},
        {{false, true, true, false, false}, false, false, false},    // solo: an open page holds the mission
        {{true, false, false, true, false}, false, true, true},      // a match: refused, one notice, the step still runs
        {{true, true, false, true, false}, false, true, false},      // held: no second notice, the step still runs
        {{true, false, false, false, true}, false, true, false},     // the lobby: the host may start at any moment
        {{true, false, false, false, false, true}, false, true, false},   // RETRY / EXIT WITHOUT SAVING is up: Options must not take its dialog
    };
    for (const auto& row : rows) {
        const auto got = net::optionsDecision(row.in);
        CHECK(got.open == row.open); CHECK(got.runMission == row.run); CHECK(got.notice == row.notice);
    }
}
TEST_CASE("NetStop/the Leave question: one press of Esc does one thing in every state") {
    net::LeaveQuestion q;
    const auto tap = [&](bool film, bool held) { q.frame(true, film, held, true, false); q.frame(true, film, held, true, false); q.frame(true, film, held, false, false); };
    SUBCASE("normal play: the mission's key table opens it, the same key closes it without the table") {
        tap(false, false); CHECK_FALSE(q.open());                  // nobody but the key table acts here (the order menu may have claimed Esc)
        q.frame(true, false, false, true, false); q.escape(); CHECK(q.open());
        q.escape(); CHECK(q.open());                               // still the same press
        q.frame(true, false, false, false, false);
        tap(false, false); CHECK_FALSE(q.open());                  // the question holds the mission UI, so the table does not run
        CHECK_FALSE(q.takeLeave());
    }
    SUBCASE("a film: the first press skips, the second asks") {
        tap(true, false); CHECK_FALSE(q.open());
        tap(true, false); CHECK(q.open());
        tap(true, false); CHECK_FALSE(q.open());
    }
    SUBCASE("a press that skipped the film does not also ask when the film ends under it") {
        q.frame(true, true, false, true, false);
        q.frame(true, false, false, true, false); q.escape(); CHECK_FALSE(q.open());
    }
    SUBCASE("a tutorial that holds the UI") { tap(false, true); CHECK(q.open()); }
    SUBCASE("Leave by button and by Enter, once") {
        tap(false, true); q.choose(true); CHECK_FALSE(q.open()); CHECK(q.takeLeave()); CHECK_FALSE(q.takeLeave());
        q.frame(true, false, true, false, true); CHECK_FALSE(q.takeLeave());   // Enter without the question is the chat key
        tap(false, true); q.frame(true, false, true, false, true); CHECK(q.takeLeave());
    }
    SUBCASE("Stay") { tap(false, true); q.choose(false); CHECK_FALSE(q.open()); CHECK_FALSE(q.takeLeave()); }
    SUBCASE("no lobby match: nothing opens, and an open question goes with its match") {
        tap(false, true); CHECK(q.open());
        q.frame(false, false, true, true, false); CHECK_FALSE(q.open());
        q.frame(false, false, true, true, true); CHECK_FALSE(q.takeLeave());
        q.escape(); CHECK_FALSE(q.open());                         // a --host/--join match: the key table still calls
    }
}
TEST_CASE("NetRuntime/automatic user directory lifecycle") { net::testUserDirectoryLifecycle(); }
TEST_CASE("NetLobby/budgeted lobby read batching hashes identically to the fixed 8-file loop") { net::testLobbyReadBatching(); }
TEST_CASE("NetLobby/peer loss after offer restores Host-Join controls") { net::testLobbyPeerLoss(); }
TEST_CASE("NetLobby/waiting room names come from the session handshake with Host and Player 2 fallbacks") { net::testLobbyPlayerNames(); }
TEST_CASE("NetLobby/match-data mount failure ends the lobby with an error and restores the user directory") { net::testLobbyMountFailure(); }
TEST_CASE("NetLobby/a lobby folder is marked in use, and a failed mark is reported") { net::testLobbyMark(); }
TEST_CASE("NetLobby/mid-batch read failure clears lobby read state and restores the user directory") { net::testLobbyReadFailure(); }
TEST_CASE("NetRuntime/content load errors abort before LOADED or a simulation tick") { net::testContentLoadFailure(); }
TEST_CASE("NetRuntime/1784 a gap that is open stops the game before a step, Leave and the expiry work in it, and the end waits") { net::testResumeGap(); }
TEST_CASE("NetRuntime/1784 the marker of a replaced link before the first step makes the gate and starts the resume") { net::testResumeMarker(); }
TEST_CASE("NetRuntime/terminal T row once per mission after the last H row") { net::testTerminalRow(); }
TEST_CASE("NetRuntime/co-op seats: agreed from the parts, forgotten by every endMission, a gate needs them") { net::testCoopSeats(); }
TEST_CASE("NetRuntime/mod files never travel and both players are told which mod differs") { net::testModFilesStayLocal(); }
TEST_CASE("NetRuntime/lobby MP teardown SP teardown second MP has no retained mission state") { net::testMissionLifecycle(); }
namespace {
struct RawPeer {
    ENetHost* host = enet_host_create(nullptr, 1, 1, 0, 0);
    ENetPeer* peer = nullptr;
    explicit RawPeer(unsigned port, unsigned version = net::protocolVersion) {
        ENetAddress address{};
        enet_address_set_host_ip(&address, "127.0.0.1");
        address.port = static_cast<enet_uint16>(port);
        if (host) peer = enet_host_connect(host, &address, 1, version);
    }
    ~RawPeer() { if (host) enet_host_destroy(host); }
    void send(const save::Bytes& bytes) {
        auto* packet = enet_packet_create(bytes.data(), bytes.size(), ENET_PACKET_FLAG_RELIABLE);
        REQUIRE(packet);
        REQUIRE(enet_peer_send(peer, 0, packet) == 0);
        enet_host_flush(host);
    }
};
// Concurrent unit runs (merges, lanes) share this PC, so fixed ports collide: each slot (the old fixed
// number, kept only as a name) gets a port the OS reports free on a loopback bind to port 0, memoized
// per process and never handed out twice. Loopback only: an all-interfaces bind makes Windows Firewall prompt.
unsigned testPort(unsigned slot) {
    static std::map<unsigned, unsigned> ports;
    static std::set<unsigned> used;
    if (const auto found = ports.find(slot); found != ports.end()) return found->second;
    REQUIRE(enet_initialize() == 0);
    unsigned port = 0;
    for (int attempt = 0; attempt != 64 && !port; ++attempt) {
        ENetAddress local{};
        REQUIRE(enet_address_set_host_ip(&local, "127.0.0.1") == 0);
        local.port = 0;
        ENetHost* probe = enet_host_create(&local, 1, 1, 0, 0);
        if (!probe) continue;
        const unsigned candidate = probe->address.port;
        enet_host_destroy(probe);
        if (candidate && used.insert(candidate).second) port = candidate;
    }
    enet_deinitialize();
    REQUIRE_MESSAGE(port != 0, "no free loopback port for slot " << slot);
    ports.emplace(slot, port);
    return port;
}
std::string loopbackEndpoint(unsigned slot) { return "127.0.0.1:" + std::to_string(testPort(slot)); }
template<class Predicate, class Step> bool until(Predicate done, Step step, unsigned milliseconds = 7500) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (!done() && std::chrono::steady_clock::now() < deadline) {
        step();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}
}

TEST_CASE("net a peer that leaves, one that failed and one that went silent are three different ends") {
    using net::Session;
    const net::Identity identity{{}, {}, "mc2_01", 7};
    const auto end = [&](unsigned slot, auto close) {
        Session host({50, 200, 80});
        host.open(true, loopbackEndpoint(slot), identity);
        auto client = std::make_unique<Session>(Session::Timeouts{50, 200, 80});
        client->open(false, loopbackEndpoint(slot), identity);
        REQUIRE(until([&] { return host.connected() && client->connected(); }, [&] { host.pump(); client->pump(); }));
        close(client);
        REQUIRE(until([&] { return !host.error().empty(); }, [] {}));
        CHECK(host.error() == "MP peer disconnected");   // the proof tools match this text
        return net::stopReason(host.error(), host.peerCloseCode());
    };
    CHECK(end(23491, [](auto& client) { client->closeWith(Session::closeLeft); client.reset(); }) == net::StopReason::Left);
    CHECK(end(23492, [](auto& client) { client->send({}); }) == net::StopReason::Fault);
    CHECK(end(23493, [](auto& client) { client->closeWith(Session::closeDesync); client.reset(); }) == net::StopReason::Desync);
    CHECK(end(23494, [](auto& client) { client.reset(); }) == net::StopReason::Lost);
}

TEST_CASE("net a guest that cancels before Ready is told to the host, which frees the place for the next guest") {
    using net::Session;
    const net::Identity identity{{}, {}, "mc2_01", 7};
    Session host({50, 200, 80});
    host.open(true, loopbackEndpoint(23495), identity);
    {
        RawPeer guest(testPort(23495));   // connected, not Ready: Back during synchronization
        REQUIRE(guest.peer);
        bool connected = false;
        REQUIRE(until([&] { return connected; }, [&] {
            host.pump();
            ENetEvent event{};
            while (enet_host_service(guest.host, &event, 0) > 0) if (event.type == ENET_EVENT_TYPE_CONNECT) connected = true;
        }));
        enet_peer_disconnect(guest.peer, Session::closeLeft);
        enet_host_flush(guest.host);
    }
    REQUIRE(until([&] { host.pump(); return host.lastRefusal().has_value(); }, [] {}));
    CHECK(host.lastRefusal()->text.find("cancelled") != std::string::npos);
    CHECK(host.error().empty());
    Session next(Session::Timeouts{50, 200, 80});
    next.open(false, loopbackEndpoint(23495), identity);
    CHECK(until([&] { return host.connected() && next.connected(); }, [&] { host.pump(); next.pump(); }));
}

TEST_CASE("net unilateral protocol failure disconnects with reliable traffic outstanding") {
    net::Session host;
    net::Identity identity{{}, {}, "mc2_01", 7};
    host.open(true, loopbackEndpoint(23471), identity);
    RawPeer remote(testPort(23471));
    REQUIRE(remote.peer);
    bool disconnected = false, sent = false;
    REQUIRE(until([&] { return disconnected; }, [&] {
        ENetEvent event{};
        while (enet_host_service(remote.host, &event, 0) > 0) {
            if (event.type == ENET_EVENT_TYPE_CONNECT && !sent) {
                // The host's reliable hello is outstanding when this malformed hello arrives.
                remote.send({0});
                remote.send(save::Bytes(4096, 1));
                sent = true;
            }
            if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) disconnected = true;
        }
    }, 3000));
    CHECK(sent);
    CHECK_FALSE(host.error().empty());
    CHECK(until([&] { return host.transportClosed(); }, [] {}));
}

TEST_CASE("net listener survives incompatible joins and closes a normal session cleanly") {
    net::Session host;
    const net::Identity identity{{}, {}, "mc2_01", 7};
    host.open(true, loopbackEndpoint(23477), identity);  // loopback: an all-interfaces bind makes Windows Firewall prompt
    {
        RawPeer incompatible(testPort(23477), net::protocolVersion - 1);
        bool disconnected = false;
        REQUIRE(until([&] { return disconnected; }, [&] {
            ENetEvent event{};
            while (enet_host_service(incompatible.host, &event, 0) > 0) {
                if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
                if (event.type == ENET_EVENT_TYPE_DISCONNECT) disconnected = true;
            }
        }));
        CHECK(host.error().empty());
    }
    {
        auto different = identity; ++different.seed;
        net::Session incompatible;
        incompatible.open(false, loopbackEndpoint(23477), different);
        REQUIRE(until([&] { return !incompatible.error().empty(); }, [] {}));
        CHECK(incompatible.error() == "The two players need the same mission seed.");
        CHECK(host.error().empty());
    }
    {
        net::Session client;
        client.open(false, loopbackEndpoint(23477), identity);
        REQUIRE(until([&] { return host.connected() && client.connected(); }, [&] { host.pump(); client.pump(); }));
        CHECK(host.error().empty()); CHECK(client.error().empty());
    }
    REQUIRE(until([&] { return !host.error().empty(); }, [] {}));
    CHECK(host.error() == "MP peer disconnected");
}

namespace {
// A host that is only ENet: it closes every visitor at the door with one number.
struct RawHost {
    ENetHost* host = nullptr;
    explicit RawHost(unsigned slot) {
        const unsigned port = testPort(slot);
        REQUIRE(enet_initialize() == 0);
        ENetAddress address{};
        enet_address_set_host_ip(&address, "127.0.0.1");
        address.port = static_cast<enet_uint16>(port);
        host = enet_host_create(&address, 1, 2, 0, 0);
    }
    ~RawHost() { if (host) enet_host_destroy(host); enet_deinitialize(); }
    void refuseWith(unsigned code) {
        ENetEvent event{};
        while (enet_host_service(host, &event, 0) > 0) {
            if (event.type == ENET_EVENT_TYPE_CONNECT) enet_peer_disconnect(event.peer, code);
            if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
        }
    }
};
void visitUntilClosed(unsigned slot, unsigned version, unsigned& closedWith) {
    RawPeer visitor(testPort(slot), version);
    REQUIRE(visitor.peer);
    bool closed = false;
    REQUIRE(until([&] { return closed; }, [&] {
        ENetEvent event{};
        while (enet_host_service(visitor.host, &event, 0) > 0) {
            if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) { closed = true; closedWith = event.data; }
        }
        enet_host_flush(visitor.host);
    }));
}
// Passes datagrams between one guest and the host, and loses the host's first datagram that closes the connection.
struct CloseLosingRelay {
    ENetSocket socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    ENetAddress upstream{}, guest{};
    unsigned lost = 0;
    CloseLosingRelay(unsigned hostSlot, unsigned relaySlot) {
        ENetAddress local{};
        enet_address_set_host_ip(&local, "127.0.0.1"); local.port = static_cast<enet_uint16>(testPort(relaySlot));
        enet_address_set_host_ip(&upstream, "127.0.0.1"); upstream.port = static_cast<enet_uint16>(testPort(hostSlot));
        REQUIRE(socket != ENET_SOCKET_NULL);
        REQUIRE(enet_socket_bind(socket, &local) == 0);
        enet_socket_set_option(socket, ENET_SOCKOPT_NONBLOCK, 1);
    }
    ~CloseLosingRelay() { enet_socket_destroy(socket); }
    void step() {
        std::array<std::uint8_t, 4096> bytes{};
        for (unsigned count = 0; count != 64; ++count) {
            ENetBuffer buffer{};
            buffer.data = bytes.data(); buffer.dataLength = bytes.size();
            ENetAddress from{};
            const int size = enet_socket_receive(socket, &from, &buffer, 1);
            if (size <= 0) return;
            buffer.dataLength = static_cast<std::size_t>(size);
            const bool fromHost = from.port == upstream.port;
            if (!fromHost) guest = from;
            const std::size_t command = bytes[0] & 0x80 ? 4 : 2;   // the header carries a sent time when this bit is set
            if (fromHost && !lost && static_cast<std::size_t>(size) > command &&
                (bytes[command] & ENET_PROTOCOL_COMMAND_MASK) == ENET_PROTOCOL_COMMAND_DISCONNECT) { ++lost; continue; }
            enet_socket_send(socket, fromHost ? &guest : &upstream, &buffer, 1);
        }
    }
};
constexpr std::string_view olderHost = "The two players have different versions of the game: the other player's is 0.2.5 or older and must be updated.";
}

TEST_CASE("net 963 a guest that a host refuses for its version names both numbers; close codes do not") {
    REQUIRE(net::protocolVersion == 20);
    struct Row { unsigned code; std::string_view text; bool refusal; };
    for (const Row row : {Row{14, olderHost, true}, Row{0, "MP peer disconnected", false}, Row{1, "MP peer disconnected", false},
             Row{7, "MP peer disconnected", false}, Row{net::protocolVersion, "MP peer disconnected", false}}) {
        CAPTURE(row.code);
        RawHost host(23481);
        REQUIRE(host.host);
        net::Session guest;
        guest.open(false, loopbackEndpoint(23481), {{}, {}, "mc2_01", 7});
        REQUIRE(until([&] { return !guest.error().empty(); }, [&] { host.refuseWith(row.code); }));
        CHECK(guest.error() == row.text);
        CHECK(guest.lastRefusal().has_value() == row.refusal);
    }
}

TEST_CASE("net 963 a host that fails after both players joined shows no version text") {
    net::Session host, guest;
    const net::Identity identity{{}, {}, "mc2_01", 7};
    host.open(true, loopbackEndpoint(23482), identity);
    guest.open(false, loopbackEndpoint(23482), identity);
    REQUIRE(until([&] { return host.connected() && guest.connected(); }, [&] { host.pump(); guest.pump(); }));
    host.send({});   // a local fault: the host closes with code 1
    REQUIRE(until([&] { return !guest.error().empty(); }, [] {}));
    CHECK(guest.error() == "MP peer disconnected");
    CHECK_FALSE(guest.lastRefusal());
    CHECK_FALSE(host.lastRefusal());
}

TEST_CASE("net 963 the host says which visitor it refused, keeps listening and forgets it when a player is accepted") {
    net::Session host;
    net::Identity identity{{}, {}, "mc2_01", 7};
    host.open(true, loopbackEndpoint(23483), identity);
    CHECK_FALSE(host.lastRefusal());
    unsigned closedWith = 0;
    visitUntilClosed(23483, 14, closedWith);
    CHECK(closedWith == net::protocolVersion);
    REQUIRE(host.lastRefusal());
    CHECK(host.lastRefusal()->text == "A player tried to join. " + std::string(olderHost));
    CHECK(host.lastRefusal()->count == 1);
    visitUntilClosed(23483, 14, closedWith);
    REQUIRE(until([&] { return host.lastRefusal()->count == 2; }, [] {}));   // the same visitor again is a second refusal
    auto otherBuild = identity; otherBuild.executable[0] ^= 1;
    auto otherSeed = identity; ++otherSeed.seed;
    auto otherFiles = identity; otherFiles.content[0] ^= 1;
    auto solo = identity; solo.capabilities.maxPlayers = 1;
    auto otherRules = identity; otherRules.capabilities.minRules = otherRules.capabilities.maxRules = net::simulationRules + 1;
    auto otherSystem = identity; otherSystem.capabilities.target = net::simulationTarget + 1;
    const std::string joined = "A player tried to join. ";
    const std::string settings = "The two players have different simulation settings. Use the same mods and start options on both PCs.";
    const std::string files = "The two players have different game files, so install the same mods and imported games on both PCs.";
    const std::string players = "The two players need support for a two-player match.";
    const std::string seed = "The two players need the same mission seed.";
    const std::string systems = "The two players use different systems (Windows, Linux or Mac), which cannot play together yet.";
    const auto rules = [](std::uint32_t own, std::uint32_t other) {
        return "The two players have game versions with different simulation rules (this PC: " + std::to_string(own) + ", other PC: " +
            std::to_string(other) + "). Install the newest version on both PCs.";
    };
    const auto newer = net::simulationRules + 1;
    struct Row { net::Identity identity; std::string host, guest, raw; };
    unsigned count = 2;
    for (const auto& row : {
             Row{otherBuild, joined + settings, settings, settings},
             Row{otherFiles, files, files, "content SHA-256 mismatch"},
             Row{solo, joined + players, players, players},
             Row{otherRules, joined + rules(net::simulationRules, newer), rules(newer, net::simulationRules), rules(newer, net::simulationRules)},
             Row{otherSystem, joined + systems, systems, systems},
             Row{otherSeed, joined + seed, seed, seed}}) {
        CAPTURE(row.raw);
        net::Session guest;
        guest.open(false, loopbackEndpoint(23483), row.identity);
        REQUIRE(until([&] { return !guest.error().empty(); }, [] {}));
        CHECK(guest.error() == row.raw);
        REQUIRE(guest.lastRefusal());
        CHECK(guest.lastRefusal()->text == row.guest);
        // Which side hears the other first is a race: the host may only learn that the visitor's game ended the connection.
        REQUIRE(until([&] { return host.lastRefusal() && host.lastRefusal()->count > count; }, [] {}));
        count = host.lastRefusal()->count;
        const auto text = host.lastRefusal()->text;
        CHECK((text == row.host || text == "A player tried to join, but their game ended the connection. The message on their PC says why."));
        CHECK(host.error().empty());
    }
    net::Session player;
    player.open(false, loopbackEndpoint(23483), identity);
    REQUIRE(until([&] { return host.connected() && player.connected(); }, [&] { host.pump(); player.pump(); }));
    CHECK_FALSE(host.lastRefusal());
    CHECK(host.error().empty()); CHECK(player.error().empty());
}

TEST_CASE("net host terrain, sight and script profile survive the hello with or without data transfer") {
    net::Identity host{{}, {}, "mc2_01", 7}, guest = host, seen;
    host.cpuPhongRetire = host.realLos = host.aoeStyle = false;
    host.cameraView = 0; host.cameraFov = 45;
    auto invalid = host; invalid.cameraFov = 91;
    CHECK_FALSE(net::checkHello(net::hello(invalid), guest).empty());
    for (bool sync : {true, false}) {
        host.syncData = guest.syncData = sync;
        host.capabilities.transfers = guest.capabilities.transfers = sync ? net::Capabilities::manifest : net::Capabilities::installed;
        host.capabilities.rosters = guest.capabilities.rosters = net::Capabilities::authored;
        CHECK(net::checkHello(net::hello(host), guest, &seen).empty());
        CHECK(seen == host);
        CHECK(net::checkHello(net::hello(guest), host, &seen).empty());
        CHECK(seen == guest);
    }
}

TEST_CASE("net mismatched destruction effect availability stops even a data-sync hello") {
    net::Identity host{{}, {}, "mc2_01", 7}, guest = host;
    guest.destructionEffects[0] ^= 1;
    for (bool sync : {false, true}) {
        host.syncData = guest.syncData = sync;
        CHECK(net::checkHello(net::hello(host), guest).find("vehicle destruction effects") != std::string::npos);
        CHECK_FALSE(net::checkHello(net::hello(guest), host).empty());
    }
}

TEST_CASE("net 963 the refusal reaches the guest although its first datagram is lost") {
    net::Session host;
    const net::Identity identity{{}, {}, "mc2_01", 7};
    host.open(true, loopbackEndpoint(23484), identity);
    CloseLosingRelay relay(23484, 23485);
    net::Session guest;
    guest.useProtocol(14);
    guest.open(false, loopbackEndpoint(23485), identity);
    REQUIRE(until([&] { return !guest.error().empty(); }, [&] { relay.step(); }, 5000));
    CHECK(relay.lost == 1);
    CHECK(guest.error() == net::versionsDiffer(14, net::protocolVersion));
    REQUIRE(host.lastRefusal());
    CHECK(host.lastRefusal()->text == "A player tried to join. " + std::string(olderHost));
    CHECK(host.error().empty());
}

TEST_CASE("net 1275 a silent visitor loses the place, the next real visitor joins") {
    net::Session host({15000, 30000, 3000, 300});
    const net::Identity identity{{}, {}, "mc2_01", 7};
    host.open(true, loopbackEndpoint(23495), identity);
    RawPeer silent(testPort(23495));
    REQUIRE(silent.peer);
    bool dropped = false;
    REQUIRE(until([&] { return dropped; }, [&] {
        ENetEvent event{};
        while (enet_host_service(silent.host, &event, 0) > 0) {
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) dropped = true;
            if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);   // never answers
        }
    }, 3000));
    net::Session guest;
    guest.open(false, loopbackEndpoint(23495), identity);
    CHECK(until([&] { return host.connected() && guest.connected(); }, [&] { host.pump(); guest.pump(); }));
    CHECK(host.error().empty());
}

TEST_CASE("net 1321 a visitor that leaves after the file transfer does not close the host lobby, the next one gets the files") {
    net::Identity a{net::simCodeHash(), {}, "mc2_01", 12345};
    a.syncData = true;
    const net::SimFiles source{{"data/objects/compbas.csv", save::Bytes(64 * 1024, 42)}};
    a.content = net::simDataHash(source);
    net::Session host({15000, 30000, 3000, 10000});
    host.open(true, loopbackEndpoint(23497), a, source);
    CHECK_FALSE(host.tryMountMatchData());   // no visitor yet: nothing to mount, and no throw
    {
        net::Session quitter({15000, 30000, 80});
        quitter.open(false, loopbackEndpoint(23497), a, {{"data/objects/compbas.csv", {9}}});
        REQUIRE(until([&] { return host.dataReady() && quitter.dataReady(); }, [&] { host.pump(); quitter.pump(); }, 10000));
        CHECK(quitter.matchFiles() == source);
        CHECK(host.tryMountMatchData());   // as the game does at once: it moves the files out of the transfer
    }
    until([&] { return false; }, [&] { host.pump(); }, 200);
    CHECK_FALSE(host.tryMountMatchData());   // the visitor left: not ready again, decided under the mount's own lock
    vfs::clearMatchData();
    CHECK(host.error().empty());
    net::Session guest;
    guest.open(false, loopbackEndpoint(23497), a, {{"data/objects/compbas.csv", {9}}});
    REQUIRE(until([&] { return guest.dataReady(); }, [&] { host.pump(); guest.pump(); }, 10000));
    CHECK(guest.matchFiles() == source);
    CHECK(host.error().empty());
}

TEST_CASE("net 1321 a visitor that breaks off at hello or in the setup does not close the host lobby") {
    const net::Identity identity{{}, {}, "mc2_01", 7};
    net::Session host({15000, 30000, 3000, 10000});
    host.open(true, loopbackEndpoint(23496), identity);
    for (const unsigned waitMs : {0u, 15u, 60u}) {
        {
            net::Session quitter({15000, 30000, 80});
            quitter.open(false, loopbackEndpoint(23496), identity);
            until([&] { return false; }, [&] { host.pump(); quitter.pump(); }, waitMs);
        }
        until([&] { return false; }, [&] { host.pump(); }, 200);
        CHECK(host.error().empty());
    }
    net::Session guest;
    guest.open(false, loopbackEndpoint(23496), identity);
    const bool joined = until([&] { return host.connected() && guest.connected(); }, [&] { host.pump(); guest.pump(); }, 20000);   // the event, with room for a slow shared runner
    INFO("host connected=" << host.connected() << " error='" << host.error() << "'; guest connected=" << guest.connected() << " error='" << guest.error() << "'");
    CHECK(joined);
    CHECK(host.error().empty());
}

TEST_CASE("net disconnect deadline resets a peer that never services teardown") {
    net::Session host({50, 200, 80});
    host.open(true, loopbackEndpoint(23472), {{}, {}, "mc2_01", 7});
    RawPeer remote(testPort(23472));
    REQUIRE(remote.peer);
    bool receivedHello = false;
    REQUIRE(until([&] { return receivedHello; }, [&] {
        ENetEvent event{};
        while (enet_host_service(remote.host, &event, 0) > 0) {
            if (event.type == ENET_EVENT_TYPE_RECEIVE) {
                receivedHello = true;
                enet_packet_destroy(event.packet);
            }
        }
    }));
    host.send({}); // A unilateral local protocol error; remote stops servicing entirely.
    CHECK(host.error() == "MP session is not connected");
    CHECK_FALSE(host.transportClosed());
    CHECK(until([&] { return host.transportClosed(); }, [] {}, 500));
}

TEST_CASE("net transport silence expires independently of live slow mission progress") {
    SUBCASE("silent peer") {
        net::Session host({50, 200, 80});
        host.open(true, loopbackEndpoint(23473), {{}, {}, "mc2_01", 7});
        RawPeer remote(testPort(23473));
        REQUIRE(remote.peer);
        bool connected = false;
        REQUIRE(until([&] { return connected; }, [&] {
            ENetEvent event{};
            while (enet_host_service(remote.host, &event, 0) > 0) {
                if (event.type == ENET_EVENT_TYPE_CONNECT) connected = true;
                if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
            }
        }));
        REQUIRE(until([&] { return !host.transportClosed(); }, [] {}));
        REQUIRE(until([&] { return host.transportClosed(); }, [] {}, 1000));
        CHECK(host.error().empty()); // An unfinished join leaves the listener available.
    }
    SUBCASE("live workers with stalled mission threads") {
        net::Session host({50, 200, 80}), client({50, 200, 80});
        host.open(true, loopbackEndpoint(23474), {{}, {}, "mc2_01", 7});
        client.open(false, loopbackEndpoint(23474), {{}, {}, "mc2_01", 7});
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(600);
        // No mission progress or pump calls: the workers must still exchange pings.
        REQUIRE(until([&] { return std::chrono::steady_clock::now() >= end; }, [] {}, 1000));
        CHECK(host.error().empty()); CHECK(client.error().empty());
        CHECK(net::progressTimeout(true, 119999) == nullptr);
        CHECK(net::progressTimeout(true, 120000) != nullptr);
    }
}
namespace {
struct LossScript { unsigned dropLeft = 0, dropped = 0; std::vector<std::uint32_t> at; };
LossScript lossScript;
int dropFirstDatagrams(ENetHost* host, ENetEvent*) {
    if (!lossScript.dropLeft || host->receivedDataLength < 40) return 0;
    --lossScript.dropLeft; ++lossScript.dropped;
    lossScript.at.push_back(enet_time_get());
    return 1;
}
}

TEST_CASE("net 1777 the same reliable packet lost five times in a row is sent again within 500 ms each time") {
    REQUIRE(enet_initialize() == 0);
    ENetAddress address{};
    enet_address_set_host_ip(&address, "127.0.0.1");
    address.port = static_cast<enet_uint16>(testPort(23479));
    ENetHost* receiver = enet_host_create(&address, 1, 1, 0, 0);
    ENetHost* sender = enet_host_create(nullptr, 1, 1, 0, 0);
    REQUIRE((receiver && sender));
    ENetPeer* link = enet_host_connect(sender, &address, 1, 0);
    REQUIRE(link);
    bool connected = false, disconnected = false, received = false;
    const auto service = [&] {
        ENetEvent event{};
        while (enet_host_service(sender, &event, 0) > 0)
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) disconnected = true;
        while (enet_host_service(receiver, &event, 0) > 0) {
            if (event.type == ENET_EVENT_TYPE_CONNECT) connected = true;
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) disconnected = true;
            if (event.type == ENET_EVENT_TYPE_RECEIVE) { received = true; enet_packet_destroy(event.packet); }
        }
    };
    REQUIRE(until([&] { return connected; }, service));
    // Loopback rtt is about 0: pin 200 ms (after the handshake acks settle) and stop pings, so the wait is a real one.
    const auto settleEnd = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
    until([&] { return std::chrono::steady_clock::now() >= settleEnd; }, service);
    enet_peer_ping_interval(link, 60000);
    link->roundTripTime = 200; link->roundTripTimeVariance = 0;
    lossScript = {5, 0, {}};
    receiver->intercept = dropFirstDatagrams;
    const std::uint32_t sentAt = enet_time_get();
    const save::Bytes payload(64, 7);
    REQUIRE(enet_peer_send(link, 0, enet_packet_create(payload.data(), payload.size(), ENET_PACKET_FLAG_RELIABLE)) == 0);
    enet_host_flush(sender);
    CHECK(until([&] { return received; }, service, 15000));
    std::uint32_t longest = 0, last = sentAt;
    for (const auto t : lossScript.at) { longest = std::max(longest, t - last); last = t; }
    MESSAGE("1777 lost sends: " << lossScript.dropped << ", longest gap " << longest << " ms");
    CHECK(lossScript.dropped == 5);
    CHECK_FALSE(disconnected);
    CHECK(longest <= 550);   // the 500 ms cap plus one service tick
    CHECK(longest >= 300);   // the 2 x rtt bound (400 ms) is what holds the waits, not a lucky small value
    enet_host_destroy(sender); enet_host_destroy(receiver);
    enet_deinitialize();
}
namespace {
std::uint32_t blackoutUntil = 0;
int dropEverythingUntil(ENetHost*, ENetEvent*) { return static_cast<std::int32_t>(enet_time_get() - blackoutUntil) < 0 ? 1 : 0; }
}

TEST_CASE("net 1777 a silent line is not given up earlier than before the resend cap") {
    REQUIRE(enet_initialize() == 0);
    ENetAddress address{};
    enet_address_set_host_ip(&address, "127.0.0.1");
    address.port = static_cast<enet_uint16>(testPort(23478));
    ENetHost* receiver = enet_host_create(&address, 1, 1, 0, 0);
    ENetHost* sender = enet_host_create(nullptr, 1, 1, 0, 0);
    REQUIRE((receiver && sender));
    ENetPeer* link = enet_host_connect(sender, &address, 1, 0);
    REQUIRE(link);
    bool connected = false, disconnected = false, received = false;
    const auto service = [&] {
        ENetEvent event{};
        while (enet_host_service(sender, &event, 0) > 0)
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) disconnected = true;
        while (enet_host_service(receiver, &event, 0) > 0) {
            if (event.type == ENET_EVENT_TYPE_CONNECT) connected = true;
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) disconnected = true;
            if (event.type == ENET_EVENT_TYPE_RECEIVE) { received = true; enet_packet_destroy(event.packet); }
        }
    };
    REQUIRE(until([&] { return connected; }, service));
    const auto settleEnd = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
    until([&] { return std::chrono::steady_clock::now() >= settleEnd; }, service);
    enet_peer_ping_interval(link, 60000);
    // Tries 8, silence 4 s at least; first wait 200 ms: uncapped it ends at 6.2 s, capped waits alone at about 4 s.
    enet_peer_timeout(link, 8, 4000, 30000);
    link->roundTripTime = 100; link->roundTripTimeVariance = 25;
    blackoutUntil = enet_time_get() + 5000;
    receiver->intercept = dropEverythingUntil;
    const save::Bytes payload(64, 7);
    REQUIRE(enet_peer_send(link, 0, enet_packet_create(payload.data(), payload.size(), ENET_PACKET_FLAG_RELIABLE)) == 0);
    enet_host_flush(sender);
    CHECK(until([&] { return received; }, service, 15000));
    enet_host_destroy(sender); enet_host_destroy(receiver);
    enet_deinitialize();
}

auto settled(net::LinkSetup& host, net::LinkSetup& client, std::uint32_t now) {
    CHECK_FALSE(host.begin(now)); CHECK_FALSE(client.begin(now));
    for (unsigned i = 1; i <= 30; ++i) {
        auto h = host.frame(now + i), c = client.frame(now + i);
        if (h) client.receive(*h, now + i);
        if (c) host.receive(*c, now + i);
    }
    client.frame(now + 31);
    return host.frame(now + 31);
}

TEST_CASE("net session handshake accepts only identical protocol/settings/content/mission/seed") {
    net::Identity id;
    id.mission = "mc2_01";
    id.seed = 12345;
    id.executable.fill(0x12); id.content.fill(0x34);
    const auto packet = net::hello(id);
    CHECK(net::checkHello(packet, id).empty());
    auto remote = id;
    remote.executable[0] ^= 1;
    CHECK(net::checkHello(net::hello(remote), id).find("different simulation settings") != std::string::npos);
    remote = id; remote.content[0] ^= 1;
    CHECK(net::checkHello(net::hello(remote), id) == "content SHA-256 mismatch");
    remote = id; remote.mission = "mc2_10";
    CHECK(net::checkHello(net::hello(remote), id) == "The two players chose different missions.");
    remote = id; ++remote.seed;
    CHECK(net::checkHello(net::hello(remote), id) == "The two players need the same mission seed.");
    remote = id; remote.roster = 8;   // host --mp-roster 8, client without it (Astra HIGH 12-19 #126)
    CHECK(net::checkHello(net::hello(remote), id) == "The two players need the same starting unit count, up to 16.");
    CHECK(net::checkHello(net::hello(id), remote) == "The two players need the same starting unit count, up to 16.");
    auto wrong = packet; wrong[4] = net::protocolVersion + 1;
    CHECK(net::checkHello(wrong, id) == net::versionsDiffer(net::protocolVersion, net::protocolVersion + 1));
    wrong.resize(8); wrong[4] = 14; // older layout: the header alone explains the refusal
    CHECK(net::checkHello(wrong, id) == olderHost);
    CHECK(packet[0] == 'M'); CHECK(packet[1] == '2');
    CHECK(packet[packet.size() - 72] == 0x39); // seed precedes sync capability, match rules, effect digest, components, name, packs and file size
}

TEST_CASE("net 1783 the hello carries a cleaned display name; strangers' names are cleaned or refused on receipt") {
    net::Identity id; id.mission = "mc2_01";
    id.playerName = "  Hawk\x01\xE2\x80\xAE\xC0\xAF  ";
    net::Identity seen;
    REQUIRE(net::checkHello(net::hello(id), id, &seen).empty());
    CHECK(seen.playerName == "Hawk");
    id.playerName = std::string(40, 'x');
    REQUIRE(net::checkHello(net::hello(id), id, &seen).empty());
    CHECK(seen.playerName == std::string(24, 'x'));
    // Names come from strangers: raw bytes of the name field (the last sequence of the packet) are checked on receipt.
    // The two sides need not share a name: it is display text only, never part of the handshake match.
    net::Identity hawk; hawk.mission = "mc2_01"; hawk.playerName = "Hawk";
    net::Identity raven = hawk; raven.playerName = "Raven";
    REQUIRE(net::checkHello(net::hello(raven), hawk, &seen).empty());
    CHECK(seen.playerName == "Raven");
    const net::Identity base{{}, {}, "mc2_01", 0};
    const auto packet = net::hello(base);
    REQUIRE(packet.size() >= 4);
    const auto withRawName = [&](std::string_view raw) {
        auto p = packet;
        p.resize(p.size() - 12);   // the name, then the empty pack list and the file size
        const auto count = static_cast<std::uint32_t>(raw.size());
        for (int i = 0; i < 4; ++i) p.push_back(static_cast<std::uint8_t>(count >> (i * 8)));
        p.insert(p.end(), raw.begin(), raw.end());
        p.insert(p.end(), 8, 0);
        return p;
    };
    CHECK(net::checkHello(withRawName("  A\x01" "B\xFF" "C  "), base, &seen).empty());
    CHECK(seen.playerName == "ABC");
    CHECK(net::checkHello(withRawName(std::string(96, 'z')), base, &seen).empty());
    CHECK(seen.playerName == std::string(24, 'z'));
    CHECK_FALSE(net::checkHello(withRawName(std::string(200, 'z')), base, &seen).empty());
    // Both roles: empty or bad falls back to Host / Player 2; never a name of the player's own system.
    CHECK(net::playerDisplayName("", true) == "Host");
    CHECK(net::playerDisplayName("", false) == "Player 2");
    CHECK(net::playerDisplayName(" \x01\xFF\x7F ", false) == "Player 2");
    CHECK(net::playerDisplayName(" Raven ", false) == "Raven");
    CHECK(net::playerDisplayName(std::string(40, 'y'), true) == std::string(24, 'y'));
}

TEST_CASE("net session carries the pack list and the file size, cleaned, and names the pack that differs") {
    net::Identity id; id.mission = "mc2_01";
    id.packs = "mco-compat=2.0;bad name=1;mw4_campaign=1.1;"; id.dataKb = 34000;
    net::Identity seen;
    CHECK(net::checkHello(net::hello(id), id, &seen).empty());
    CHECK(seen.packs == "mco-compat=2.0;mw4_campaign=1.1;");   // the spoiled entry is dropped on receipt
    CHECK(seen.dataKb == 34000);
    CHECK(net::cleanPacks(std::string(500, 'a') + ";x=1;") == "x=1;");
    CHECK(net::packsDifference("a=1;b=1;", "b=1;a=1;").empty());
    const auto text = net::packsDifference("a=1;b=1;c=1;", "b=2;c=1;d=1;");
    CHECK(text.find("You do not have: d.") != text.npos);
    CHECK(text.find("The other player does not have: a.") != text.npos);
    CHECK(text.find("different version on each PC: b.") != text.npos);
}
TEST_CASE("net hello selects the same required operations on both sides and ignores optional extensions") {
    using C = net::Capabilities;
    net::Identity a{net::simCodeHash(), {}, "lobby", 0}, seen;
    a.syncData = true;
    auto b = a;
    b.capabilities = {1, net::simulationRules + 1, 8, C::installed | C::manifest | 4, C::authored | 8};
    for (const auto& peer : {a, b}) {
        REQUIRE(net::checkHello(net::hello(peer), peer == a ? b : a, &seen).empty());
        CHECK((seen.capabilities == C{net::simulationRules, net::simulationRules, 2, C::installed | C::manifest, C::authored}));
    }
    a.mission = b.mission = "mc2_01";
    a.roster = b.roster = 8;
    b.capabilities.rosters = C::topUp;
    b.capabilities.transfers = C::manifest;
    REQUIRE(net::checkHello(net::hello(b), a, &seen).empty());
    CHECK(seen.capabilities.rosters == C::topUp);
    CHECK(seen.capabilities.transfers == C::manifest);
}

TEST_CASE("net missing capabilities refuse in either direction before acceptance") {
    using C = net::Capabilities;
    net::Identity a{{}, {}, "lobby", 0}, seen;
    a.syncData = true;
    auto refuses = [&](C caps, std::string_view why) {
        auto b = a; b.capabilities = caps;
        CHECK(net::checkHello(net::hello(b), a, &seen).find(why) != std::string::npos);
        CHECK(net::checkHello(net::hello(a), b, &seen).find(why) != std::string::npos);
        CHECK(seen.mission.empty());
    };
    refuses({.minRules = 0}, "rules");
    refuses({.minRules = net::simulationRules + 1}, "rules");
    refuses({.minRules = net::simulationRules + 1, .maxRules = net::simulationRules + 2}, "rules");
    refuses({.maxPlayers = 0}, "two-player");
    refuses({.transfers = C::installed}, "transferring");
    refuses({.transfers = C::manifest}, "checking installed");
    refuses({.rosters = C::topUp}, "original");
    a.roster = 8;
    refuses({.rosters = C::authored}, "extra");
    a.mission = "mc2_01"; a.syncData = false;
    refuses({.transfers = C::manifest}, "checking installed");
    a.roster = 17;
    refuses({}, "up to 16");
}

TEST_CASE("net C01 the settings value of untouched switches is pinned; the list key follows rules and settings; old games are named") {
    // SHA-256 of nothing: a later version that lists more switches must still send this, or it can no longer meet this one.
    CHECK(net::digestText(net::simSettingsDigest({})) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(net::simSettingsDigest({"B=1", "A=0"}) == net::simSettingsDigest({"A=0", "B=1"}));
    CHECK(net::simSettingsDigest({"A=0"}) != net::simSettingsDigest({}));
    const auto settings = net::simSettingsDigest({});
    CHECK(net::simListKey(1, settings).size() == 16);
    CHECK(net::simListKey(1, settings) != net::simListKey(2, settings));
    CHECK(net::simListKey(1, settings) != net::simListKey(1, net::simSettingsDigest({"A=0"})));
    CHECK(net::versionsDiffer(19, 18) == olderHost);
    CHECK(net::versionsDiffer(18, 19).find("this PC: 18, other PC: 19") != std::string::npos);
    CHECK(net::versionsDiffer(19, 20).find("newest version") != std::string::npos);
    CHECK(net::versionsDiffer(19, 3).find("0.2.5") == std::string::npos);   // a close code is not a version
}

TEST_CASE("net session rejects changed heat profile content without data sync") {
    CHECK(net::protocolVersion == 20);
    net::Identity local, remote;
    local.mission = "mc2_01";
    const save::Bytes heatFit{1, 20, 60, 0};
    auto modifiedHeatFit = heatFit; modifiedHeatFit[1] = 21;
    local.content = save::sha256(heatFit);
    remote = local;
    remote.content = save::sha256(modifiedHeatFit);
    CHECK(remote.content != local.content);
    CHECK(net::checkHello(net::hello(remote), local) == "content SHA-256 mismatch");
}
TEST_CASE("net session handshake rejects truncation, excessive lengths and trailing bytes") {
    const net::Identity id{{}, {}, "mc2_01", 0};
    auto packet = net::hello(id);
    for (std::size_t n = 0; n < packet.size(); ++n)
        CHECK_FALSE(net::checkHello(std::span(packet).first(n), id).empty());
    packet.push_back(0);
    CHECK_FALSE(net::checkHello(packet, id).empty());
    packet = net::hello(id); packet[72] = 255;
    CHECK_FALSE(net::checkHello(packet, id).empty());
    auto invalid = id; invalid.mission = std::string(129, 'x');
    CHECK_THROWS(net::hello(invalid));
}

TEST_CASE("net setup derives bounded delay from reliable RTT and jitter before releasing either peer") {
    for (const auto latency : {0u, 1u, 20u, 80u, 300u}) {
        net::LinkSetup host, client;
        host.hosting = true;
        auto now = 0xfffffff0u; // ENet's millisecond clock wraps during a live session.
        auto message = settled(host, client, now);
        now += 31;
        for (unsigned sample = 0; sample < 4; ++sample) {
            REQUIRE(message);
            CHECK(message->kind == 3);
            auto reply = client.receive(*message, now + latency);
            REQUIRE(reply);
            CHECK(host.phase != net::LinkSetup::Phase::Ready);
            now += latency * 2 + sample;
            message = host.receive(*reply, now);
        }
        REQUIRE(message);
        CHECK(message->kind == 5);
        CHECK(host.phase == net::LinkSetup::Phase::Measuring);
        CHECK(client.phase == net::LinkSetup::Phase::Measuring);
        CHECK(host.rtt == latency * 2);
        CHECK(host.jitter == 1);
        CHECK(host.delay == net::delayForRtt(host.rtt, host.jitter));
        auto ack = client.receive(*message, now);
        REQUIRE(ack);
        CHECK(client.delay == host.delay);
        CHECK(client.phase == net::LinkSetup::Phase::Ready);
        CHECK_FALSE(host.receive(*ack, now));
        CHECK(host.phase == net::LinkSetup::Phase::Ready);
    }
    CHECK(net::delayForRtt(0, 0) == 3);
    CHECK(net::delayForRtt(100, 0) == 5);
    CHECK(net::delayForRtt(0xffffffffu, 0xffffffffu) == 12);
}
TEST_CASE("net setup refuses premature or malformed timing agreement and retains first stop reason") {
    net::LinkSetup client;
    client.begin(0);
    CHECK_FALSE(client.receive({5, 3}, 1));
    CHECK(client.phase == net::LinkSetup::Phase::Stopped);
    CHECK(client.error == "MP invalid timing negotiation");
    client.stop("later disconnect");
    CHECK(client.error == "MP invalid timing negotiation");
    net::LinkSetup host;
    host.hosting = true;
    host.begin(10);
    CHECK_FALSE(host.receive({4, 9}, 11));
    CHECK(host.phase == net::LinkSetup::Phase::Stopped);
}
TEST_CASE("net timeout bounds permit transient packet loss but end an unresponsive session") {
    // RCA: host finished at 82.6 s; the cold client finished at 208.8 s.
    CHECK(net::progressTimeout(false, 208800 - 82600) == nullptr);
    CHECK(net::progressTimeout(false, 599999) == nullptr);
    REQUIRE(net::progressTimeout(false, 600000));
    CHECK(net::progressTimeout(true, 27000) == nullptr);
    CHECK(net::progressTimeout(true, 119999) == nullptr);
    REQUIRE(net::progressTimeout(true, 120000));
    net::Session unopened;
    const save::Bytes packet{1};
    CHECK_NOTHROW(unopened.send(packet));
    CHECK(unopened.error() == "MP session is not connected");
    CHECK_FALSE(unopened.connected());
}

TEST_CASE("net transport services identity while both mission threads are loading") {
    net::Session host, client;
    net::Identity identity{{}, {}, "mc2_01", 12345};
    host.open(true, loopbackEndpoint(23469), identity);
    ++identity.seed;
    client.open(false, loopbackEndpoint(23469), identity);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    // Neither peer calls pump: the main threads are occupied by cold loading.
    while (host.error().empty() && client.error().empty() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK((host.error() == "The two players need the same mission seed." || client.error() == "The two players need the same mission seed."));
}

TEST_CASE("net LOADED barrier holds the fast peer until the cold peer finishes") {
    net::Session host, client;
    const net::Identity identity{{}, {}, "mc2_01", 12345};
    host.open(true, loopbackEndpoint(23470), identity);
    client.open(false, loopbackEndpoint(23470), identity);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    auto settle = [&] {
        while ((!host.connected() || !client.connected()) && std::chrono::steady_clock::now() < deadline) {
            host.pump(); client.pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    settle();
    REQUIRE(host.connected()); REQUIRE(client.connected());
    host.missionLoading(true); client.missionLoading(true);
    host.missionLoading(false);
    // The host is loaded; the client main thread is still inside its loader.
    for (unsigned i = 0; i < 20; ++i) {
        host.pump();
        CHECK_FALSE(host.connected()); CHECK_FALSE(client.connected());
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    client.missionLoading(false);
    settle();
    CHECK(host.connected()); CHECK(client.connected());
    CHECK(host.error().empty()); CHECK(client.error().empty());
}

// 1784: after the barrier every record is signed and a lost link is waited for; a game that ends on purpose says so, so the other
// game does not count 60 s for a link that was closed on it.
TEST_CASE("net 1784 a deliberate end of the other game on a signed link is no lost link: it ends at once with its own code") {
    using net::Session;
    for (const bool failure : {false, true}) {
        Session host({50, 200, 80}), client({50, 200, 80});
        net::Identity id{{}, {}, "mc2_01", 7};
        const auto address = loopbackEndpoint(failure ? 23521 : 23520);
        host.open(true, address, id);
        client.open(false, address, id);
        REQUIRE(until([&] { return host.connected() && client.connected(); }, [&] { host.pump(); client.pump(); }));
        host.missionLoading(true); client.missionLoading(true);
        host.missionLoading(false); client.missionLoading(false);
        REQUIRE(until([&] { return host.connected() && client.connected(); }, [&] { host.pump(); client.pump(); }));
        const std::vector<std::uint8_t> record{1, 0, 0, 0, 1};
        host.send(record); client.send(record);   // the barrier is passed: from here on the link is a signed one
        until([] { return false; }, [&] { host.pump(); client.pump(); }, 150);
        if (failure) client.send({});            // a session fault of the other game: closeFault
        else client.closeWith(Session::closeFault);
        CAPTURE(failure); CAPTURE(client.error()); CAPTURE(host.connected()); CAPTURE(client.connected());
        REQUIRE(until([&] { return !host.error().empty(); }, [&] { host.pump(); client.pump(); }, 1000));
        CHECK(host.peerCloseCode() == Session::closeFault);
        CHECK(host.recovery().seconds == 0);
    }
}

TEST_CASE("net 1784 a game that quits on a signed link ends the match at once for the other game, with no wait for a way back") {
    using net::Session;
    Session host({50, 200, 80});
    auto client = std::make_unique<Session>(Session::Timeouts{50, 200, 80});
    net::Identity id{{}, {}, "mc2_01", 7};
    const auto address = loopbackEndpoint(23522);
    host.open(true, address, id);
    client->open(false, address, id);
    REQUIRE(until([&] { return host.connected() && client->connected(); }, [&] { host.pump(); client->pump(); }));
    host.missionLoading(true); client->missionLoading(true);
    host.missionLoading(false); client->missionLoading(false);
    REQUIRE(until([&] { return host.connected() && client->connected(); }, [&] { host.pump(); client->pump(); }));
    const std::vector<std::uint8_t> record{1, 0, 0, 0, 1};
    host.send(record); client->send(record);
    until([] { return false; }, [&] { host.pump(); client->pump(); }, 150);
    client.reset();                          // the window was closed: no closeWith
    REQUIRE(until([&] { return !host.error().empty(); }, [&] { host.pump(); }, 1000));
    CHECK(host.peerCloseCode() == Session::closeLeft);
    CHECK(host.recovery().seconds == 0);
}

TEST_CASE("net load stall ends both sessions even before the guest pumps timing probes") {
    net::Session host;
    net::Session::Timeouts limits;
    limits.loadIdle = 500;
    net::Session client(limits);
    net::Identity id{{}, {}, "mc2_01", 12345};
    id.syncData = true;
    const net::SimFiles files{{"data/missions/a.fit", {1}}};
    const auto address = loopbackEndpoint(23504);
    host.open(true, address, id, files);
    client.open(false, address, id, files);
    host.missionLoading(true); client.missionLoading(true);
    REQUIRE(until([&] { return host.dataReady() && client.dataReady(); }, [&] { host.pump(); }));
    struct Cleanup { ~Cleanup() { vfs::clearMatchData(); } } cleanup;
    REQUIRE(host.tryMountMatchData());
    REQUIRE(client.tryMountMatchData());
    host.missionLoading(false);
    // Several checkpoints take longer than one idle interval. No guest frame runs.
    for (int i = 0; i < 8; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        client.loadCheckpoint();
        host.pump();
        REQUIRE(client.error().empty());
    }
    REQUIRE(until([&] { return !host.error().empty() && !client.error().empty(); }, [&] { host.pump(); }, 3000));
    CHECK(client.error() == net::Session::loadStalled);
    CHECK(host.error() == net::Session::loadStalled);
    CHECK(host.peerCloseCode() == net::Session::closeLoadStall);
}

TEST_CASE("net LOADED marker precedes immediate mission input") {
    net::Session host, client;
    const net::Identity identity{{}, {}, "mc2_01", 12345};
    host.open(true, loopbackEndpoint(23475), identity);
    client.open(false, loopbackEndpoint(23475), identity);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((!host.connected() || !client.connected()) && std::chrono::steady_clock::now() < deadline) {
        host.pump(); client.pump();
    }
    REQUIRE(host.connected()); REQUIRE(client.connected());
    for (unsigned round = 0; round < 25; ++round) {
        auto& last = round % 2 ? client : host;
        auto& first = round % 2 ? host : client;
        host.missionLoading(true); client.missionLoading(true);
        first.missionLoading(false);
        deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        while (std::chrono::steady_clock::now() < deadline) {
            host.pump(); client.pump();
        }
        last.missionLoading(false);
        deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!last.connected() && std::chrono::steady_clock::now() < deadline) last.pump();
        REQUIRE(last.connected());
        const save::Bytes payload{0x52, 0x4e, 0x44, static_cast<std::uint8_t>(round)};
        last.send(payload);
        bool received = false;
        deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!received && std::chrono::steady_clock::now() < deadline) {
            for (const auto& packet : first.pump()) {
                REQUIRE(packet == payload);
                CHECK(first.connected());
                received = true;
            }
        }
        REQUIRE(received);
        CHECK(host.error().empty()); CHECK(client.error().empty());
    }
}

TEST_CASE("net content identity changes with effective simulation bytes") {
    const net::SimFiles files{{"data/objects/a.fit", {1}}};
    auto changed = files;
    changed.begin()->second[0] = 2;
    CHECK(net::simDataHash(files) != net::simDataHash(changed));
}

TEST_CASE("net simulation manifest excludes cosmetics and rejects unsafe names") {
    for (const auto* path : {"data/missions/mc2_01.fit", "data/missions/warriors/a.abl",
            "data/objects/compbas.csv", "data/defs/rules/heat.fit", "data/defs/units/core/a/chassisdef.fit",
            "data/defs/chassis/pack/a/chassisdef.fit", "data/tgl/madcat.ini", "data/tgl/madcat.tgl",
            "data/tgl/madcat.agl", "data/tgl/madcat.ase", "data/tgl/madcat.glb", "data/tgl/madcat.fbx",
            "data/tgl/madcat.bin", "data/tgl/madcat.package.json", "data/anim_overrides/anims.json"})
        CHECK(net::simDataPath(path));
    for (const auto* path : {"data/textures/hd.fit", "data/tgl/tree.fit", "data/tgl/madcat.tga",
            "data/tgl/madcat.ktx2", "data/tgl/madcat.png", "data/defs/ui/theme.json",
            "mods.cfg", "options.cfg", "data/objects/../../x.csv", "data/objects/C:x.csv",
            "data/objects/x.csv\n", "Data/objects/a.csv"}) CHECK_FALSE(net::simDataPath(path));
    CHECK(net::simCodeHash() != save::Digest{});
}

TEST_CASE("net simulation names: census names sync, aliases are refused loudly") {
    // The eleven keys the lane census found silently dropped (VFS keys are lowercase).
    for (const auto* path : {"data/tgl/gray death dropship.ini", "data/tgl/gray death dropship.tgl",
            "data/missions/salvagecomponents sample.fit", "data/missions/e_4_7_escort_thor -backup.abl",
            "data/missions/pbrain - orig.abl"}) {
        CHECK(net::simDataPath(path));
        CHECK(net::unsafeSimNamesError({path}).empty());
        // data/tgl is never transferred: the client must already hold the same bytes.
        const bool local = std::string_view(path).starts_with("data/tgl/");
        net::SimTransfer host(true, {{path, {1}}}), client(false, local ? net::SimFiles{{path, {1}}} : net::SimFiles{});
        auto packet = host.begin();
        for (unsigned i = 0; i < 40 && !host.ready; ++i) { auto r = client.receive(packet); packet = r.empty() ? host.stream() : host.receive(r); }
        CHECK(client.error.empty()); CHECK(host.error.empty());
        CHECK(client.files.count(path) == 1);
    }
    const std::vector<std::string> unsafe{"data/missions/progra~1.fit", "data/missions/con.csv", "data/missions/nul .abl",
        "data/missions/com1.abl", "data/missions/lpt9.fit", "data/missions/com\xc2\xb9.fit", "data/missions/a.fit.",
        "data/missions/a .fit ", "data/missions/../x.fit", "data/missions/c:x.fit",
        "Data/Missions/Upper Case.fit", "data/missions//x.fit", "data/missions/x\ty.fit", "data/tgl/caf\xc3\xa9.ini"};
    CHECK_FALSE(net::simDataPath("data/missions/a\\b.fit"));
    for (const auto& path : unsafe) {
        CHECK_FALSE(net::simDataPath(path));
        const auto error = net::unsafeSimNamesError({"data/objects/ok.csv", path});
        CHECK(error.find("not silently skipped") != std::string::npos);
        CHECK(error.find(path) != std::string::npos);
        CHECK_THROWS(net::SimTransfer(true, {{path, {}}}));
    }
    // Names outside the synced rows are not this check's business (cosmetic data stays unsynced).
    CHECK(net::unsafeSimNamesError({"data/textures/Big Tex.tga", "data/tgl/tree.fit", "mods.cfg", "data/objects/readme"}).empty());
    // Both peers run the same function over their own enumeration: a name one side would drop fails on that side too.
    CHECK_FALSE(net::unsafeSimNamesError({"data/missions/a~1.fit"}).empty());
    CHECK(net::unsafeSimNamesError({"data/missions/a.fit"}).empty());
}

TEST_CASE("net simulation key-set mismatch is a hard mismatch, never a silent drop") {
    // A host key the client lacks is requested; a client extra is hidden; a host that holds an unsafe key never builds a manifest.
    net::SimTransfer host(true, {{"data/missions/a b.fit", {1}}, {"data/objects/x.csv", {2}}}),
        client(false, {{"data/objects/x.csv", {2}}});
    auto packet = host.begin();
    for (unsigned i = 0; i < 40 && !host.ready; ++i) { auto r = client.receive(packet); packet = r.empty() ? host.stream() : host.receive(r); }
    CHECK(host.ready); CHECK(client.error.empty());
    CHECK(net::simDataHash(client.readFiles()) == net::simDataHash(host.files));
    CHECK_THROWS(net::SimTransfer(true, {{"data/missions/a~1.fit", {1}}}));
    // A client already holding a different-bytes copy of the key under the same name is repaired, not trusted.
    net::SimTransfer host2(true, {{"data/missions/a b.fit", {1}}}), client2(false, {{"data/missions/a b.fit", {9}}});
    auto p2 = host2.begin();
    for (unsigned i = 0; i < 40 && !host2.ready; ++i) { auto r = client2.receive(p2); p2 = r.empty() ? host2.stream() : host2.receive(r); }
    CHECK(client2.readFiles().at("data/missions/a b.fit") == save::Bytes{1});
}

TEST_CASE("net mounted match cache is re-verified on the mount path") {
    net::SimTransfer host(true, {{"data/objects/compbas.csv", save::Bytes(5000, 7)}}), client(false, {});
    auto packet = host.begin();
    for (unsigned i = 0; i < 40 && !host.ready; ++i) { auto r = client.receive(packet); packet = r.empty() ? host.stream() : host.receive(r); }
    REQUIRE(host.ready); REQUIRE(client.error.empty());
    CHECK_NOTHROW(client.verifyCache());
    const auto file = std::filesystem::path(client.cacheRoot) / "data/objects/compbas.csv";
    { std::ofstream out(file, std::ios::binary | std::ios::app); out.put('x'); } // path-audit: test tamper of the private cache
    CHECK_THROWS(client.verifyCache());
    CHECK_THROWS(client.readFiles());
}

TEST_CASE("net simulation names census over a key list") {
    // NET_KEY_CENSUS=<file with one lowercase VFS key per line>: runs the real simDataPath/unsafeSimNamesError.
    const char* list = std::getenv("NET_KEY_CENSUS");
    if (!list) return;
    std::ifstream in(list); // path-audit: test input list
    std::string key; std::vector<std::string> keys; std::size_t synced = 0, failing = 0;
    while (std::getline(in, key)) { if (!key.empty() && key.back() == '\r') key.pop_back(); keys.push_back(key); synced += net::simDataPath(key); }
    for (const auto& k : keys) failing += net::unsafeSimNamesError({k}).empty() ? 0 : 1;
    std::printf("CENSUS keys=%zu synced=%zu unsafe_loud=%zu\n", keys.size(), synced, failing);
    for (const auto& k : keys) if (!net::unsafeSimNamesError({k}).empty()) std::printf("CENSUS-UNSAFE %s\n", k.c_str());
    CHECK(failing == 0);
}

TEST_CASE("net simulation transfer syncs changed missing and empty data and hides local extras") {
    const net::SimFiles source{{"data/objects/compbas.csv", save::Bytes(150000, 7)},
        {"data/missions/empty.abl", {}}, {"data/missions/mc2_01.fit", {1, 2}},
        {"data/defs/rules/heat.fit", {3}}, {"data/tgl/madcat.ini", {4}},
        {"data/tgl/madcat.glb", {5}}, {"data/tgl/madcat.package.json", {6}},
        {"data/tgl/madcat.agl", {7}}};
    net::SimFiles installed{{"data/objects/compbas.csv", {9}},
        {"data/missions/mc2_01.fit", {1, 2}}, {"data/missions/local.abl", {99}},
        {"data/tgl/madcat.glb", {5}}, {"data/tgl/madcat.ini", {4}},
        {"data/tgl/madcat.package.json", {6}}, {"data/tgl/madcat.agl", {7}},
        {"data/tgl/client-only.glb", {99}}};
    net::SimTransfer host(true, source), client(false, installed);
    auto packet = host.begin();
    unsigned exchanges = 0;
    while (!host.ready && exchanges++ < 100) {
        REQUIRE_FALSE(packet.empty());
        REQUIRE(packet.size() <= net::maxPacketBytes);
        auto reply = client.receive(packet);
        REQUIRE(client.error.empty());
        packet = reply.empty() ? host.stream() : host.receive(reply);
        REQUIRE(host.error.empty());
    }
    CHECK(host.ready); CHECK(client.ready);
    CHECK(client.readFiles() == source); CHECK(installed.at("data/objects/compbas.csv") == save::Bytes{9});
    CHECK(client.files.at("data/missions/mc2_01.fit") == source.at("data/missions/mc2_01.fit"));
    CHECK_FALSE(std::filesystem::exists(std::filesystem::path(client.cacheRoot) / "data/missions/mc2_01.fit"));
    CHECK(net::simDataHash(client.readFiles()) == net::simDataHash(source));
    CHECK(client.files.at("data/objects/compbas.csv").empty());
    CHECK(std::filesystem::file_size(std::filesystem::path(client.cacheRoot) / "data/objects/compbas.csv") == 150000);
    vfs::setMatchData(client.files, net::simDataPath, nullptr, client.cacheRoot, client.cacheLease);
    File cached;
    REQUIRE(cached.open("data/objects/compbas.csv") == 0);
    CHECK(cached.fileSize() == 150000);
    unsigned char value = 0; CHECK(cached.read(&value, 1) == 1); CHECK(value == 7);
    cached.close(); vfs::clearMatchData();
    CHECK(net::simDataHash(installed) != net::simDataHash(source));
}

TEST_CASE("net simulation transfer rejects corrupt chunks and malformed packets") {
    net::SimTransfer host(true, {{"data/objects/compbas.csv", {1, 2, 3}}}), client(false, {});
    auto request = client.receive(host.begin());
    auto chunk = host.receive(request);
    REQUIRE(chunk.size() > 8);
    chunk.back() ^= 1;
    CHECK(client.receive(chunk).empty());
    CHECK(client.error == "simulation data SHA-256 mismatch");
    net::SimTransfer bad(false, {});
    CHECK(bad.receive({}).empty()); CHECK_FALSE(bad.error.empty());
    CHECK_THROWS(net::SimTransfer(true, {{"data/objects/../escape.csv", {}}}));
}

TEST_CASE("net simulation bulk chunks stream without per-chunk acknowledgement") {
    const net::SimFiles files{{"data/objects/test.fit", save::Bytes(4 * 1024 * 1024, 7)}};
    net::SimTransfer host(true, files), client(false, {});
    auto packet = host.receive(client.receive(host.begin()));
    unsigned chunks = 0;
    save::Bytes ack;
    while (!packet.empty()) {
        ++chunks;
        ack = client.receive(packet);
        REQUIRE(client.error.empty());
        packet = host.stream();
        if (!packet.empty()) CHECK(ack.empty());
    }
    CHECK(chunks > 64);
    REQUIRE_FALSE(ack.empty());
    const auto finish = host.receive(ack);
    host.receive(client.receive(finish));
    CHECK(host.ready); CHECK(client.ready);
    CHECK(client.readFiles() == files);
}

TEST_CASE("net clock-seeded RNG refuses both lobby roles before connecting and still permits solo") {
    gate::ScopedOverride<"MC2_DETERMINISTIC_RNG"> off("0");
    for (bool host : {true, false}) {
        net::openLobby(host, "invalid", "mc2_01");
        CHECK(net::lobbyState().error.starts_with("Multiplayer needs deterministic random numbers"));
        net::closeLobby();
    }
    CHECK_NOTHROW(net::beginMission("mc2_01", 1));
    net::endMission();
}

TEST_CASE("net simulation identity includes resolved simulation gates") {
    const auto original = net::simCodeHash();
    {
        gate::ScopedOverride<"MC2_CALLED_SHOT_FIX"> changed("0");
        const auto off = net::simCodeHash();
        gate::ScopedOverride<"MC2_CALLED_SHOT_FIX"> on("1");
        CHECK(net::simCodeHash() != off);
    }
    CHECK(net::simCodeHash() == original);
    gate::ScopedOverride<"MC2_DIAGNOSTIC_TRACE_FILE"> path("peer-specific.jsonl");
    CHECK(net::simCodeHash() == original);
}

TEST_CASE("net scheduling and equivalent simulation settings allow the same match") {
    gate::ScopedOverride<"MC2_CALLED_SHOT_FIX"> defaultShot(nullptr);
    gate::ScopedOverride<"MC2_PROJECTILE_SPEED_MULT"> defaultSpeed(nullptr);
    gate::ScopedOverride<"MC2_BRAIN_POLICY"> mission(nullptr);
    const auto original = net::simCodeHash();
    gate::ScopedOverride<"MC2_CALLED_SHOT_FIX"> shot("1");
    gate::ScopedOverride<"MC2_PROJECTILE_SPEED_MULT"> speed("1.000");
    gate::ScopedOverride<"MC2_BRAIN_POLICY"> automatic("auto");
    gate::ScopedOverride<"MC2_FRAME_JOBS"> jobs("0");
    gate::ScopedOverride<"MC2_FRAME_JOBS_BATCH"> batch("3");
    gate::ScopedOverride<"MC2_FRAME_JOBS_WORKERS"> workers("1");
    gate::ScopedOverride<"MC2_SIM_OVERLAP"> overlap("0");
    CHECK(net::simCodeHash() == original);
    gate::ScopedOverride<"MC2_BRAIN_POLICY"> forced("legacy");
    CHECK(net::simCodeHash() != original);
}

TEST_CASE("net explicit defaults that change package or FIT policy still differ") {
    for (auto name : {"MC2_ASSIMP_MECH_IMPORT", "MC2_EQUIPMENT_ADD", "MC2_MECH_IMPORT_ANIMATE", "MC2_BRAIN_RUNTIME_FORCE_MODE"}) {
        CAPTURE(name);
        gate::ScopedEnv unset(name, nullptr);
        const auto original = net::simCodeHash();
        gate::ScopedEnv overrideValue(name, std::string_view(name) == "MC2_ASSIMP_MECH_IMPORT" ? "1" : "0");
        CHECK(net::simCodeHash() != original);
    }
}

TEST_CASE("net a switch read by presence still differs when set to an unknown token") {
    gate::ScopedEnv unset("MC2_FX_FORCE_SPAWN", nullptr);
    const auto original = net::simCodeHash();
    gate::ScopedEnv unknown("MC2_FX_FORCE_SPAWN", "on");
    CHECK(net::simCodeHash() != original);
}

// Delivers what a lobby owes the other one, until nothing is left.
static void lobbyExchange(net::LobbyState& from, net::LobbyState& to, net::LobbyState::Clock::time_point now) {
    auto out = std::move(from.outbox);
    from.outbox.clear();
    for (const auto& packet : out) to.receive(packet, now);
}
TEST_CASE("NetLobby/a start counts down on both sides, and NOT READY within it stops it on both") {
    using Clock = net::LobbyState::Clock;
    const auto t0 = Clock::now();
    net::LobbyState host, client;
    host.hosting = true;
    host.rules = {2, 0};
    client.receive(host.offer(), t0);
    CHECK(client.rules.difficulty == 2); CHECK(client.rules.unlimitedAmmo == 0);
    client.receive(host.ready(true), t0);
    host.receive(client.ready(true), t0);
    client.receive(host.start(t0), t0);
    CHECK(host.counting); CHECK(client.counting);
    CHECK(client.secondsLeft(t0) == 3);
    CHECK(client.secondsLeft(t0 + std::chrono::milliseconds(1500)) == 2);
    CHECK_FALSE(host.canStart());
    const auto unready = client.ready(false);   // within the count
    CHECK_FALSE(client.counting);
    host.receive(unready, t0 + std::chrono::seconds(1));
    CHECK_FALSE(host.counting);
    lobbyExchange(host, client, t0 + std::chrono::seconds(1));
    host.advance(t0 + std::chrono::seconds(4));
    CHECK(host.outbox.empty());   // no go for a start that was stopped
    CHECK_FALSE(host.started); CHECK_FALSE(client.started);
    CHECK(host.error.empty()); CHECK(client.error.empty());
    // Ready again: the count runs out and the start is committed only when the guest agrees.
    host.receive(client.ready(true), t0);
    client.receive(host.start(t0), t0);
    host.advance(t0 + std::chrono::seconds(2));
    CHECK(host.outbox.empty());
    host.advance(t0 + std::chrono::seconds(3));
    CHECK(host.outbox.size() == 1);
    CHECK_FALSE(host.started);
    lobbyExchange(host, client, t0 + std::chrono::seconds(3));
    CHECK(client.started);
    lobbyExchange(client, host, t0 + std::chrono::seconds(3));
    CHECK(host.started);
}
TEST_CASE("NetLobby/a go meets a guest that took its ready back: no start on either side") {
    using Clock = net::LobbyState::Clock;
    const auto t0 = Clock::now();
    net::LobbyState host, client;
    host.hosting = true;
    client.receive(host.offer(), t0);
    client.receive(host.ready(true), t0);
    host.receive(client.ready(true), t0);
    client.receive(host.start(t0), t0);
    host.advance(t0 + std::chrono::seconds(3));
    CHECK(host.committed());                    // the go is out: the host cannot take the start back
    CHECK(host.ready(false).empty()); CHECK(host.localReady);
    CHECK(host.change("mc2_02", host.rules).empty());
    const auto unready = client.ready(false);   // crosses the go
    lobbyExchange(host, client, t0 + std::chrono::seconds(3));
    CHECK_FALSE(client.started);
    CHECK(client.outbox.empty());
    host.receive(unready, t0 + std::chrono::seconds(3));
    CHECK_FALSE(host.started); CHECK_FALSE(host.counting);
}
TEST_CASE("NetLobby/a change by the host takes both ready marks away and an old mark is not counted") {
    using Clock = net::LobbyState::Clock;
    const auto t0 = Clock::now();
    net::LobbyState host, client;
    host.hosting = true;
    client.receive(host.offer(), t0);
    const auto staleReady = client.ready(true);   // belongs to offer 1
    client.receive(host.ready(true), t0);
    host.receive(staleReady, t0);
    REQUIRE(host.peerReady);
    const auto changed = host.change("mc2_05", {3, 1});
    CHECK_FALSE(host.localReady); CHECK_FALSE(host.peerReady);
    CHECK(host.change("mc2_05", {3, 1}).empty());   // nothing changed, nothing sent
    client.receive(changed, t0);
    CHECK(client.mission == "mc2_05"); CHECK(client.rules.difficulty == 3);
    CHECK_FALSE(client.localReady); CHECK_FALSE(client.peerReady);
    host.receive(staleReady, t0);   // the mark of the old offer arrives late
    CHECK_FALSE(host.peerReady);
    CHECK(host.error.empty());
    host.receive(client.ready(true), t0);
    CHECK(host.peerReady);
    net::LobbyState replay;
    replay.receive(changed, t0); replay.receive(changed, t0);   // an offer that is not newer is no offer
    CHECK_FALSE(replay.error.empty());
}

TEST_CASE("net simulation finish preserves the content digest and rejects tampering") {
    const net::SimFiles files{{"data/objects/test.fit", {1, 2, 3}}};
    net::SimTransfer host(true, files), client(false, files);
    auto finish = host.receive(client.receive(host.begin()));
    save::Archive archive(finish);
    std::uint32_t kind = 0;
    save::Digest digest{};
    archive(kind, digest);
    REQUIRE(archive.finish());
    CHECK(kind == 0x53494d05);
    CHECK(digest == net::simDataHash(files));
    finish.back() ^= 1;
    CHECK(client.receive(finish).empty());
    CHECK_FALSE(client.error.empty());
}

TEST_CASE("net simulation identical manifests exchange have need in bounded batches") {
    net::SimFiles files;
    for (unsigned i = 0; i < 300; ++i) files.emplace("data/objects/" + std::to_string(i) + ".fit", save::Bytes{1});
    net::SimTransfer host(true, files), client(false, files);
    auto packet = host.begin();
    unsigned exchanges = 0;
    while (!host.ready && exchanges < 10) {
        ++exchanges;
        REQUIRE(packet.size() <= net::maxPacketBytes);
        auto reply = client.receive(packet);
        REQUIRE(client.error.empty());
        packet = host.receive(reply);
        REQUIRE(host.error.empty());
    }
    CHECK(host.ready); CHECK(client.ready);
    CHECK(exchanges == 4); // three batches and the final digest, rather than 301 round trips
    CHECK(client.readFiles() == files);
}

TEST_CASE("net simulation match cache takes precedence and is released") {
    struct Cleanup { ~Cleanup() { vfs::clearMatchData(); } } cleanup;
    vfs::setMatchData({{"data/objects/compbas.csv", {42}},
        {"data/defs/chassis/host/a/chassisdef.fit", {43}},
        {"data/tgl/madcat.glb", {44}}, {"data/tgl/madcat.agl", {45}},
        {"data/tgl/madcat.package.json", {46}}}, net::simDataPath);
    CHECK(vfs::matchDataActive());
    for (const auto* path : {"data/tgl/madcat.glb", "data/tgl/madcat.agl", "data/tgl/madcat.package.json"}) {
        File appearance;
        REQUIRE(appearance.open(path) == 0);
        unsigned char value = 0;
        REQUIRE(appearance.read(&value, 1) == 1);
        CHECK(value >= 44); CHECK(value <= 46);
    }
    CHECK_FALSE(fileExists("data/tgl/client-only.glb"));
    const auto chassis = vfs::enumerate("data/defs/chassis", ".fit", true);
    REQUIRE(chassis.size() == 1);
    CHECK(chassis.front().key == "data/defs/chassis/host/a/chassisdef.fit");
    CHECK(chassis.front().mountName == "match-cache");
    const auto weapon = vfs::openRead("DATA\\OBJECTS\\COMPBAS.CSV");
    REQUIRE(weapon.pakBytes);
    CHECK(*weapon.pakBytes == save::Bytes{42});
    CHECK(weapon.layer == "match-cache");
    CHECK(fileExists("data/objects/compbas.csv") != 0);
    CHECK(fileExists("data/objects/client-only.csv") == 0);
    CHECK(vfs::lookup("data/objects/compbas.csv")->mountName == "match-cache");
    CHECK_FALSE(vfs::lookup("data/objects/client-only.csv"));
    CHECK(vfs::contentDigest("data/objects/compbas.csv") != 0);
    CHECK(vfs::contentDigest("data/objects/client-only.csv") == 0);
    File file;
    REQUIRE(file.open("data/objects/compbas.csv") == 0);
    unsigned char byte = 0;
    REQUIRE(file.read(&byte, 1) == 1);
    CHECK(byte == 42);
    CHECK_FALSE(vfs::openRead("data/objects/client-only.csv").found());
    const auto listing = vfs::enumerate("data/objects", ".csv");
    REQUIRE(listing.size() == 1);
    CHECK(listing.front().key == "data/objects/compbas.csv");
    vfs::clearMatchData();
    CHECK_FALSE(vfs::matchDataActive());
    CHECK(vfs::openRead("data/objects/compbas.csv").layer != "match-cache");
}

TEST_CASE("net simulation transfer over loopback completes before transport readiness") {
    net::Session host, client;
    net::Identity a{net::simCodeHash(), {}, "mc2_01", 12345};
    a.syncData = true;
    net::SimFiles source{{"data/objects/compbas.csv", save::Bytes(4 * 1024 * 1024, 42)}};
    a.content = net::simDataHash(source);
    auto b = a; b.content[0] ^= 1;
    host.open(true, loopbackEndpoint(23476), a, source);
    client.open(false, loopbackEndpoint(23476), b, {{"data/objects/compbas.csv", {9}}});
    REQUIRE(until([&] { return host.dataReady() && client.dataReady(); }, [&] { host.pump(); client.pump(); }, 10000));
    CHECK(host.error().empty()); CHECK(client.error().empty());
    CHECK(client.matchFiles() == source);
}

TEST_CASE("net content refusal names differing and missing components with both digests") {
    net::Identity local{{}, {}, "mc2_01", 0};
    local.components = {{"mission.fst", {}}, {"data/missions", {}}};
    auto remote = local;
    remote.content[0] = 1;
    remote.components[0].digest[0] = 0xab;
    remote.components.erase(remote.components.begin() + 1);
    remote.components.push_back({"mods/extra", {}});
    const auto reason = net::checkHello(net::hello(remote), local);
    CHECK(reason.find("mission.fst local=" + net::digestText(local.components[0].digest)) != std::string::npos);
    CHECK(reason.find("peer=ab00") != std::string::npos);
    CHECK(reason.find("data/missions local=") != std::string::npos);
    CHECK(reason.find("peer=missing") != std::string::npos);
    CHECK(reason.find("mods/extra local=missing peer=") != std::string::npos);
    CHECK(net::digestText(local.content).size() == 64);
    remote.components.resize(257);
    CHECK_THROWS(net::hello(remote));
}

TEST_CASE("net a differing mod refuses both PCs by name before any transfer and keeps the mod files local") {
    struct Cleanup { ~Cleanup() { vfs::clearMatchData(); } } cleanup;
    net::Session host, client;
    net::Identity a{net::simCodeHash(), {}, "mc2_01", 12345};
    a.syncData = true;
    a.components = {{std::string(net::modComponentName("pack-a")), {}}};
    auto b = a; b.components[0].digest[0] = 1;
    net::SimFiles source{{"data/objects/compbas.csv", save::Bytes(64, 42)}};
    a.content = b.content = net::simDataHash(source);
    host.open(true, loopbackEndpoint(23523), a, source);
    client.open(false, loopbackEndpoint(23523), b, source);
    REQUIRE(until([&] { return host.lastRefusal().has_value() && client.lastRefusal().has_value(); }, [&] { host.pump(); client.pump(); }, 10000));
    CHECK(host.lastRefusal()->text == "A player tried to join. Both players need the same version of mod pack-a.");
    CHECK(client.lastRefusal()->text == "Both players need the same version of mod pack-a.");
    CHECK_FALSE(host.dataReady());
    CHECK_FALSE(client.dataReady());
}

TEST_CASE("net checkHello refuses a differing or missing mod component by name in both sync modes") {
    net::Identity local{{}, {}, "mc2_01", 0};
    local.components = {{"mod:pack-a", {}}};
    for (const bool sync : {true, false}) {
        local.syncData = sync;
        auto other = local;
        other.components[0].digest[0] = 1;
        const std::string sentence = "Both players need the same version of mod pack-a.";
        CHECK(net::checkHello(net::hello(other), local) == sentence);
        CHECK(net::checkHello(net::hello(local), other) == sentence);
        other.components.clear();
        CHECK(net::checkHello(net::hello(other), local) == sentence);
        CHECK(net::checkHello(net::hello(local), other) == sentence);
        CHECK(net::checkHello(net::hello(local), local).empty());
    }
}

TEST_CASE("vfs match data lets a kept local key resolve through the installed files instead of hiding it") {
    struct Cleanup { ~Cleanup() { vfs::clearMatchData(); } } cleanup;
    vfs::setMatchData({{"data/objects/a.csv", {1}}}, net::simDataPath);
    CHECK_FALSE(vfs::openRead("data/objects/local-mod.csv").found());   // unlisted simulation file: hidden
    vfs::setMatchData({{"data/objects/a.csv", {1}}}, net::simDataPath, nullptr, {}, {}, {}, {}, {"data/objects/a.csv"});
    CHECK(vfs::openRead("data/objects/a.csv").layer != "match-cache");   // kept local: no longer answered by the cache
    CHECK_FALSE(vfs::openRead("data/objects/local-mod.csv").found());   // an unlisted simulation file stays hidden beside it
    vfs::clearMatchData();
    vfs::setMatchData({{"data/objects/a.csv", {1}}}, net::simDataPath);
    CHECK(vfs::openRead("data/objects/a.csv").layer == "match-cache");
}

TEST_CASE("net timing ignores a transient post-load frame stall") {
    net::LinkSetup host;
    host.hosting = true;
    net::LinkSetup client;
    auto packet = settled(host, client, 0);
    unsigned now = 31;
    for (const auto duration : {860u, 12u, 11u, 12u}) {
        REQUIRE(packet);
        now += duration;
        packet = host.receive({4, packet->value}, now);
    }
    CHECK(host.rtt == 11);
    CHECK(host.jitter == 1);
    CHECK(host.delay == 3);
}

TEST_CASE("net lobby releases only two ready players and validates host mission and start authority") {
    net::LobbyState host, client;
    host.hosting = true;
    host.mission = "mc2_10";
    CHECK(host.start().empty());
    CHECK(client.ready(true).empty());
    client.receive(host.offer());
    CHECK(client.mission == "mc2_10");
    client.receive(host.ready(true));
    CHECK(host.start().empty());
    host.receive(client.ready(true));
    CHECK(host.canStart());
    host.receive(client.ready(false));
    CHECK_FALSE(host.canStart());
    host.receive(client.ready(true));
    CHECK(client.start().empty());
    const auto startPacket = host.start();
    client.receive(startPacket);
    CHECK(host.counting); CHECK(client.counting);   // committed by the guest's answer after the count (below)
    host.advance(net::LobbyState::Clock::now() + std::chrono::seconds(4));
    lobbyExchange(host, client, net::LobbyState::Clock::now());
    lobbyExchange(client, host, net::LobbyState::Clock::now());
    CHECK(host.started); CHECK(client.started);
    net::LobbyState premature;
    premature.receive(startPacket);
    CHECK_FALSE(premature.error.empty());
    net::LobbyState invalid;
    host.mission = "../mod";
    invalid.receive(host.offer());
    CHECK_FALSE(invalid.error.empty());
    net::LobbyState notDigits;
    host.mission = "mc2_1a";
    notDigits.receive(host.offer());
    CHECK_FALSE(notDigits.error.empty());
}

TEST_CASE("net timing waits for thirty consecutive sub-50ms frames on both peers") {
    net::LinkSetup host;
    host.hosting = true;
    CHECK_FALSE(host.begin(0));
    for (unsigned i = 1; i <= 40; ++i) CHECK_FALSE(host.frame(i * 100));
    for (unsigned i = 1; i < 30; ++i) CHECK_FALSE(host.frame(4000 + i));
    auto ready = host.frame(4030);
    REQUIRE(ready); CHECK(ready->kind == 7);
    CHECK_FALSE(host.frame(4031));
    CHECK_FALSE(host.receive({7, 0}, 9000));
    auto probe = host.frame(9001);
    REQUIRE(probe); CHECK(probe->kind == 3); CHECK(probe->value == 9001);
    net::LinkSetup slow;   // a menu drawn at 10 fps settles at the 6000 ms limit
    CHECK_FALSE(slow.begin(0));
    for (unsigned i = 1; i < 60; ++i) CHECK_FALSE(slow.frame(i * 100));
    ready = slow.frame(6000);
    REQUIRE(ready); CHECK(ready->kind == 7);
}

TEST_CASE("net order points no map reaches are refused, a map corner passes") {
    CHECK(net::absurdPoint({1.0e18f, 0.0f, 0.0f}));
    CHECK(net::absurdPoint({0.0f, 0.0f, -1.0e18f}));
    CHECK_FALSE(net::absurdPoint({-7680.0f, 7680.0f, 1200.0f}));
}

TEST_CASE("net simulation refuses untrusted legacy decoder inputs before requesting chunks") {
    for (const auto* name : {"data/tgl/a.glb", "data/tgl/a.fbx", "data/tgl/a.tgl",
            "data/tgl/a.agl", "data/tgl/a.ase", "data/tgl/a.bin", "data/tgl/a.ini",
            "data/anim_overrides/a.json", "data/anim_overrides/a.ase"}) {
        const net::SimFiles source{{name, {1, 2, 3}}};
        for (const auto& installed : {net::SimFiles{}, net::SimFiles{{name, {9}}}}) {
            net::SimTransfer host(true, source), client(false, installed);
            CHECK(client.receive(host.begin()).empty());
            CHECK(client.error.find("different model or animation mods") != std::string::npos);
            CHECK_FALSE(client.ready);
        }
    }
}

TEST_CASE("net simulation identity includes resolved simulation gate values") {
    gate::ScopedOverride<"MC2_MECH_SKEL_HEIGHT"> a("50");
    const auto first = net::simCodeHash();
    { gate::ScopedOverride<"MC2_MECH_SKEL_HEIGHT"> b("51"); CHECK(net::simCodeHash() != first); }
    CHECK(net::simCodeHash() == first);
}
TEST_CASE("net simulation manifest truncation oversized counts and garbage stay bounded") {
    net::SimTransfer host(true, {{"data/objects/a.fit", {1}}});
    const auto packet = host.begin();
    for (std::size_t n = 0; n < packet.size(); ++n) {
        net::SimTransfer client(false, {});
        CHECK(client.receive(std::span(packet).first(n)).empty());
        CHECK_FALSE(client.error.empty());
    }
    for (auto bad : {save::Bytes(20, 255), packet}) {
        bad[4] = 255;
        net::SimTransfer client(false, {});
        CHECK(client.receive(bad).empty()); CHECK_FALSE(client.error.empty());
    }
}

namespace {
unsigned long ownProcessId() {
#ifdef _WIN32
    return static_cast<unsigned long>(_getpid());
#else
    return static_cast<unsigned long>(getpid());
#endif
}
std::filesystem::path scratchDirectory(const char* name) {
    static unsigned counter = 0;
    auto path = std::filesystem::temp_directory_path() / ("mc2-net-test-" + std::to_string(ownProcessId()) + "-" + name + std::to_string(counter++));
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    std::filesystem::create_directories(path);
    return path;
}
struct RemoveTree {
    std::filesystem::path path;
    ~RemoveTree() { std::error_code ec; std::filesystem::remove_all(path, ec); }
};
std::filesystem::path fromUtf8(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }
std::string utf8(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}
std::size_t regularFiles(const std::filesystem::path& root) {
    std::size_t count = 0;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) ++count;
    return count;
}
// A wire-format manifest batch: what a hostile host could send in place of SimTransfer::next().
save::Bytes entryPacket(const std::vector<std::pair<std::string, std::uint32_t>>& entries) {
    save::Archive a;
    std::uint32_t kind = 0x53494d01, count = static_cast<std::uint32_t>(entries.size());
    a(kind, count);
    for (const auto& [name, size] : entries) {
        std::uint32_t length = static_cast<std::uint32_t>(name.size()), bytes = size;
        a(length);
        for (const unsigned char c : name) { std::uint8_t byte = c; a(byte); }
        save::Digest digest{};
        a(bytes, digest);
    }
    REQUIRE(a.good());
    return a.bytes();
}
}

TEST_CASE("net simulation path rules accept stock names and refuse aliases of other files") {
    for (const auto* path : {"data/objects/compbas.csv", "data/missions/mc2_01.fit", "data/tgl/madcat.glb",
            "data/objects/a.b.csv", "data/objects/conx.csv", "data/objects/com10.csv", "data/objects/lpt0.csv",
            "data/objects/a b.csv"})  // an inner space is an ordinary name (stock: gray death dropship.ini), not an alias
        CHECK_MESSAGE(net::simDataPath(path), path);
    std::vector<std::string> bad{
        "data/objects/../../x.csv", "data/objects/..x.csv", "/data/objects/x.csv", "data/objects//x.csv",
        "data/objects/./x.csv", "data\\objects\\x.csv", "C:/data/objects/x.csv", "data/objects/C:x.csv",
        "data/objects/x.csv.", "data/objects/x.csv ", "data/objects/ /x.csv",
        "data/objects/con.csv", "data/objects/CON.csv", "data/objects/nul.csv", "data/objects/prn.fit",
        "data/objects/aux/x.csv", "data/objects/aux.x.csv", "data/objects/com1.csv", "data/objects/lpt9.fit",
        "data/objects/a:b.csv", "data/objects/a|b.csv", "data/objects/a?b.csv", "data/objects/a*b.csv",
        "data/objects/a<b.csv", "data/objects/a\"b.csv", "data/objects/x.csv\n", "data/objects/x.csv\x7f",
        // Short-name and superscript aliases: bytes >= 0x80, "~".
        "data/objects/compbas~1.csv", "data/objects/com\xc2\xb9.csv", "data/objects/caf\xc3\xa9.csv",
        "data/objects/" + std::string(256, 'a') + ".csv", "data/objects/" + std::string(600, 'a') + ".csv", ""};
    bad.push_back(std::string("data/objects/x.csv\0y", 20));
    for (const auto& path : bad) CHECK_FALSE_MESSAGE(net::simDataPath(path), path);
}

TEST_CASE("net simulation entries from a peer cannot name files outside the private cache") {
    const auto root = scratchDirectory("entries");
    RemoveTree cleanup{root};
    const auto cache = utf8(root / "cache");
    const std::vector<std::string> hostile{
        "data/objects/../../x.csv", "data/objects/../escape.csv", "/data/objects/x.csv", "data/objects//x.csv",
        "data/objects/./x.csv", "data\\objects\\x.csv", "C:/data/objects/x.csv", "data/objects/x.csv.",
        "data/objects/con.csv", "data/objects/aux/x.csv", "data/objects/nul.csv", "data/objects/a:b.csv",
        "Data/objects/a.csv", "mods.cfg", std::string("data/objects/x.csv\0y", 20),
        "data/objects/" + std::string(520, 'a') + ".csv"};
    for (const auto& name : hostile) {
        net::SimTransfer client(false, {}, cache);
        const auto cacheRoot = fromUtf8(client.cacheRoot);
        CHECK(client.receive(entryPacket({{name, 3}})).empty());
        CHECK_FALSE_MESSAGE(client.error.empty(), name);
        CHECK_FALSE(client.ready);
        // Nothing was created: not inside the cache, not beside it, and not through the name.
        CHECK(regularFiles(root) == 0);
        CHECK(std::filesystem::is_directory(cacheRoot));
    }
    CHECK_FALSE(std::filesystem::exists(root / "x.csv"));
    CHECK_FALSE(std::filesystem::exists(root / "escape.csv"));
}

TEST_CASE("net simulation entries enforce file size, total size, count and ordering caps") {
    const auto root = scratchDirectory("caps");
    RemoveTree cleanup{root};
    const auto cache = utf8(root);
    const auto rejected = [&](std::vector<std::pair<std::string, std::uint32_t>> entries) {
        net::SimTransfer client(false, {}, cache);
        const auto reply = client.receive(entryPacket(entries));
        return reply.empty() && !client.error.empty() && !client.ready;
    };
    CHECK(rejected({{"data/objects/a.csv", static_cast<std::uint32_t>(save::maxFileBytes) + 1}}));
    CHECK(rejected({{"data/objects/a.csv", 0xffffffffu}}));
    // Three files below the per-file cap whose sum is above the transfer cap.
    CHECK(rejected({{"data/objects/a.csv", 30000000}, {"data/objects/b.csv", 30000000}, {"data/objects/c.csv", 30000000}}));
    CHECK(rejected({{"data/objects/b.csv", 1}, {"data/objects/a.csv", 1}}));      // not strictly ascending
    CHECK(rejected({{"data/objects/a.csv", 1}, {"data/objects/a.csv", 1}}));      // duplicate
    CHECK(rejected({}));                                                          // empty batch
    {
        // Beyond the 128-entry batch bound, as the receiving side reads the declared count.
        auto packet = entryPacket({{"data/objects/a.csv", 1}});
        packet[4] = 200;
        net::SimTransfer client(false, {}, cache);
        CHECK(client.receive(packet).empty());
        CHECK_FALSE(client.error.empty());
    }
    {
        // The control: the same helper produces a packet an honest client answers with a request for the file.
        net::SimTransfer client(false, {}, cache);
        CHECK_FALSE(client.receive(entryPacket({{"data/objects/a.csv", 1}})).empty());
        CHECK(client.error.empty());
    }
    CHECK_THROWS(net::SimTransfer(true, {{"data/objects/con.csv", {1}}}));
    CHECK_THROWS(net::SimTransfer(true, {{"data/objects/x.csv.", {1}}}));
}

TEST_CASE("net simulation cache lives below the requested base and is removed with its owner") {
    const auto root = scratchDirectory("cache");
    RemoveTree cleanup{root};
    std::filesystem::path cacheRoot;
    {
        net::SimTransfer client(false, {}, utf8(root / "user" / "cache"));
        cacheRoot = fromUtf8(client.cacheRoot);
        CHECK(std::filesystem::is_directory(cacheRoot));
        CHECK(cacheRoot.parent_path() == std::filesystem::path(root / "user" / "cache"));
        CHECK(cacheRoot.filename().string().starts_with("mp-" + std::to_string(ownProcessId()) + "-"));
        std::ofstream(cacheRoot / "sentinel.bin", std::ios::binary) << "x";
        CHECK(client.cacheLease);
    }
    CHECK_FALSE(std::filesystem::exists(cacheRoot));
    CHECK(std::filesystem::is_directory(root / "user" / "cache"));
}

TEST_CASE("net simulation cache falls back to the system temp directory when the base is unusable") {
    const auto root = scratchDirectory("fallback");
    RemoveTree cleanup{root};
    const auto blocker = root / "not-a-directory";
    std::ofstream(blocker, std::ios::binary) << "x";
    for (const auto& base : {utf8(blocker / "cache"), std::string{}}) {
        net::SimTransfer client(false, {}, base);
        const auto cacheRoot = fromUtf8(client.cacheRoot);
        CHECK(std::filesystem::is_directory(cacheRoot));
        CHECK(cacheRoot.parent_path().filename() == "mc2-mp-cache");
    }
}

TEST_CASE("net simulation cache removes the trees of dead processes and keeps everything else") {
    const auto root = scratchDirectory("orphans");
    RemoveTree cleanup{root};
    const auto make = [&](const std::string& name) {
        std::filesystem::create_directories(root / name);
        std::ofstream(root / name / "data.bin", std::ios::binary) << "x";
    };
    make("mp-2147483001-1-0");                                       // a process that cannot be running
    make("mp-" + std::to_string(ownProcessId()) + "-1-0");           // this process: a concurrent session of ours
    make("mp-notanumber-1-0");
    make("mp-123");                                                  // not our name shape
    make("user-data");
    net::SimTransfer client(false, {}, utf8(root));
    CHECK_FALSE(std::filesystem::exists(root / "mp-2147483001-1-0"));
    CHECK(std::filesystem::exists(root / ("mp-" + std::to_string(ownProcessId()) + "-1-0")));
    CHECK(std::filesystem::exists(root / "mp-notanumber-1-0"));
    CHECK(std::filesystem::exists(root / "mp-123"));
    CHECK(std::filesystem::exists(root / "user-data"));
    CHECK(std::filesystem::is_directory(fromUtf8(client.cacheRoot)));
}

TEST_CASE("net session honours the typed host address instead of binding every interface") {
    CHECK(net::allInterfacesEndpoint("192.168.1.5:23460") == "0.0.0.0:23460");
    CHECK(net::allInterfacesEndpoint("127.0.0.1:41234") == "0.0.0.0:41234");
    CHECK(net::allInterfacesEndpoint("41234") == "0.0.0.0:23460");
    CHECK(net::allInterfacesEndpoint("host:") == "0.0.0.0:23460");
    CHECK(net::allInterfacesEndpoint("1.2.3.4:abc") == "0.0.0.0:23460");
    CHECK(net::allInterfacesEndpoint("1.2.3.4:123456") == "0.0.0.0:23460");
    CHECK(net::allInterfacesEndpoint("") == "0.0.0.0:23460");

    const net::Identity identity{{}, {}, "mc2_01", 7};
    {
        net::Session loopback;
        CHECK(loopback.localEndpoint().empty());
        loopback.open(true, loopbackEndpoint(23492), identity);
        CHECK(loopback.localEndpoint() == loopbackEndpoint(23492));
    }
    // The all-interfaces mapping is covered by the allInterfacesEndpoint CHECKs above; binding 0.0.0.0 here would trigger a Windows Firewall prompt.
    {
        net::Session joining;
        joining.open(false, loopbackEndpoint(23494), identity);
        CHECK(joining.localEndpoint().empty());
    }
    {
        net::Session byName;   // a guest may type a name; a host may not
        CHECK_NOTHROW(byName.open(false, "localhost:23494", identity));
        net::Session host;
        CHECK_THROWS(host.open(true, "localhost:23494", identity));
    }
    net::Session invalid;
    CHECK_THROWS(invalid.open(false, "0.0.0.0:23495", identity));
}

TEST_CASE("net LAN address listing is numeric, non-loopback, repeatable and leaves ENet alone") {
    REQUIRE(enet_initialize() == 0);
    ENetAddress local{};
    REQUIRE(enet_address_set_host_ip(&local, "127.0.0.1") == 0);
    local.port = 0;   // a bound socket: servicing an unbound one fails on Windows regardless of the listing
    ENetHost* host = enet_host_create(&local, 1, 1, 0, 0);
    REQUIRE(host);
    const auto first = net::lanAddresses();
    const auto second = net::lanAddresses();
    CHECK(first == second);
    for (const auto& address : first) {
        ENetAddress parsed{};
        CHECK_MESSAGE(enet_address_set_host_ip(&parsed, address.c_str()) == 0, address);
        CHECK_MESSAGE(address.rfind("127.", 0) != 0, address);
    }
    ENetEvent event{};
    CHECK(enet_host_service(host, &event, 0) == 0);   // the transport is still serviceable after the listing
    enet_host_destroy(host);
    enet_deinitialize();
}

TEST_CASE("net session mounts received simulation data once and only after it is published ready") {
    struct Cleanup { ~Cleanup() { vfs::clearMatchData(); } } cleanup;
    net::Session host, client;
    net::Identity a{net::simCodeHash(), {}, "mc2_01", 12345};
    a.syncData = true;
    const net::SimFiles source{{"data/objects/compbas.csv", save::Bytes(2048, 42)},
        {"data/missions/a.fit", {17}}, {"data/missions/empty.abl", {}}};
    a.content = net::simDataHash(source);
    auto b = a; b.content[0] ^= 1;
    host.open(true, loopbackEndpoint(23496), a, source);
    client.open(false, loopbackEndpoint(23496), b, {{"data/objects/compbas.csv", {9}},
        {"data/missions/a.fit", {17}}, {"data/missions/empty.abl", {}}});
    CHECK_THROWS(client.matchFiles());                // nothing transferred yet
    CHECK_THROWS(client.mountMatchData());
    REQUIRE(until([&] { return host.dataReady() && client.dataReady(); }, [&] { host.pump(); client.pump(); }, 10000));
    const auto first = client.mountMatchData();
    CHECK(first == net::simDataHash(source));
    CHECK(client.mountMatchData() == first);          // a second mount keeps the data and the digest
    CHECK(vfs::matchDataActive());
    File file;
    REQUIRE(file.open("data/objects/compbas.csv") == 0);
    unsigned char byte = 0;
    REQUIRE(file.read(&byte, 1) == 1);
    CHECK(byte == 42);
    const auto same = vfs::openRead("data/missions/a.fit", nullptr, false);
    REQUIRE(same.pakBytes);
    CHECK(*same.pakBytes == save::Bytes{17});
    const auto empty = vfs::openRead("data/missions/empty.abl", nullptr, false);
    REQUIRE(empty.pakBytes);
    CHECK(empty.pakBytes->empty());
    CHECK_THROWS(client.matchFiles());                // the files moved into the VFS snapshot
}

TEST_CASE("vfs disk-backed match cache probes without descriptors and reads from a non-ANSI cache root") {
    struct Cleanup { ~Cleanup() { vfs::clearMatchData(); } } cleanup;
    const auto base = scratchDirectory("vfs");
    RemoveTree tree{base};
    // U+4E2D and U+00FC are outside the ANSI code page of most Windows installs: the root must travel as UTF-8.
    const auto root = base / std::filesystem::path(std::u8string(u8"cache-中-ü"));
    std::filesystem::create_directories(root / "data" / "objects");
    {
        std::ofstream out(root / "data" / "objects" / "compbas.csv", std::ios::binary);
        out.put(static_cast<char>(42));
    }
    vfs::setMatchData({{"data/objects/compbas.csv", {42}}}, net::simDataPath, nullptr, utf8(root));

    // More probes than a process has descriptors: a probe that kept its fd open would start failing.
    for (unsigned i = 0; i < 2000; ++i) {
        const auto probe = vfs::openRead("data/objects/compbas.csv", nullptr, true);
        REQUIRE(probe.layer == "match-cache");
        REQUIRE(probe.fd == -1);
        REQUIRE(probe.pakBytes.has_value());
    }
    CHECK(fileExists("data/objects/compbas.csv") != 0);
    CHECK(fileExists("data/objects/missing.csv") == 0);
    CHECK(vfs::contentDigest("data/objects/compbas.csv") != 0);
    File file;
    REQUIRE(file.open("data/objects/compbas.csv") == 0);
    unsigned char byte = 0;
    REQUIRE(file.read(&byte, 1) == 1);
    CHECK(byte == 42);
    const auto listing = vfs::enumerate("data/objects", ".csv");
    REQUIRE(listing.size() == 1);
    CHECK(listing.front().mountName == "match-cache");
    CHECK_FALSE(listing.front().physicalPath.empty());
}

TEST_CASE("vfs enumerate lists the same keys that lookup resolves for local-only assets") {
    struct Cleanup { ~Cleanup() { vfs::clearMatchData(); } } cleanup;
    // data/tgl models are local-only: the peer's bytes are checked by hash and the local file is what loads.
    vfs::setMatchData({{"data/tgl/madcat.glb", {44}}, {"data/objects/a.csv", {1}}}, net::simDataPath, net::localSimAsset);
    const auto models = vfs::enumerate("data/tgl", ".glb");
    for (const auto& entry : models) CHECK(entry.mountName != "match-cache");
    CHECK(models.size() == (vfs::lookup("data/tgl/madcat.glb") ? 1u : 0u));
    const auto sim = vfs::enumerate("data/objects", ".csv");
    REQUIRE(sim.size() == 1);
    CHECK(sim.front().key == "data/objects/a.csv");
    CHECK(sim.front().mountName == "match-cache");
    CHECK(sim.front().physicalPath.empty());      // in-memory cache: bytes, not a file
}

TEST_CASE("net bare --host listens on every interface and --join still needs an address") {
    CHECK(net::endpointArgument(true, "10.1.2.3:4000") == "10.1.2.3:4000");
    CHECK(net::endpointArgument(true, std::nullopt) == "0.0.0.0:23460");
    CHECK(net::endpointArgument(false, "10.1.2.3:4000") == "10.1.2.3:4000");
    CHECK_THROWS(net::endpointArgument(false, std::nullopt));
}

TEST_CASE("net session mount of a tampered client cache throws and stays unmounted") {
    const auto root = scratchDirectory("session-tamper");
    RemoveTree removeRoot{root};
    struct Cleanup { ~Cleanup() { vfs::clearMatchData(); } } cleanup;
    net::Session host, client;
    net::Identity a{net::simCodeHash(), {}, "mc2_01", 12345};
    a.syncData = true;
    const net::SimFiles source{{"data/objects/compbas.csv", save::Bytes(2048, 42)}};
    a.content = net::simDataHash(source);
    auto b = a; b.content[0] ^= 1;
    host.open(true, loopbackEndpoint(23497), a, source);
    client.open(false, loopbackEndpoint(23497), b, {{"data/objects/compbas.csv", {9}}}, utf8(root / "cache"));
    REQUIRE(until([&] { return host.dataReady() && client.dataReady(); }, [&] { host.pump(); client.pump(); }, 10000));
    std::filesystem::path cached;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
        if (entry.is_regular_file() && entry.path().filename() == "compbas.csv") cached = entry.path();
    REQUIRE_FALSE(cached.empty());
    { std::ofstream out(cached, std::ios::binary | std::ios::app); out.put('x'); } // path-audit: test tamper of the private cache
    CHECK_THROWS(client.mountMatchData());
    CHECK_FALSE(vfs::matchDataActive());
    CHECK_THROWS(client.mountMatchData());   // still refused, never half-mounted
    CHECK_FALSE(vfs::matchDataActive());
}

TEST_CASE("net session VFS open refuses a cache file changed after the mount") {
    const auto root = scratchDirectory("session-open-tamper");
    RemoveTree removeRoot{root};
    struct Cleanup { ~Cleanup() { vfs::clearMatchData(); } } cleanup;
    net::Session host, client;
    net::Identity a{net::simCodeHash(), {}, "mc2_01", 12345};
    a.syncData = true;
    const net::SimFiles source{{"data/objects/compbas.csv", save::Bytes(2048, 42)}};
    a.content = net::simDataHash(source);
    auto b = a; b.content[0] ^= 1;
    host.open(true, loopbackEndpoint(23498), a, source);
    client.open(false, loopbackEndpoint(23498), b, {{"data/objects/compbas.csv", {9}}}, utf8(root / "cache"));
    REQUIRE(until([&] { return host.dataReady() && client.dataReady(); }, [&] { host.pump(); client.pump(); }, 10000));
    REQUIRE_NOTHROW(client.mountMatchData());
    {   // an untouched file opens
        File file;
        REQUIRE(file.open("data/objects/compbas.csv") == 0);
        unsigned char byte = 0;
        REQUIRE(file.read(&byte, 1) == 1);
        CHECK(byte == 42);
    }
    std::filesystem::path cached;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
        if (entry.is_regular_file() && entry.path().filename() == "compbas.csv") cached = entry.path();
    REQUIRE_FALSE(cached.empty());
    { std::ofstream out(cached, std::ios::binary | std::ios::app); out.put('x'); } // path-audit: test tamper of the private cache
    File tampered;
    CHECK(tampered.open("data/objects/compbas.csv") != 0);   // the open itself refuses; the digest is not only checked at mount
}

TEST_CASE("net cached simulation files are re-verified when they are read back") {
    net::SimFiles source{{"data/objects/compbas.csv", save::Bytes(150000, 7)}, {"data/missions/mc2_01.fit", {1, 2}}};
    net::SimTransfer host(true, source), client(false, {});
    auto packet = host.begin();
    unsigned exchanges = 0;
    while (!host.ready && exchanges++ < 100) {
        REQUIRE_FALSE(packet.empty());
        auto reply = client.receive(packet);
        REQUIRE(client.error.empty());
        packet = reply.empty() ? host.stream() : host.receive(reply);
        REQUIRE(host.error.empty());
    }
    REQUIRE(client.ready);
    CHECK(client.readFiles() == source);
    const auto path = std::filesystem::path(client.cacheRoot) / "data/objects/compbas.csv";
    {
        std::fstream out(path, std::ios::in | std::ios::out | std::ios::binary);
        out.seekp(100); out.put(static_cast<char>(8));   // same size, one byte changed after verification
    }
    CHECK_THROWS(client.readFiles());
}

TEST_CASE("net 1183 a mount of more than 8192 files fits, one over the new limit does not") {
    net::SimFiles many;
    for (std::size_t i = 0; i < net::maxSimFiles; ++i) many.emplace("data/objects/f" + std::to_string(i) + ".csv", save::Bytes{1});
    CHECK_NOTHROW(net::SimTransfer(true, many));
    many.emplace("data/objects/z.csv", save::Bytes{1});
    CHECK_THROWS(net::SimTransfer(true, many));
}

TEST_CASE("net 1183 different local model mods say so in a sentence, not a raw file name") {
    const std::string path = "data/tgl/mod.tgl";
    net::SimTransfer host(true, {{path, {1}}}), client(false, {{path, {2}}});
    auto packet = host.begin();
    for (unsigned i = 0; i < 40 && client.error.empty() && !host.ready; ++i) { auto r = client.receive(packet); packet = r.empty() ? host.stream() : host.receive(r); }
    CHECK(client.error.find("different model or animation mods") != std::string::npos);
}

TEST_CASE("net 1784 a resumed link takes only records of the same partner: wrong key, wrong nonce, replay and old generation change nothing") {
    CHECK(net::testResumeChannel());
}

TEST_CASE("net 1784 the outage clock: 4 s silence is a loss, 60 s from the first loss is the end, and a recovery gives them back") {
    CHECK(net::testResumeClock());
}

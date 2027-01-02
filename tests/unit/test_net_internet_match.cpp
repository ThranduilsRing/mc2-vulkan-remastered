// Trigger paths: code/net/internet_match.*.
#include "doctest.h"
#include "net/internet_match.h"
#include "net/internet_check.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace mc2::net;

namespace {
struct FakeService : InternetService {
    std::vector<LobbyEvent> events;
    std::vector<LobbyHostRequest> hosts;
    std::vector<LobbyJoinRequest> joins;
    std::vector<LobbyRelayRequest> relays;
    int lists = 0, closes = 0, cancels = 0, relayCancels = 0;
    void relay(const LobbyRelayRequest& r) override { relays.push_back(r); }
    void cancelRelay() override { ++relayCancels; }
    void list(std::uint32_t) override { ++lists; }
    void host(const LobbyHostRequest& r) override { hosts.push_back(r); }
    void join(const LobbyJoinRequest& r) override { joins.push_back(r); }
    void closeHosted() override { ++closes; }
    void cancel() override { ++cancels; }
    std::vector<LobbyEvent> poll() override { return std::exchange(events, {}); }
    bool busy() const override { return false; }
    int calls() const { return static_cast<int>(hosts.size() + joins.size()) + lists + closes + cancels; }
};
struct FakeNat : InternetNat {
    bool open = true, peer = true, preparing = false;
    bool opening() override { return preparing; }
    Session::NatReport report;
    Session::MeetingReport meeting;
    std::vector<std::pair<std::uint64_t, std::vector<std::string>>> meets;
    std::vector<std::pair<std::uint64_t, std::vector<std::string>>> relayMeets;
    std::vector<std::string> credentials, offers;
    struct LobbyCall { bool host = false; std::string mission, name; };
    std::vector<LobbyCall> lobbies;
    void openLobby(bool host, std::string_view mission, std::string_view name) override {
        lobbies.push_back({host, std::string(mission), std::string(name)});
    }
    int starts = 0, cancels = 0;
    void meetWithRelay(std::uint64_t n, std::vector<std::string> p) override { relayMeets.emplace_back(n, std::move(p)); meeting.state = Meeting::State::Probing; meeting.active = true; }
    void configureRelay(TurnCredentials c, std::string_view offer) override { if (!c.username.empty()) credentials.push_back(c.username); if (!offer.empty()) offers.emplace_back(offer); }
    bool ready() override { return open; }
    std::uint16_t localPort() override { return 23460; }
    bool peerPresent() override { return peer; }
    void natStart() override { ++starts; }
    Session::NatReport natReport() override { return report; }
    void meet(std::uint64_t n, std::vector<std::string> p) override { meets.emplace_back(n, std::move(p)); meeting.state = Meeting::State::Probing; meeting.active = true; }
    Session::MeetingReport meetingReport() override { return meeting; }
    void natCancel() override { ++cancels; }
    int calls() const { return static_cast<int>(meets.size()) + starts + cancels; }
};
LobbyEvent hosted(const std::string& code) { LobbyEvent e; e.kind = LobbyEvent::Kind::Hosted; e.hosted = {"id1", code, "tok", 25}; return e; }
LobbyEvent guests(const std::string& guest, const std::string& address) {
    LobbyEvent e; e.kind = LobbyEvent::Kind::Guests; e.guests.push_back({guest, address, {"10.0.0.7:5000"}}); return e;
}
LobbyEvent joined(const std::string& guest) {
    LobbyEvent e; e.kind = LobbyEvent::Kind::Joined; e.joined = {guest, "203.0.113.9:4000", {"192.168.1.9:4000"}}; return e;
}
LobbyEvent error(const std::string& code) { LobbyEvent e; e.errorCode = code; return e; }
LobbyEvent listError(const std::string& code) { auto e = error(code); e.kind = LobbyEvent::Kind::ListError; return e; }
InternetMatch::Setup setup() {
    InternetMatch::Setup s;
    s.proto = 13; s.build = "0123456789abcdef"; s.mods = "fedcba9876543210"; s.name = "Joe"; s.mission = "mc2_01"; s.title = "First";
    return s;
}
const char* g1 = "00000000000000a1";
const char* g2 = "00000000000000a2";
struct Rig {
    FakeService service; FakeNat nat; InternetMatch match{service, nat};
    std::uint32_t now = 1000;
    Rig() { nat.report.stunDone = true; nat.report.publicEndpoint = "203.0.113.5:40000"; }
    void step(int n = 1) { for (int i = 0; i < n; ++i) { match.step(now); now += 100; } }
    void hostToWaiting() {
        match.startHost(setup(), now);
        step(3);
        service.events.push_back(hosted("K7QF2M"));
        step();
    }
};
}

TEST_CASE("internet match: host path to a reached meeting") {
    Rig r;
    r.nat.report.router = PortBackend::State::Open;
    r.nat.report.routerPort = 51000;   // a VPN on this PC: the home router's port is not the one at the public address
    r.nat.report.home = {"192.168.1.5:40000"};
    r.hostToWaiting();
    REQUIRE(r.service.hosts.size() == 1);
    CHECK(r.service.hosts[0].local == std::vector<std::string>{"192.168.1.5:40000"});
    CHECK(r.service.hosts[0].udp == "203.0.113.5:40000");
    CHECK(r.service.hosts[0].port == 40000);
    CHECK(r.service.hosts[0].isPrivate);
    CHECK(r.match.phase() == InternetMatch::Phase::Waiting);
    CHECK(r.match.code() == "K7Q-F2M");
    r.service.events.push_back(guests(g1, "203.0.113.9:4000"));
    r.step(2);
    REQUIRE(r.nat.meets.size() == 1);
    CHECK(r.nat.meets[0].first == 0xa1);
    CHECK(r.nat.meets[0].second == std::vector<std::string>{"203.0.113.9:4000"});
    r.service.events.push_back(guests(g1, "203.0.113.9:4000"));   // the service sends a guest again: no second meeting
    r.nat.meeting.state = Meeting::State::Reached;
    r.step(2);
    CHECK(r.match.phase() == InternetMatch::Phase::Connected);
    CHECK(r.nat.meets.size() == 1);
    CHECK(r.service.closes == 1);
}
TEST_CASE("internet match: a home address this PC has itself is never tried") {
    Rig r;
    r.nat.report.home = {"192.168.56.1:40000"};
    r.hostToWaiting();
    LobbyEvent e;
    e.kind = LobbyEvent::Kind::Guests;
    e.guests.push_back({g1, "203.0.113.5:4000", {"192.168.56.1:40000", "192.168.1.9:4000"}});   // the same public address as this PC
    r.service.events.push_back(e);
    r.step(2);
    REQUIRE(r.nat.meets.size() == 1);
    CHECK(r.nat.meets[0].second == std::vector<std::string>{"192.168.1.9:4000", "203.0.113.5:4000"});
}
TEST_CASE("internet match: a reached guest must connect, a transfer can take longer") {
    Rig r;
    r.hostToWaiting();
    r.service.events.push_back(guests(g1, "203.0.113.9:4000"));
    r.step();
    r.nat.meeting.state = Meeting::State::Reached;
    r.step();
    CHECK(r.match.code().empty());
    r.now += Meeting::limitMs;
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Connected);
    r.nat.peer = false;
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Failed);
    CHECK(r.match.error().find("HOST GAME") != std::string::npos);
    CHECK(r.nat.cancels == 1);
    CHECK(r.service.closes == 1);
}
TEST_CASE("internet match: the router's own port is listed when it picks a port per destination, or when no STUN answer came") {
    for (const bool answered : {true, false}) {
        Rig r;
        r.nat.report.router = PortBackend::State::Open;
        r.nat.report.routerPort = 51000;
        r.nat.report.symmetric = answered;
        if (!answered) r.nat.report.publicEndpoint.clear();
        r.hostToWaiting();
        CHECK(r.service.hosts.at(0).port == 51000);
    }
}
TEST_CASE("internet match: one STUN answer beats a direct port at the deadline") {
    Rig r;
    r.nat.report.stunDone = false;
    r.nat.report.router = PortBackend::State::Direct;
    r.nat.report.routerPort = 23460;
    r.match.startHost(setup(), r.now);
    r.step(3);
    CHECK(r.service.hosts.empty());
    r.now += InternetMatch::publicPortWaitMs;
    r.step();
    CHECK(r.service.hosts.at(0).port == 40000);
}
TEST_CASE("internet match: a late DNS answer can be probed alone and cancel drops queued replies") {
    NatAgent nat;
    const auto peer = *parseEndpoint("203.0.113.9:4000");
    nat.startStun({}, {}, 0, 1);
    CHECK(nat.step(0).empty());
    nat.setStunServer(1, peer, 0);
    auto packets = nat.step(300);
    REQUIRE(packets.size() == 1);
    CHECK(packets.front().to == peer);
    nat.startMeeting(7, {peer}, 400);
    packets = nat.step(400);
    REQUIRE(packets.size() == 1);
    NatAgent other;
    other.startMeeting(7, {peer}, 400);
    CHECK(nat.onPacket(peer, other.step(400).at(0).bytes));
    REQUIRE(nat.meeting()->reached());
    nat.cancel();
    CHECK_FALSE(nat.meeting());
    CHECK_FALSE(nat.stun());
    CHECK(nat.step(1000).empty());
}
TEST_CASE("internet match: public port from STUN, or after 3 s none is an error") {
    Rig r;
    r.match.startHost(setup(), r.now);
    r.step(3);
    CHECK(r.service.hosts.at(0).port == 40000);
    Rig q;
    q.nat.report = {};   // no answer from any server
    q.match.startHost(setup(), q.now);
    q.step(5);
    CHECK(q.match.phase() == InternetMatch::Phase::Finding);
    q.step(30);
    CHECK(q.match.phase() == InternetMatch::Phase::Failed);
    CHECK(q.service.hosts.empty());
    CHECK(q.nat.cancels == 1);
}
TEST_CASE("internet match: guest by code meets the host's address and local ones first") {
    Rig r;
    r.nat.report.publicEndpoint = "203.0.113.9:40000";
    r.nat.report.home = {"192.168.1.5:40000"};
    auto s = setup(); s.code = "K7QF2M";
    r.match.startGuest(s, r.now);
    r.step(3);
    REQUIRE(r.service.joins.size() == 1);
    CHECK(r.service.joins[0].code == "K7QF2M");
    CHECK(r.service.joins[0].port == 40000);
    CHECK(r.service.joins[0].local == std::vector<std::string>{"192.168.1.5:40000"});
    CHECK(r.service.joins[0].udp == "203.0.113.9:40000");
    r.service.events.push_back(joined(g1));
    r.step();
    REQUIRE(r.nat.meets.size() == 1);
    CHECK(r.nat.meets[0].first == 0xa1);
    CHECK(r.nat.meets[0].second == std::vector<std::string>{"192.168.1.9:4000", "203.0.113.9:4000"});
    r.nat.meeting.state = Meeting::State::Reached;
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Connected);
}
TEST_CASE("internet match: wrong version, lost service and a failed meeting of a guest end with a plain sentence") {
    Rig r;
    auto s = setup(); s.id = "id1";
    r.match.startGuest(s, r.now);
    r.step(3);
    r.service.events.push_back(error("old_version"));
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Failed);
    CHECK(r.match.error().find("newest version") != std::string::npos);
    Rig q;   // the service is lost while registering
    q.match.startHost(setup(), q.now);
    q.step(3);
    q.service.events.push_back(error("network"));
    q.step();
    CHECK(q.match.phase() == InternetMatch::Phase::Failed);
    Rig m;   // a guest whose meeting fails: reason plus the home network hint
    m.match.startGuest(s, m.now);
    m.step(3);
    m.service.events.push_back(joined(g1));
    m.step();
    m.nat.meeting.state = Meeting::State::Failed;
    m.nat.meeting.reason = "No answer from the other PC.";
    m.step();
    CHECK(m.match.phase() == InternetMatch::Phase::Failed);
    CHECK(m.match.error() == "No answer from the other PC. Try the home network button when both PCs are in the same house.");
}
TEST_CASE("internet match: a host loses the service while waiting, then the service forgets the game") {
    Rig r;
    r.hostToWaiting();
    r.service.events.push_back(error("network"));
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Waiting);   // the home network and typed addresses do not need the service
    CHECK_FALSE(r.match.notice().empty());
    LobbyEvent renewed; renewed.kind = LobbyEvent::Kind::Guests;
    r.service.events.push_back(renewed);
    r.step();
    CHECK(r.match.notice().empty());   // an empty renewal clears the warning
    LobbyEvent reopening; reopening.kind = LobbyEvent::Kind::Reopening;
    r.service.events.push_back(reopening);
    r.step();
    CHECK(r.match.code().empty());
    r.service.events.push_back(hosted("ABCDEF"));
    r.step();
    CHECK(r.match.code() == "ABC-DEF");
    CHECK(r.match.notice().find("started your game again") != std::string::npos);
}
TEST_CASE("internet match: a failed replacement loses the old code and explains the error") {
    Rig r;
    r.hostToWaiting();
    LobbyEvent reopening; reopening.kind = LobbyEvent::Kind::Reopening;
    r.service.events.push_back(reopening);
    r.service.events.push_back(error("too_many"));
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Failed);
    CHECK(r.match.code().empty());
    CHECK(r.match.error().find("Too many") != std::string::npos);
}
TEST_CASE("internet match: a failed meeting leaves the host waiting for the next guest") {
    Rig r;
    r.hostToWaiting();
    r.service.events.push_back(guests(g1, "203.0.113.9:4000"));
    r.step(2);
    r.service.events.push_back(guests(g2, "198.51.100.2:4001"));   // comes while the first meeting runs: waits its turn
    r.step();
    CHECK(r.nat.meets.size() == 1);
    r.nat.meeting.state = Meeting::State::Failed;
    r.nat.meeting.reason = "No answer from the other PC.";
    r.step();
    CHECK(r.match.meetingsFailed() == 1);
    CHECK(r.match.notice().find("home network") != std::string::npos);
    r.step(2);
    REQUIRE(r.nat.meets.size() == 2);
    CHECK(r.nat.meets[1].first == 0xa2);
    r.nat.meeting.state = Meeting::State::Reached;
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Connected);
    CHECK(r.service.closes == 1);
}
TEST_CASE("internet match: a code closed during a meeting that then fails ends the host, it does not go back to waiting") {
    Rig r;
    r.hostToWaiting();
    r.service.events.push_back(guests(g1, "203.0.113.9:4000"));
    r.step(2);
    LobbyEvent closed; closed.kind = LobbyEvent::Kind::Closed;
    r.service.events.push_back(closed);
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Meeting);
    r.nat.meeting.state = Meeting::State::Failed;
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Failed);
    CHECK(r.match.error().find("closed") != std::string::npos);
}
TEST_CASE("internet match: list errors show, Closed ends a waiting host, passing errors do not") {
    Rig l;   // a list error with no match running
    l.match.setListing(true, 13, l.now);
    l.step();
    l.service.events.push_back(listError("too_many"));
    l.step();
    CHECK(l.match.phase() == InternetMatch::Phase::Idle);
    CHECK(l.match.listError().find("Too many") != std::string::npos);
    l.service.events.push_back(listError("no_service"));   // not a failed match either
    l.step();
    CHECK(l.match.phase() == InternetMatch::Phase::Idle);
    CHECK(l.match.listError().find("does not answer") != std::string::npos);
    Rig c;   // the service ends the wait
    c.hostToWaiting();
    LobbyEvent closed; closed.kind = LobbyEvent::Kind::Closed;
    c.service.events.push_back(closed);
    c.step();
    CHECK(c.match.phase() == InternetMatch::Phase::Failed);
    CHECK(c.match.code().empty());
    CHECK(c.match.error().find("closed") != std::string::npos);
    Rig p;   // a rate limit or a bad answer while waiting passes
    p.hostToWaiting();
    p.service.events.push_back(error("too_many"));
    p.step();
    p.service.events.push_back(error("bad_response"));
    p.step();
    CHECK(p.match.phase() == InternetMatch::Phase::Waiting);
    CHECK_FALSE(p.match.notice().empty());
}
TEST_CASE("internet match: a reached meeting leaves the session's nat alone, also at cancel and abandon") {
    Rig r;
    r.hostToWaiting();
    r.service.events.push_back(guests(g1, "203.0.113.9:4000"));
    r.step(2);
    r.nat.meeting.state = Meeting::State::Reached;
    r.step();
    REQUIRE(r.match.phase() == InternetMatch::Phase::Connected);
    r.match.cancel();   // the lobby start closes the page's match
    CHECK(r.nat.cancels == 0);
    Rig a;   // a destructor at process end: abandon never calls nat, even before the meeting
    a.hostToWaiting();
    a.match.abandon();
    CHECK(a.nat.cancels == 0);
    CHECK(a.service.closes == 1);
    CHECK(a.match.phase() == InternetMatch::Phase::Idle);
}
TEST_CASE("internet match: cancel at every step stops everything and nothing is sent afterwards") {
    for (int stop = 0; stop <= 8; ++stop) {
        Rig r;
        r.match.startHost(setup(), r.now);
        for (int i = 0; i < stop; ++i) {
            if (i == 3) r.service.events.push_back(hosted("K7QF2M"));
            if (i == 5) r.service.events.push_back(guests(g1, "203.0.113.9:4000"));
            r.step();
        }
        r.match.cancel();
        CHECK(r.match.phase() == InternetMatch::Phase::Idle);
        const int closes = r.service.closes, calls = r.service.calls(), natCalls = r.nat.calls();
        CHECK(closes == (r.service.hosts.empty() ? 0 : 1));   // a game being registered is closed too
        r.service.events.push_back(hosted("ZZZZZZ"));
        r.service.events.push_back(guests(g2, "198.51.100.2:4001"));
        r.nat.meeting.state = Meeting::State::Reached;
        r.step(5);
        r.match.cancel();
        CHECK(r.service.calls() == calls);
        CHECK(r.nat.calls() == natCalls);
    }
    Rig g;   // a guest, at the join and in the meeting
    auto s = setup(); s.code = "K7QF2M";
    g.match.startGuest(s, g.now);
    g.step(3);
    g.match.cancel();
    CHECK(g.service.cancels >= 1);
    CHECK(g.nat.cancels == 1);
}
TEST_CASE("internet match: selection follows the game across refresh and clears on loss or error") {
    Rig r;
    r.match.setListing(true, 13, r.now);
    LobbyEvent e; e.kind = LobbyEvent::Kind::Games;
    e.games = {{"a", "A##B"}, {"b", "B"}};
    r.service.events.push_back(e);
    r.step();
    r.match.pick("a");
    std::swap(e.games[0], e.games[1]);
    r.service.events.push_back(e);
    r.step();
    REQUIRE(r.match.picked());
    CHECK(r.match.picked()->name == "A##B");
    e.games.pop_back();
    r.service.events.push_back(e);
    r.step();
    CHECK_FALSE(r.match.picked());
    r.match.pick("b");
    r.service.events.push_back(listError("timeout"));
    r.step();
    CHECK(r.match.games().empty());
    CHECK_FALSE(r.match.picked());
    r.match.cancel();
    CHECK(r.service.cancels == 1);
}
TEST_CASE("internet match: a late list timeout cannot end a join") {
    Rig r;
    r.match.setListing(true, 13, r.now);
    r.step();
    auto s = setup(); s.id = "a";
    r.match.startGuest(s, r.now);
    r.step(3);
    CHECK(r.service.cancels == 1);
    r.service.events.push_back(listError("timeout"));
    r.service.events.push_back(joined(g1));
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Meeting);
    CHECK(r.nat.meets.at(0).second == std::vector<std::string>{"203.0.113.9:4000"});
}
TEST_CASE("internet match: list refresh, game state, player name") {
    Rig r;
    r.match.setListing(true, 13, r.now);
    r.step();
    CHECK(r.service.lists == 1);
    r.step(50);   // 5 s
    CHECK(r.service.lists == 1);
    r.step(60);   // past 10 s
    CHECK(r.service.lists == 2);
    r.match.refreshList();
    r.step();
    CHECK(r.service.lists == 3);
    r.match.setListing(false, 13, r.now);
    r.step(200);
    CHECK(r.service.lists == 3);
    LobbyGame game; game.build = "0123456789abcdef"; game.mods = "fedcba9876543210";
    CHECK(gameState(game, "0123456789abcdef", "fedcba9876543210") == GameState::Same);
    CHECK(gameState(game, "0123456789abcdef", "0000000000000000") == GameState::OtherMods);
    CHECK(gameState(game, "1111111111111111", "fedcba9876543210") == GameState::OtherVersion);
    CHECK(internetPlayerName("") == "Player");
    CHECK(internetPlayerName(std::string(40, 'x')).size() == 24);
    std::uint64_t n = 0;
    CHECK(meetingNumber("00000000000000FF", n)); CHECK(n == 255);
    CHECK_FALSE(meetingNumber("xyz", n));
}
TEST_CASE("internet match: a waiting host lists the game anew only when neither the router nor a fresh answer shows its port") {
    Rig r;
    r.nat.report.routerPort = 51000;
    r.nat.report.router = PortBackend::State::Open;
    r.hostToWaiting();
    r.now += InternetMatch::portRefreshMs;
    r.step();
    CHECK(r.service.hosts.size() == 1);   // same port: nothing changes
    r.nat.report.routerPort = 51777;
    r.nat.report.publicEndpoint = "203.0.113.5:51777";
    r.now += InternetMatch::portRefreshMs;
    r.step();
    REQUIRE(r.service.hosts.size() == 2);
    CHECK(r.service.hosts[1].port == 51777);
    CHECK(r.service.closes == 1);
    CHECK(r.match.code().empty());
    r.service.events.push_back(hosted("ABCDEF"));
    r.step();
    CHECK(r.match.code() == "ABC-DEF");
    CHECK(r.match.notice().find("port changed") != std::string::npos);
    CHECK(r.match.phase() == InternetMatch::Phase::Waiting);
}
TEST_CASE("internet match: a new public IP with the same port changes both listing and home match") {
    Rig r;
    r.hostToWaiting();
    r.nat.report.publicEndpoint = "203.0.113.9:40000";
    r.now += InternetMatch::portRefreshMs;
    r.step();
    REQUIRE(r.service.hosts.size() == 2);
    CHECK(r.service.hosts.back().udp == r.nat.report.publicEndpoint);
    r.service.events = {hosted("ABCDEF"), guests(g1, "203.0.113.9:4000")};
    r.step();
    REQUIRE(r.nat.meets.size() == 1);
    CHECK(r.nat.meets.front().second.front() == "10.0.0.7:5000");
}

TEST_CASE("internet match: a host cancelled while it lists the game anew still closes it") {
    Rig r;
    r.nat.report.routerPort = 51000;
    r.nat.report.router = PortBackend::State::Open;
    r.hostToWaiting();
    r.nat.report.routerPort = 51777;
    r.nat.report.publicEndpoint = "203.0.113.5:51777";
    r.now += InternetMatch::portRefreshMs;
    r.step();
    REQUIRE(r.service.hosts.size() == 2);
    CHECK(r.service.closes == 1);   // the old listing; the new request is not answered yet
    r.match.cancel();
    CHECK(r.service.closes == 2);
    CHECK(r.service.cancels == 0);
}
TEST_CASE("internet match: a slow router that opens a port later does not replace a code that still works") {
    Rig r;
    r.nat.report.router = PortBackend::State::Pending;
    r.match.startHost(setup(), r.now);
    r.step(2);
    r.now += InternetMatch::publicPortWaitMs;
    r.step();
    REQUIRE(r.service.hosts.size() == 1);
    CHECK(r.service.hosts[0].port == 40000);
    r.service.events.push_back(hosted("K7QF2M"));
    r.step();
    r.nat.report.router = PortBackend::State::Open;
    r.nat.report.routerPort = 51000;
    r.now += InternetMatch::portRefreshMs;
    r.step();
    CHECK(r.service.hosts.size() == 1);
    CHECK(r.service.closes == 0);
    CHECK(r.match.code() == "K7Q-F2M");
    r.nat.report.publicEndpoint.clear();   // a question nobody answered says nothing about the listed port
    r.now += InternetMatch::portRefreshMs;
    r.step();
    CHECK(r.service.hosts.size() == 1);
    CHECK(r.match.code() == "K7Q-F2M");
}

namespace {
const std::string gameId = "00000000000000b1", ticket(32, 'c');
LobbyEvent relayAnswer(bool again, bool off = false, const std::string& user = {}, const std::string& offer = {}, bool published = false) {
    LobbyEvent e; e.kind = LobbyEvent::Kind::Relay;
    e.relay.guest = g1; e.relay.again = again; e.relay.unavailable = off; e.relay.username = user; e.relay.credential = user.empty() ? "" : "pw"; e.relay.offer = offer; e.relay.published = published;
    return e;
}
LobbyEvent relayGuest() { auto e = guests(g1, "203.0.113.9:4000"); e.guests[0].gameId = gameId; e.guests[0].relayTicket = ticket; return e; }
void joinWithRelay(Rig& r) {
    InternetMatch::Setup s = setup(); s.id = "g9";
    r.match.startGuest(s, r.now);
    r.step(3);
    auto e = joined(g1); e.joined.gameId = gameId; e.joined.relayTicket = ticket;
    r.service.events.push_back(e);
    r.step();
}
}

TEST_CASE("internet match: a partner without relay:1 meets directly as before; direct that works never asks the service") {
    Rig r;
    r.hostToWaiting();
    r.service.events.push_back(guests(g1, "203.0.113.9:4000"));   // no ticket: an older partner
    r.step(2);
    CHECK(r.nat.meets.size() == 1); CHECK(r.nat.relayMeets.empty());
    r.nat.meeting.relayWanted = true;
    r.step(5);
    CHECK(r.service.relays.empty());
    Rig d;
    d.hostToWaiting();
    d.service.events.push_back(relayGuest());
    d.step(2);
    REQUIRE(d.nat.relayMeets.size() == 1); CHECK(d.nat.meets.empty());
    d.step(40);   // relayWanted stays off: the direct way is answering
    CHECK(d.service.relays.empty());
    d.nat.meeting.state = Meeting::State::Reached;
    d.step();
    CHECK(d.match.phase() == InternetMatch::Phase::Connected); CHECK(d.match.status() == "Connecting ...");
}

TEST_CASE("internet match: direct silent, both sides use the relay: ask until credentials, publish the relayed address, offer reaches the guest") {
    Rig h;
    h.hostToWaiting();
    h.service.events.push_back(relayGuest());
    h.step(2);
    REQUIRE(h.nat.relayMeets.size() == 1);
    CHECK(h.match.status() == "Finding the other player ...");
    h.nat.meeting.relayWanted = true;
    h.step();
    REQUIRE(h.service.relays.size() == 1);
    CHECK(h.service.relays[0].offer.empty()); CHECK(h.service.relays[0].ticket == ticket); CHECK(h.service.relays[0].gameId == gameId);
    CHECK(h.match.status() == "Trying another way to connect ...");
    h.step(4);
    CHECK(h.service.relays.size() == 1);   // one call at a time
    h.service.events.push_back(relayAnswer(true));   // 202: ask again
    h.step(4);
    CHECK(h.service.relays.size() == 2);
    h.service.events.push_back(relayAnswer(false, false, "user1"));
    h.nat.meeting.relayCredentials = true;   // the session holds them as soon as configureRelay has run
    h.step();
    REQUIRE(h.nat.credentials.size() == 1); CHECK(h.nat.credentials[0] == "user1");
    h.step(4);
    CHECK(h.service.relays.size() == 2);   // nothing to publish before the allocation exists
    h.nat.meeting.relayAddress = "198.51.100.8:49000";
    h.step(4);
    REQUIRE(h.service.relays.size() == 3); CHECK(h.service.relays[2].offer == "198.51.100.8:49000");
    h.service.events.push_back(relayAnswer(false, false, {}, {}, true));
    h.step(10);
    CHECK(h.service.relays.size() == 3);
    h.nat.meeting.relaySelected = true;
    h.step();
    CHECK(h.match.status() == "Connecting through a relay ...");
    h.nat.meeting.state = Meeting::State::Reached;
    h.step();
    CHECK(h.match.phase() == InternetMatch::Phase::Connected); CHECK(h.match.status() == "Connecting through a relay ...");
    CHECK(h.service.relayCancels >= 1);

    Rig g;
    joinWithRelay(g);
    REQUIRE(g.nat.relayMeets.size() == 1);
    g.nat.meeting.relayWanted = true;
    g.step();
    REQUIRE(g.service.relays.size() == 1);
    g.service.events.push_back(relayAnswer(false, false, {}, "198.51.100.8:49000"));
    g.step();
    REQUIRE(g.nat.offers.size() == 1); CHECK(g.nat.offers[0] == "198.51.100.8:49000");
    g.nat.meeting.relayOffer = true;
    g.step(10);
    CHECK(g.service.relays.size() == 1);
}

TEST_CASE("internet match: play now picks the oldest public game of the same build and mods, never our own") {
    const std::string build = "0123456789abcdef", mods = "fedcba9876543210";
    const auto game = [&](std::string id, std::int64_t age, std::string gbuild, std::string gmods, bool priv = false) {
        LobbyGame g; g.id = std::move(id); g.age = age; g.build = std::move(gbuild); g.mods = std::move(gmods); g.isPrivate = priv;
        g.name = "P"; g.mission = "mc2_01"; return g;
    };
    std::vector<LobbyGame> games;
    games.push_back(game("other-version", 100, "1111111111111111", mods));
    games.push_back(game("other-mods", 90, build, "2222222222222222"));
    games.push_back(game("own", 80, build, mods));
    games.push_back(game("private", 70, build, mods, true));
    games.push_back(game("tried", 60, build, mods));
    games.push_back(game("oldest-open", 50, build, mods));
    games.push_back(game("newer", 10, build, mods));
    const std::set<std::string> own{"own"}, tried{"tried"};
    const auto* picked = playNowPick(games, build, mods, own, tried);
    REQUIRE(picked);
    CHECK(picked->id == "oldest-open");
    const std::set<std::string> moreTried{"tried", "oldest-open"};
    picked = playNowPick(games, build, mods, own, moreTried);
    REQUIRE(picked);
    CHECK(picked->id == "newer");
    const std::set<std::string> allTried{"tried", "oldest-open", "newer"};
    CHECK(playNowPick(games, build, mods, own, allTried) == nullptr);
    CHECK(playNowPick(games, "3333333333333333", mods, own, tried) == nullptr);
    // Equal age: the service's order stands.
    std::vector<LobbyGame> tie{game("first", 20, build, mods), game("second", 20, build, mods)};
    picked = playNowPick(tie, build, mods, {}, {});
    REQUIRE(picked);
    CHECK(picked->id == "first");
}

TEST_CASE("internet match: play now with no open game hosts the chosen mission in the open list with its notice") {
    Rig r;
    auto join = setup(); join.id.clear();
    auto host = setup(); host.mission = "mc2_03"; host.title = "Hawk's game"; host.isPrivate = true;
    r.match.startPlayNow(join, host, r.now);
    CHECK(r.match.phase() == InternetMatch::Phase::Listing);
    r.step();
    CHECK(r.service.lists == 1);
    LobbyEvent e; e.kind = LobbyEvent::Kind::Games;
    r.service.events.push_back(e);
    r.step();
    CHECK(r.match.hosting());
    CHECK(r.match.phase() == InternetMatch::Phase::Opening);
    REQUIRE(r.nat.lobbies.size() == 1);
    CHECK(r.nat.lobbies[0].host);
    CHECK(r.nat.lobbies[0].mission == "mc2_03");
    CHECK(r.nat.lobbies[0].name == "Joe");
    CHECK(r.match.notice() == playNowNoGameNotice);
    r.step(2);
    REQUIRE(r.service.hosts.size() == 1);
    CHECK(r.service.hosts[0].mission == "mc2_03");
    CHECK(r.service.hosts[0].title == "Hawk's game");
    CHECK_FALSE(r.service.hosts[0].isPrivate);
}

TEST_CASE("internet match: play now joins the oldest, tries the next once after a failed join, then hosts") {
    Rig r;
    auto join = setup(); join.id.clear();
    auto host = setup(); host.mission = "mc2_04"; host.title = "Hawk's game"; host.isPrivate = true;
    r.match.startPlayNow(join, host, r.now);
    r.step();
    LobbyEvent e; e.kind = LobbyEvent::Kind::Games;
    LobbyGame oldest; oldest.id = "a1"; oldest.age = 50; oldest.build = join.build; oldest.mods = join.mods; oldest.name = "Ann"; oldest.mission = "mc2_02";
    LobbyGame next = oldest; next.id = "a2"; next.age = 30; next.name = "Ben";
    e.games = {next, oldest};   // the service order is not oldest first
    r.service.events.push_back(e);
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Opening);
    REQUIRE(r.nat.lobbies.size() == 1);
    CHECK_FALSE(r.nat.lobbies[0].host);
    CHECK(r.nat.lobbies[0].mission == "mc2_01");
    r.step(2);
    REQUIRE(r.service.joins.size() == 1);
    CHECK(r.service.joins[0].id == "a1");
    r.service.events.push_back(error("full"));
    r.step();   // retry the next game once
    CHECK(r.match.phase() == InternetMatch::Phase::Finding);
    REQUIRE(r.nat.lobbies.size() == 2);
    CHECK_FALSE(r.nat.lobbies[1].host);
    r.step();
    REQUIRE(r.service.joins.size() == 2);
    CHECK(r.service.joins[1].id == "a2");
    r.service.events.push_back(joined(g1));
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Meeting);
    r.nat.meeting.state = Meeting::State::Failed;
    r.nat.meeting.reason = "No answer from the other PC.";
    r.step();   // no way through: host the chosen mission
    CHECK(r.match.hosting());
    REQUIRE(r.nat.lobbies.size() == 3);
    CHECK(r.nat.lobbies[2].host);
    CHECK(r.nat.lobbies[2].mission == "mc2_04");
    CHECK(r.match.notice() == playNowNoGameNotice);
    r.step(2);
    REQUIRE(r.service.hosts.size() == 1);
    CHECK_FALSE(r.service.hosts[0].isPrivate);
    CHECK(r.service.hosts[0].mission == "mc2_04");
}

TEST_CASE("internet match: play now cancel works at every moment and stops what it started") {
    for (int stop = 0; stop <= 5; ++stop) {
        Rig r;
        auto join = setup(); join.id.clear();
        auto host = setup(); host.mission = "mc2_04";
        r.match.startPlayNow(join, host, r.now);
        r.step();
        LobbyEvent e; e.kind = LobbyEvent::Kind::Games;
        LobbyGame g; g.id = "a1"; g.age = 5; g.build = join.build; g.mods = join.mods;
        e.games = {g};
        r.service.events.push_back(e);
        for (int i = 0; i < stop; ++i) r.step();
        r.match.cancel();
        CHECK(r.match.phase() == InternetMatch::Phase::Idle);
        const int calls = r.service.calls();
        const int lobbies = static_cast<int>(r.nat.lobbies.size());
        r.service.events.push_back(e);
        r.step(5);
        CHECK(r.service.calls() == calls);
        CHECK(static_cast<int>(r.nat.lobbies.size()) == lobbies);
    }
}

TEST_CASE("internet match: the service says relay off: no more asking, the old sentence at the end of the meeting; cancel stops the asking") {
    Rig r;
    joinWithRelay(r);
    r.nat.meeting.relayWanted = true;
    r.step();
    REQUIRE(r.service.relays.size() == 1);
    r.service.events.push_back(relayAnswer(false, true));
    r.step(10);
    CHECK(r.service.relays.size() == 1);
    CHECK(r.match.status() == "Finding the other player ...");
    CHECK(r.match.phase() == InternetMatch::Phase::Meeting);
    r.nat.meeting.state = Meeting::State::Failed;
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Failed);
    CHECK(r.match.error().find("The other player could not be reached.") == 0);
    Rig c;
    joinWithRelay(c);
    c.nat.meeting.relayWanted = true;
    c.step();
    REQUIRE(c.service.relays.size() == 1);
    c.match.cancel();
    c.service.events.push_back(relayAnswer(false, false, {}, "198.51.100.8:49000"));   // an answer that arrives after the cancel
    c.step(5);
    CHECK(c.service.relayCancels >= 1); CHECK(c.nat.offers.empty()); CHECK(c.service.relays.size() == 1);
    CHECK(c.match.phase() == InternetMatch::Phase::Idle);
}
// C04 (reviews/fable-1231/2c test 3): the internet match can never sit still. After every step the phase rests (Idle, Failed,
// Connected, Waiting with a code), or the list service owes an answer, or a time limit runs; and a code on the screen is one the
// service still holds. The environment keeps its own promises: every request is answered some time, a meeting ends within its limit.
namespace {
struct OwingService : FakeService {
    bool hostOwed = false, joinOwed = false, listOwed = false, open = false;   // open: the service holds the game of the shown code
    void host(const LobbyHostRequest& r) override { FakeService::host(r); hostOwed = true; }
    void join(const LobbyJoinRequest& r) override { FakeService::join(r); joinOwed = true; }
    void list(std::uint32_t proto) override { FakeService::list(proto); listOwed = true; }
    void closeHosted() override { FakeService::closeHosted(); hostOwed = open = false; }
    void cancel() override { FakeService::cancel(); hostOwed = joinOwed = listOwed = false; }
};
struct Still {
    using Phase = InternetMatch::Phase;
    OwingService service; FakeNat nat; InternetMatch match{service, nat};
    std::uint32_t now = 1000, since = 1000, meetingAt = 0, state;
    std::size_t meetings = 0;
    Phase was = Phase::Idle;
    explicit Still(std::uint32_t seed) : state(seed * 2654435761u + 1u) { nat.open = false; nat.meeting.state = Meeting::State::Failed; }
    std::uint32_t roll(std::uint32_t n) { state = state * 1664525u + 1013904223u; return (state >> 8) % n; }
    const char* anyError() {
        static constexpr const char* codes[] = {"network", "timeout", "server", "too_many", "bad_response", "full", "not_found", "old_version", "closed", "no_service"};
        return codes[roll(10)];
    }
    void start() {
        auto s = setup();
        const auto how = roll(3);
        if (how == 0) match.startHost(s, now);
        else if (how == 1) { s.code = "K7QF2M"; match.startGuest(s, now); }
        else { auto hostSetup = s; hostSetup.isPrivate = false; match.startPlayNow(s, hostSetup, now); }
    }
    void act() {
        switch (roll(12)) {
        case 0: now += 100 + roll(12000); break;
        case 1: nat.open = true; break;
        case 2: nat.preparing = !nat.open && roll(2); break;
        case 3: nat.report.stunDone = true; nat.report.publicEndpoint = roll(4) ? "203.0.113.5:40000" : "203.0.113.5:40001"; break;
        case 4:
            if (!service.hostOwed) break;
            service.hostOwed = false;
            if (roll(3)) { service.events.push_back(hosted("K7QF2M")); service.open = true; }
            else { service.events.push_back(error(anyError())); LobbyEvent closed; closed.kind = LobbyEvent::Kind::Closed; service.events.push_back(closed); }
            break;
        case 5:
            if (!service.joinOwed) break;
            service.joinOwed = false;
            service.events.push_back(roll(3) ? joined(roll(2) ? g1 : g2) : error(anyError()));
            break;
        case 6: {
            if (!service.listOwed) break;
            service.listOwed = false;
            LobbyEvent e = listError(anyError());
            if (roll(4)) { e = {}; e.kind = LobbyEvent::Kind::Games; for (auto n = roll(3); n; --n) e.games.push_back({n == 1 ? "gA" : "gB", "Ann", "mc2_01", "T", "0123456789abcdef", "fedcba9876543210", 5 * n, false}); }
            service.events.push_back(e);
            break;
        }
        case 7: {
            if (!service.open) break;   // what the running wait of an open game can bring
            LobbyEvent e;
            const auto what = roll(4);
            if (what == 0) e = guests(roll(2) ? g1 : g2, "203.0.113.9:4000");
            else if (what == 1) e = error(roll(2) ? "network" : "too_many");
            else if (what == 2) { e.kind = LobbyEvent::Kind::Reopening; service.open = false; service.hostOwed = true; }
            else { e.kind = LobbyEvent::Kind::Closed; service.open = false; }
            service.events.push_back(e);
            break;
        }
        case 8: if (nat.meeting.state == Meeting::State::Probing) nat.meeting.state = roll(2) ? Meeting::State::Reached : Meeting::State::Failed; break;
        case 9: nat.peer = roll(4) != 0; break;
        case 10: if (roll(20) == 0) match.cancel(); break;
        default: now += 100; break;
        }
    }
    void step() {
        if (match.phase() == Phase::Idle || match.phase() == Phase::Failed || match.phase() == Phase::Connected) { if (roll(6) == 0) start(); }
        else act();
        if (nat.meets.size() + nat.relayMeets.size() != meetings) { meetings = nat.meets.size() + nat.relayMeets.size(); meetingAt = now; }
        if (nat.meeting.state == Meeting::State::Probing && now - meetingAt >= Meeting::limitMs) nat.meeting.state = Meeting::State::Failed;
        match.step(now);
        const auto phase = match.phase();
        if (phase != was || nat.preparing) { was = phase; since = now; }
        const auto age = now - since;
        bool moving = true;
        switch (phase) {
        case Phase::Opening: moving = age < InternetMatch::openWaitMs; break;
        case Phase::Finding: moving = age < InternetMatch::publicPortWaitMs; break;
        case Phase::Listing: moving = service.listOwed || age < InternetMatch::listEveryMs; break;
        case Phase::Registering: moving = service.hostOwed; break;
        case Phase::Joining: moving = service.joinOwed; break;
        case Phase::Waiting: moving = !match.code().empty() || service.hostOwed; break;
        case Phase::Meeting: moving = nat.meeting.state == Meeting::State::Probing; break;
        default: break;
        }
        INFO("phase " << static_cast<int>(phase) << ", in it for " << age << " ms, status: " << match.status());
        CHECK(moving);
        CHECK((match.code().empty() || (service.open && (phase == Phase::Waiting || phase == Phase::Meeting))));
        if (phase == Phase::Failed) CHECK_FALSE(match.error().empty());
    }
};
}
TEST_CASE("internet match: it never sits still and never shows a dead code (property)") {
    for (std::uint32_t seed = 1; seed <= 400; ++seed) {
        CAPTURE(seed);
        Still s(seed);
        for (int i = 0; i < 400; ++i) s.step();
    }
}

TEST_CASE("internet match: the log lines say what was tried and never hold an address, a name or a token") {
    Session::NatReport found;
    found.publicEndpoint = "203.0.113.9:4000"; found.symmetric = true; found.stunAnswers = 2; found.router = PortBackend::State::Open;
    CHECK(stunLogLine(found, 120) == "lobby: stun waited 120 ms, answers 2, mapping changed yes, router port open, reason none, lookup no");
    Session::NatReport none;
    none.reason = "No STUN server answered."; none.router = PortBackend::State::Pending;
    CHECK(stunLogLine(none, 3000) == "lobby: stun waited 3000 ms, answers 0, mapping changed unknown, router port pending, reason no_reply, lookup no");
    Session::MeetingReport reached, probing;
    reached.state = Meeting::State::Reached; probing.state = Meeting::State::Probing;
    CHECK(relayLogLine(false, false, reached) == "lobby: relay offered no, available no, credentials no, offer no, way direct");
    Session::NatReport asking, one;   // the wait ended before the probe wrote a reason
    one.stunAnswers = 1;
    CHECK(stunLogLine(asking, 3000).ends_with("mapping changed unknown, router port none, reason no_reply, lookup no"));
    CHECK(stunLogLine(one, 3000).ends_with("reason one_reply, lookup no"));
    found.symmetric = false;
    CHECK(stunLogLine(found, 1).find("mapping changed no") != std::string::npos);
    Session::MeetingReport relayed = probing;
    relayed.relaySelected = true; relayed.relayCredentials = true;
    CHECK(relayLogLine(true, false, relayed) == "lobby: relay offered yes, available yes, credentials yes, offer no, way relay");
    CHECK(relayLogLine(true, true, probing) == "lobby: relay offered yes, available no, credentials no, offer no, way none");
    CHECK(relayLogLine(true, false, probing) == "lobby: relay offered yes, available unknown, credentials no, offer no, way none");
    CHECK(relayRefusalLine("sign_in_refused", 2500) == "lobby: relay ended after 2500 ms, reason sign_in_refused");
    CHECK(relayRefusalLine("203.0.113.9:3478 turn.example.org bob\ntoken=abc", 7) == "lobby: relay ended after 7 ms, reason other");
}
TEST_CASE("internet match: a name lookup that is still running is waited for, and a finished probe without an answer fails at 3 s") {
    Rig r;
    r.nat.report = {};
    r.nat.report.lookingUp = true;
    r.match.startHost(setup(), r.now);
    r.step();
    r.now += InternetMatch::publicPortWaitMs;
    r.step();
    CHECK(r.match.phase() == InternetMatch::Phase::Finding);
    r.nat.report.publicEndpoint = "203.0.113.5:40000";   // the first reply, the probe is still counted as pending
    r.nat.report.stunDone = true;
    r.step();
    CHECK(r.service.hosts.size() == 1);
    Rig q;
    q.nat.report = {};
    q.match.startHost(setup(), q.now);
    q.step();
    q.now += InternetMatch::publicPortWaitMs;
    q.step();
    CHECK(q.match.phase() == InternetMatch::Phase::Failed);
}
TEST_CASE("internet match: the player's notes hold fixed labels in order and no address, name, ticket or credential") {
    const std::string secrets[] = {"203.0.113.9", "4000", "Sentinelname", "TICKETSECRET", "CREDSECRET"};
    const auto leaks = [&](const InternetMatch& m) {
        for (const auto& line : m.notes()) for (const auto& s : secrets) if (line.find(s) != std::string::npos || line.find('\n') != std::string::npos) return true;
        return false;
    };
    Rig r;
    auto named = setup(); named.name = "Sentinelname";
    r.match.startHost(named, r.now);
    r.step(3);
    r.service.events.push_back(hosted("K7QF2M"));
    r.step();
    r.service.events.push_back(guests(g1, "203.0.113.9:4000"));
    r.step(2);
    r.nat.meeting.state = Meeting::State::Failed;
    r.nat.meeting.reason = "No answer from 203.0.113.9:4000 TICKETSECRET";
    r.step();
    std::size_t at = 0;
    for (const char* prefix : {"lobby: stun", "lobby: hosted", "lobby: meeting, ", "lobby: relay", "lobby: meeting failed"}) {
        const auto found = std::ranges::find_if(r.match.notes().begin() + at, r.match.notes().end(), [&](const std::string& n) { return n.starts_with(prefix); });
        REQUIRE(found != r.match.notes().end());
        at = found - r.match.notes().begin() + 1;
    }
    CHECK(std::ranges::none_of(r.match.notes(), [](const std::string& n) { return n.starts_with("lobby: ended"); }));
    CHECK_FALSE(leaks(r.match));
    Rig m;   // a guest: the list answers with free text, only its label may pass
    m.match.startGuest(setup(), m.now);
    m.step(3);
    auto bad = error("weird");
    bad.errorText = "token=TICKETSECRET 203.0.113.9:4000\nCREDSECRET";
    m.service.events.push_back(bad);
    m.step();
    REQUIRE(m.match.phase() == InternetMatch::Phase::Failed);
    CHECK(m.match.notes().back() == "lobby: ended, other");
    CHECK_FALSE(leaks(m.match));
    for (const char* code : {"bad_request", "too_long"}) {   // codes the client itself sends keep their own label
        Rig k;
        k.match.startGuest(setup(), k.now);
        k.step(3);
        k.service.events.push_back(error(code));
        k.step();
        CHECK(k.match.notes().back() == std::string("lobby: ended, ") + code);
    }
    const auto revision = m.match.notesRevision();
    m.match.startGuest(setup(), m.now);   // a new attempt starts a new list, even with nothing in it yet
    CHECK(m.match.notesRevision() != revision);
    CHECK(m.match.notes().empty());
}
TEST_CASE("internet match: at most 40 notes stay, the oldest go first") {
    Rig r;
    auto revision = r.match.notesRevision();
    for (int i = 0; i < 50; ++i) { r.match.note("n" + std::to_string(i)); CHECK(r.match.notesRevision() != revision); revision = r.match.notesRevision(); }
    REQUIRE(r.match.notes().size() == InternetMatch::maxNotes);
    CHECK(r.match.notes().front() == "n10");
}
TEST_CASE("internet check file: whole rewrite, and a refused write leaves the old file") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "mc2-internet-check-test";
    fs::create_directories(dir);
    const auto file = dir / "internet-check.txt";
    const auto content = [&] { std::ifstream in(file, std::ios::binary); std::ostringstream out; out << in.rdbuf(); return out.str(); };
    REQUIRE(writeInternetCheck(file, "0123456789abcdef", {"lobby: a", "lobby: b"}) == nullptr);
    CHECK(content() == "MechCommander 2 internet check, rules/settings 0123456789abcdef\nlobby: a\nlobby: b\n");
    REQUIRE(writeInternetCheck(file, "0123456789abcdef", {}) == nullptr);
    CHECK(content() == "MechCommander 2 internet check, rules/settings 0123456789abcdef\n");
    fs::permissions(file, fs::perms::owner_read, fs::perm_options::replace);
    const auto before = content();
    CHECK(writeInternetCheck(file, "0123456789abcdef", {"lobby: c"}) != nullptr);
    CHECK(content() == before);
    fs::permissions(file, fs::perms::owner_all, fs::perm_options::replace);
    fs::remove_all(dir);
}

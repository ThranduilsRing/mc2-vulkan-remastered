// Trigger paths: code/net/internet_match.cpp, code/net/internet_match.h.
#include "doctest.h"
#include "net/internet_match.h"
#include <cstdlib>
#include <string>
#include <vector>
using namespace mc2::net;

namespace {
struct FakeSession : InternetSession {
    bool opened = false, hosting = false, cancelled = false, connectedState = false;
    std::string bindEndpoint, cacheBase, local = "0.0.0.0:23460", transportError;
    Identity identity;
    SimFiles files;
    std::vector<std::string> stunServers;
    bool routerPort = false;
    int natStarts = 0, natCancels = 0, meets = 0, callsAfterCancel = 0;
    Session::NatReport nat;
    Session::MeetingReport meeting;
    std::vector<std::uint64_t> numbers;
    std::vector<std::vector<std::string>> addresses;

    void openForMeeting(bool host, std::string_view bind, Identity id, SimFiles f, std::string cache) override {
        if (cancelled) ++callsAfterCancel;
        opened = true;
        hosting = host;
        bindEndpoint = std::string(bind);
        identity = std::move(id);
        files = std::move(f);
        cacheBase = std::move(cache);
    }
    void natStart(const std::vector<std::string>& servers, bool router) override {
        if (cancelled) ++callsAfterCancel;
        ++natStarts;
        stunServers = servers;
        routerPort = router;
    }
    Session::NatReport natReport() const override { return nat; }
    void meet(std::uint64_t number, std::vector<std::string> partner) override {
        if (cancelled) ++callsAfterCancel;
        ++meets;
        numbers.push_back(number);
        addresses.push_back(std::move(partner));
        meeting = Session::MeetingReport{};
        meeting.active = true;
        meeting.state = Meeting::State::Probing;
    }
    Session::MeetingReport meetingReport() const override { return meeting; }
    void natCancel() override {
        ++natCancels;
        cancelled = true;
    }
    std::string localEndpoint() const override { return local; }
    bool connected() const override { return connectedState; }
    std::string error() const override { return transportError; }
};

struct FakeLobby : InternetLobby {
    bool cancelled = false;
    int lists = 0, closes = 0, cancels = 0, callsAfterCancel = 0;
    std::vector<LobbyHostRequest> hosts;
    std::vector<LobbyJoinRequest> joins;
    std::vector<std::uint32_t> listProtos;
    std::vector<LobbyEvent> queued;
    void list(std::uint32_t proto) override {
        if (cancelled) ++callsAfterCancel;
        ++lists;
        listProtos.push_back(proto);
    }
    void host(const LobbyHostRequest& request) override {
        if (cancelled) ++callsAfterCancel;
        hosts.push_back(request);
    }
    void join(const LobbyJoinRequest& request) override {
        if (cancelled) ++callsAfterCancel;
        joins.push_back(request);
    }
    void closeHosted() override {
        if (cancelled) ++callsAfterCancel;
        ++closes;
    }
    void cancel() override {
        ++cancels;
        cancelled = true;
    }
    std::vector<LobbyEvent> poll() override {
        auto out = std::move(queued);
        queued.clear();
        return out;
    }
    void push(LobbyEvent event) { queued.push_back(std::move(event)); }
};

InternetMatchSetup matchSetup(bool host) {
    InternetMatchSetup setup;
    setup.bindEndpoint = host ? "0.0.0.0:23460" : "0.0.0.0:0";
    setup.identity.mission = "lobby";
    setup.build = "0123456789abcdef";
    setup.mods = "fedcba9876543210";
    setup.name = "Ann the very long name of a host";
    setup.mission = "mc2_01";
    setup.title = "mc2_01";
    setup.localIps = {"192.168.1.7"};
    setup.stunServers = {"stun.example:3478", "stun2.example:3478"};
    return setup;
}

LobbyEvent hostedEvent(const char* code) {
    LobbyEvent event;
    event.kind = LobbyEvent::Kind::Hosted;
    event.hosted.code = code;
    return event;
}
LobbyEvent guestsEvent(const char* guest, const char* address, std::vector<std::string> local = {}) {
    LobbyEvent event;
    event.kind = LobbyEvent::Kind::Guests;
    event.guests.push_back({guest, address, std::move(local)});
    return event;
}
LobbyEvent joinedEvent(const char* guest, const char* address, std::vector<std::string> local = {}) {
    LobbyEvent event;
    event.kind = LobbyEvent::Kind::Joined;
    event.joined.guest = guest;
    event.joined.address = address;
    event.joined.local = std::move(local);
    return event;
}
LobbyEvent errorEvent(const char* code, const char* text) {
    LobbyEvent event;
    event.kind = LobbyEvent::Kind::Error;
    event.errorCode = code;
    event.errorText = text;
    return event;
}
LobbyGame gameRow(const char* id, const char* build, const char* mods) {
    LobbyGame game;
    game.id = id;
    game.name = "Host";
    game.mission = "mc2_01";
    game.build = build;
    game.mods = mods;
    return game;
}
}

TEST_CASE("NetInternetMatch/host waits for NAT, registers once, meets the guest and hands off after Reached") {
    FakeSession session;
    FakeLobby lobby;
    InternetMatch match(session, lobby);
    match.host(1000, matchSetup(true), true);
    CHECK(session.opened);
    CHECK(session.hosting);
    CHECK(session.bindEndpoint == "0.0.0.0:23460");
    CHECK(session.natStarts == 1);
    CHECK(session.stunServers == matchSetup(true).stunServers);
    CHECK(session.routerPort);
    CHECK(match.state() == InternetMatch::State::NatWait);
    match.tick(2000);
    CHECK(lobby.hosts.empty());
    session.nat.stunDone = true;
    session.nat.publicEndpoint = "203.0.113.1:40000";
    match.tick(2100);
    REQUIRE(lobby.hosts.size() == 1);
    CHECK(lobby.hosts[0].port == 40000);
    CHECK(lobby.hosts[0].isPrivate);
    CHECK(lobby.hosts[0].name == "Ann the very long name o");
    CHECK(lobby.hosts[0].mission == "mc2_01");
    CHECK(lobby.hosts[0].build == "0123456789abcdef");
    CHECK(lobby.hosts[0].mods == "fedcba9876543210");
    CHECK(lobby.hosts[0].proto == protocolVersion);
    CHECK(lobby.hosts[0].local == std::vector<std::string>{"192.168.1.7:23460"});
    CHECK(match.state() == InternetMatch::State::HostRegistering);
    CHECK(match.waiting());
    lobby.push(hostedEvent("K7Q-F2M"));
    match.tick(2200);
    CHECK(match.state() == InternetMatch::State::HostWaiting);
    CHECK(match.code() == "K7Q-F2M");
    lobby.push(guestsEvent("00000000000000ab", "203.0.113.5:23460", {"192.168.1.20:23460"}));
    match.tick(2300);
    REQUIRE(session.meets == 1);
    CHECK(session.numbers.back() == 0xabULL);
    CHECK(session.addresses.back() == std::vector<std::string>{"192.168.1.20:23460", "203.0.113.5:23460"});
    CHECK(match.state() == InternetMatch::State::HostMeeting);
    session.meeting.active = true;
    session.meeting.state = Meeting::State::Reached;
    session.meeting.reached = "203.0.113.5:23460";
    match.tick(2400);
    CHECK(match.reached());
    CHECK(match.state() == InternetMatch::State::Reached);
}

TEST_CASE("NetInternetMatch/the router's port wins over the STUN port, and without either the wait ends after 3 s") {
    {
        FakeSession session;
        FakeLobby lobby;
        InternetMatch match(session, lobby);
        session.local = "0.0.0.0:23460";
        session.nat.router = PortBackend::State::Open;
        session.nat.routerPort = 40001;
        session.nat.stunDone = true;
        session.nat.publicEndpoint = "203.0.113.1:40000";
        match.host(1000, matchSetup(true), false);
        match.tick(1100);
        REQUIRE(lobby.hosts.size() == 1);
        CHECK(lobby.hosts[0].port == 40001);
        CHECK_FALSE(lobby.hosts[0].isPrivate);
    }
    {
        FakeSession session;
        FakeLobby lobby;
        InternetMatch match(session, lobby);
        session.local = "0.0.0.0:23460";
        match.host(1000, matchSetup(true), true);
        match.tick(3999);
        CHECK(lobby.hosts.empty());
        match.tick(4000);
        REQUIRE(lobby.hosts.size() == 1);
        CHECK(lobby.hosts[0].port == 23460);
    }
}

TEST_CASE("NetInternetMatch/guest joins by code and meets the host's addresses, local ones first") {
    FakeSession session;
    FakeLobby lobby;
    InternetMatch match(session, lobby);
    session.local = "0.0.0.0:40000";
    auto setup = matchSetup(false);
    setup.localIps = {"10.0.0.4"};
    match.joinCode(5000, setup, "k7q f2m");
    CHECK(session.opened);
    CHECK_FALSE(session.hosting);
    CHECK(session.natStarts == 1);
    CHECK(match.state() == InternetMatch::State::NatWait);
    session.nat.router = PortBackend::State::Open;
    session.nat.routerPort = 41000;
    session.nat.stunDone = true;
    session.nat.publicEndpoint = "198.51.100.2:40001";
    match.tick(5100);
    REQUIRE(lobby.joins.size() == 1);
    CHECK(lobby.joins[0].code == "K7Q-F2M");
    CHECK(lobby.joins[0].port == 41000);
    CHECK(lobby.joins[0].local == std::vector<std::string>{"10.0.0.4:40000"});
    CHECK(match.state() == InternetMatch::State::GuestJoining);
    lobby.push(joinedEvent("00000000000000AB", "203.0.113.1:40000", {"192.168.1.5:23460"}));
    match.tick(5200);
    REQUIRE(session.meets == 1);
    CHECK(session.numbers.back() == 0xabULL);
    CHECK(session.addresses.back() == std::vector<std::string>{"192.168.1.5:23460", "203.0.113.1:40000"});
    CHECK(match.state() == InternetMatch::State::GuestMeeting);
    session.meeting.active = true;
    session.meeting.state = Meeting::State::Reached;
    session.meeting.reached = "192.168.1.5:23460";
    match.tick(5300);
    CHECK(match.reached());
}

TEST_CASE("NetInternetMatch/a bad code is a plain error before any connection, and a version refusal is plain") {
    {
        FakeSession session;
        FakeLobby lobby;
        InternetMatch match(session, lobby);
        match.joinCode(1000, matchSetup(false), "K7Q-F2O");
        CHECK_FALSE(session.opened);
        CHECK(match.state() == InternetMatch::State::Failed);
        CHECK(match.error() == "That is not a valid game code.");
    }
    {
        FakeSession session;
        FakeLobby lobby;
        InternetMatch match(session, lobby);
        session.nat.stunDone = true;
        session.nat.publicEndpoint = "198.51.100.2:40001";
        session.local = "0.0.0.0:40000";
        match.joinCode(1000, matchSetup(false), "K7QF2M");
        match.tick(1100);
        REQUIRE(lobby.joins.size() == 1);
        lobby.push(errorEvent("old_version", "The game versions do not match."));
        match.tick(1200);
        CHECK(match.state() == InternetMatch::State::Failed);
        CHECK(match.error() == "The game versions do not match.");
        CHECK_FALSE(match.waiting());
        CHECK(match.active());
    }
}

TEST_CASE("NetInternetMatch/lost service ends in a plain sentence and a forgotten game shows its new code") {
    {
        FakeSession session;
        FakeLobby lobby;
        InternetMatch match(session, lobby);
        session.nat.stunDone = true;
        session.nat.publicEndpoint = "203.0.113.1:40000";
        match.host(1000, matchSetup(true), true);
        match.tick(1100);
        lobby.push(hostedEvent("K7Q-F2M"));
        match.tick(1200);
        REQUIRE(match.code() == "K7Q-F2M");
        lobby.push(hostedEvent("ABC-DEF"));
        match.tick(1300);
        CHECK(match.code() == "ABC-DEF");
        CHECK(match.state() == InternetMatch::State::HostWaiting);
    }
    {
        FakeSession session;
        FakeLobby lobby;
        InternetMatch match(session, lobby);
        session.nat.stunDone = true;
        session.nat.publicEndpoint = "203.0.113.1:40000";
        match.host(1000, matchSetup(true), true);
        match.tick(1100);
        lobby.push(errorEvent("no_service", "The internet list is not available."));
        match.tick(1200);
        CHECK(match.state() == InternetMatch::State::Failed);
        CHECK(match.error() == "The internet list is not available.");
    }
}

TEST_CASE("NetInternetMatch/a failed meeting says why and the host still meets the next guest") {
    FakeSession session;
    FakeLobby lobby;
    InternetMatch match(session, lobby);
    session.nat.stunDone = true;
    session.nat.publicEndpoint = "203.0.113.1:40000";
    match.host(1000, matchSetup(true), true);
    match.tick(1100);
    lobby.push(hostedEvent("K7Q-F2M"));
    match.tick(1200);
    lobby.push(guestsEvent("0000000000000001", "203.0.113.5:23460"));
    match.tick(1300);
    REQUIRE(session.meets == 1);
    CHECK(match.state() == InternetMatch::State::HostMeeting);
    session.meeting.active = true;
    session.meeting.state = Meeting::State::Failed;
    session.meeting.reason = "The other player did not answer within 10 seconds.";
    match.tick(1400);
    CHECK(match.state() == InternetMatch::State::HostWaiting);
    CHECK(match.error().empty());
    CHECK(match.notice().starts_with("The other player did not answer within 10 seconds."));
    CHECK(match.notice().find("Try the home network button when both PCs are in the same house.") != std::string::npos);
    CHECK(match.active());
    CHECK(match.waiting());
    lobby.push(guestsEvent("0000000000000002", "203.0.113.6:23460"));
    match.tick(1500);
    REQUIRE(session.meets == 2);
    CHECK(session.numbers.back() == 2);
    CHECK(match.state() == InternetMatch::State::HostMeeting);
    session.meeting.state = Meeting::State::Reached;
    session.meeting.reached = "203.0.113.6:23460";
    match.tick(1600);
    CHECK(match.reached());
    CHECK(match.notice().empty());
}

TEST_CASE("NetInternetMatch/a guest meeting failure carries the reason and the home network hint, then sends nothing") {
    FakeSession session;
    FakeLobby lobby;
    InternetMatch match(session, lobby);
    session.local = "0.0.0.0:40000";
    session.nat.stunDone = true;
    session.nat.publicEndpoint = "198.51.100.2:40001";
    match.joinCode(1000, matchSetup(false), "K7QF2M");
    match.tick(1100);
    REQUIRE(lobby.joins.size() == 1);
    lobby.push(joinedEvent("00000000000000AB", "203.0.113.1:40000"));
    match.tick(1200);
    session.meeting.active = true;
    session.meeting.state = Meeting::State::Failed;
    session.meeting.reason = "The other player did not answer within 10 seconds.";
    match.tick(1300);
    CHECK(match.state() == InternetMatch::State::Failed);
    CHECK(match.error().find("Try the home network button when both PCs are in the same house.") != std::string::npos);
    CHECK(match.error().starts_with("The other player did not answer within 10 seconds."));
    CHECK(session.natCancels == 1);
    const auto meets = session.meets;
    lobby.push(joinedEvent("00000000000000AC", "203.0.113.1:40000"));
    match.tick(1400);
    CHECK(session.meets == meets);
    CHECK(match.state() == InternetMatch::State::Failed);
}

TEST_CASE("NetInternetMatch/cancel at every step closes the hosted entry and stops NAT, and nothing follows") {
    // Host stages.
    for (int stage = 0; stage < 6; ++stage) {
        CAPTURE(stage);
        FakeSession session;
        FakeLobby lobby;
        InternetMatch match(session, lobby);
        session.nat.stunDone = true;
        session.nat.publicEndpoint = "203.0.113.1:40000";
        match.host(1000, matchSetup(true), true);
        if (stage >= 1) match.tick(1100);
        if (stage >= 2) {
            lobby.push(hostedEvent("K7Q-F2M"));
            match.tick(1200);
        }
        if (stage >= 3) {
            lobby.push(guestsEvent("0000000000000001", "203.0.113.5:23460"));
            match.tick(1300);
        }
        if (stage >= 4) {
            session.meeting.active = true;
            session.meeting.state = Meeting::State::Reached;
            session.meeting.reached = "203.0.113.5:23460";
            match.tick(1400);
        }
        const auto natCancels = session.natCancels, closes = lobby.closes, cancels = lobby.cancels;
        const auto natStarts = session.natStarts, hosts = lobby.hosts.size(), meets = session.meets;
        match.cancel();
        CHECK(match.state() == InternetMatch::State::Closed);
        CHECK(session.natCancels == natCancels + 1);
        CHECK(lobby.closes == closes + 1);
        CHECK(lobby.cancels == cancels);
        CHECK_FALSE(match.active());
        lobby.push(hostedEvent("ZZZ-ZZZ"));
        lobby.push(guestsEvent("0000000000000009", "203.0.113.9:23460"));
        match.tick(2000);
        match.cancel();
        CHECK(session.natCancels == natCancels + 1);
        CHECK(session.natStarts == natStarts);
        CHECK(lobby.hosts.size() == hosts);
        CHECK(session.meets == meets);
        CHECK(match.state() == InternetMatch::State::Closed);
    }
    // Guest stages: before join is sent, join waiting, meeting, reached.
    for (int stage = 0; stage < 4; ++stage) {
        CAPTURE(stage);
        FakeSession session;
        FakeLobby lobby;
        InternetMatch match(session, lobby);
        session.local = "0.0.0.0:40000";
        session.nat.stunDone = true;
        session.nat.publicEndpoint = "198.51.100.2:40001";
        match.joinCode(1000, matchSetup(false), "K7QF2M");
        if (stage >= 1) match.tick(1100);
        if (stage >= 2) {
            lobby.push(joinedEvent("00000000000000AB", "203.0.113.1:40000"));
            match.tick(1200);
        }
        if (stage >= 3) {
            session.meeting.active = true;
            session.meeting.state = Meeting::State::Reached;
            session.meeting.reached = "203.0.113.1:40000";
            match.tick(1300);
        }
        const auto natCancels = session.natCancels, cancels = lobby.cancels;
        const auto natStarts = session.natStarts, joins = lobby.joins.size(), meets = session.meets;
        match.cancel();
        CHECK(match.state() == InternetMatch::State::Closed);
        CHECK(session.natCancels == natCancels + 1);
        CHECK(lobby.cancels == cancels + 1);
        CHECK_FALSE(match.active());
        lobby.push(joinedEvent("00000000000000AC", "203.0.113.1:40000"));
        match.tick(2000);
        CHECK(session.callsAfterCancel == 0);
        CHECK(lobby.callsAfterCancel == 0);
        CHECK(session.natStarts == natStarts);
        CHECK(session.meets == meets);
        CHECK(lobby.joins.size() == joins);
    }
}

TEST_CASE("NetInternetMatch/names, meeting numbers, addresses, STUN override and loopback bind are bounded") {
    CHECK(internetPlayerName("  Alice  ") == "Alice");
    CHECK(internetPlayerName("") == "Player");
    CHECK(internetPlayerName("   ") == "Player");
    CHECK(internetPlayerName("123456789012345678901234567890") == "123456789012345678901234");
    CHECK(internetPlayerName(std::string("A\x01" "B", 3)) == "AB");
    CHECK(internetMeetingNumber("00000000000000ab") == std::optional<std::uint64_t>(0xab));
    CHECK(internetMeetingNumber("00000000000000AB") == std::optional<std::uint64_t>(0xab));
    CHECK_FALSE(internetMeetingNumber("00000000000000a"));
    CHECK_FALSE(internetMeetingNumber("00000000000000ag"));
    CHECK(internetMeetingNumberText(0xab) == "00000000000000ab");
    CHECK(internetMeetingAddresses("203.0.113.5:23460", {"192.168.1.7:23460", "bad", "192.168.1.7:23460"}) ==
        std::vector<std::string>{"192.168.1.7:23460", "203.0.113.5:23460"});
    CHECK(internetStunServersFromEnv(" 127.0.0.1:3478 ") == std::vector<std::string>{"127.0.0.1:3478", "127.0.0.1:3478"});
    CHECK(internetStunServersFromEnv("a:1, b:2, c:3") == std::vector<std::string>{"a:1", "b:2"});
    CHECK(internetStunServersFromEnv("").empty());
    CHECK(internetStunServersFromEnv(" , ").empty());
    CHECK(internetLoopbackService("http://127.0.0.1:8787"));
    CHECK(internetLoopbackService("https://127.0.0.1:8787/prefix"));
    CHECK_FALSE(internetLoopbackService("https://example.com"));
    CHECK(internetBindEndpoint(true, "http://127.0.0.1:8787") == "127.0.0.1:23460");
    CHECK(internetBindEndpoint(false, "http://127.0.0.1:8787") == "127.0.0.1:0");
    CHECK(internetBindEndpoint(true, "https://example.com") == "0.0.0.0:23460");
    CHECK(internetBindEndpoint(false, "https://example.com") == "0.0.0.0:0");
    CHECK(internetSessionErrorText("ENet host creation failed").find("in use") != std::string::npos);
    CHECK(internetSessionErrorText("") == "The internet game stopped.");
}

TEST_CASE("NetInternetMatch/STUN servers can be overridden by the environment for a local test") {
#ifdef _WIN32
    _putenv_s("MC2_MP_STUN", "127.0.0.1:3478,127.0.0.1:3479");
#else
    setenv("MC2_MP_STUN", "127.0.0.1:3478,127.0.0.1:3479", 1);
#endif
    CHECK(internetStunServers() == std::vector<std::string>{"127.0.0.1:3478", "127.0.0.1:3479"});
#ifdef _WIN32
    _putenv_s("MC2_MP_STUN", "");
#else
    unsetenv("MC2_MP_STUN");
#endif
}

TEST_CASE("NetInternetMatch/the open games list marks versions and mods, refreshes every 10 s only while open, and stops") {
    FakeLobby lobby;
    InternetGames games(lobby, protocolVersion, "0123456789abcdef", "fedcba9876543210");
    games.start(1000);
    CHECK(lobby.lists == 1);
    CHECK(lobby.listProtos.back() == protocolVersion);
    LobbyEvent list;
    list.kind = LobbyEvent::Kind::Games;
    list.games = {
        gameRow("g1", "0123456789abcdef", "fedcba9876543210"),
        gameRow("g2", "0000000000000000", "fedcba9876543210"),
        gameRow("g3", "0123456789abcdef", "0000000000000000"),
        gameRow("g4", "0123456789abcdef", ""),
    };
    lobby.push(std::move(list));
    games.tick(1000);
    REQUIRE(games.rows().size() == 4);
    CHECK(games.rows()[0].stateText == "same version");
    CHECK(games.rows()[0].joinable);
    CHECK(games.rows()[1].stateText == "other version");
    CHECK_FALSE(games.rows()[1].joinable);
    CHECK(games.rows()[2].stateText == "other mods");
    CHECK_FALSE(games.rows()[2].joinable);
    CHECK(games.rows()[3].stateText == "same version");   // an omitted mods field means the zero hash
    CHECK(games.rows()[3].joinable);
    games.tick(10999);
    CHECK(lobby.lists == 1);
    games.tick(11000);
    CHECK(lobby.lists == 2);
    lobby.push(errorEvent("network", "The list service cannot be reached."));
    games.tick(11001);
    CHECK(games.error() == "The list service cannot be reached.");
    games.refresh(12000);
    CHECK(lobby.lists == 3);
    games.stop();
    CHECK(lobby.cancels == 1);
    games.tick(50000);
    CHECK(lobby.lists == 3);
    CHECK(games.rows().empty());
}

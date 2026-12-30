// Trigger paths: code/net/lobby_client.*.
#include "doctest.h"
#include "net/lobby_client.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SockT = SOCKET;
static void closeSock(SockT s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SockT = int;
static void closeSock(SockT s) { close(s); }
#endif
using namespace mc2::net;
using namespace std::chrono_literals;

namespace {
struct Reply { int status = 200; std::string body; int delayMs = 0; bool silent = false; };

// A small HTTP server on 127.0.0.1 (a port the system picks): one request per connection, the answer from the handler.
class TestServer {
public:
    explicit TestServer(std::function<Reply(const std::string&, const std::string&, const std::string&)> handler) : handler_(std::move(handler)) {
#ifdef _WIN32
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
        listen_ = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(listen_, reinterpret_cast<sockaddr*>(&a), sizeof a);
        socklen_t len = sizeof a;
        getsockname(listen_, reinterpret_cast<sockaddr*>(&a), &len);
        port_ = ntohs(a.sin_port);
        listen(listen_, 8);
        thread_ = std::thread([this] { accept(); });
    }
    ~TestServer() {
        stop_ = true;
#ifndef _WIN32
        shutdown(listen_, SHUT_RDWR);   // closing alone does not release a blocked accept on Linux
#endif
        closeSock(listen_);
        thread_.join();
        for (auto& t : workers_) t.join();
    }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(port_); }
    int connections() const { return connections_; }
private:
    void accept() {
        for (;;) {
            SockT c = ::accept(listen_, nullptr, nullptr);
            if (stop_ || c == static_cast<SockT>(-1)) return;
            ++connections_;
            workers_.emplace_back([this, c] { serve(c); });
        }
    }
    void serve(SockT c) {
        std::string in;
        char buf[4096];
        std::size_t headEnd = std::string::npos, need = 0;
        while (headEnd == std::string::npos || in.size() < headEnd + 4 + need) {
            const int n = recv(c, buf, sizeof buf, 0);
            if (n <= 0) { closeSock(c); return; }
            in.append(buf, n);
            if (headEnd == std::string::npos && (headEnd = in.find("\r\n\r\n")) != std::string::npos) {
                const auto cl = in.find("Content-Length:");
                if (cl != std::string::npos && cl < headEnd) need = std::strtoul(in.c_str() + cl + 15, nullptr, 10);
            }
        }
        const auto sp1 = in.find(' '), sp2 = in.find(' ', sp1 + 1);
        Reply r = handler_(in.substr(0, sp1), in.substr(sp1 + 1, sp2 - sp1 - 1), in.substr(headEnd + 4));
        for (int waited = 0; waited < (r.silent ? 20000 : r.delayMs) && !stop_; waited += 20) std::this_thread::sleep_for(20ms);
        if (!r.silent) {
            const std::string out = "HTTP/1.1 " + std::to_string(r.status) + " X\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(r.body.size()) + "\r\nConnection: close\r\n\r\n" + r.body;
            send(c, out.data(), static_cast<int>(out.size()), 0);
        }
        closeSock(c);
    }
    std::function<Reply(const std::string&, const std::string&, const std::string&)> handler_;
    SockT listen_;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<int> connections_{0};
    std::thread thread_;
    std::vector<std::thread> workers_;
};

std::vector<LobbyEvent> waitEvents(LobbyClient& c, std::chrono::milliseconds limit = 5000ms) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < end) {
        auto ev = c.poll();
        if (!ev.empty()) return ev;
        std::this_thread::sleep_for(10ms);
    }
    return {};
}
const std::string hex16 = "0123456789abcdef";
LobbyEvent firstOf(const std::string& body, int status = 200) {
    TestServer server([&](const std::string&, const std::string&, const std::string&) { return Reply{status, body}; });
    LobbyClient c(server.url());
    c.list(12);
    auto ev = waitEvents(c);
    REQUIRE(ev.size() == 1);
    return ev[0];
}
}

TEST_CASE("NetLobbyClient/text is cleaned and a code takes small letters, blanks and hyphen") {
    CHECK(lobbyCleanText(std::string("  a\x01" "b\xE2\x80\xAE" "c\xC0\xAF" "d\x7F" "e  "), 48) == "abcde");   // control, bidi override, invalid bytes
    CHECK(lobbyCleanText("abcdefghij", 4) == "abcd");
    CHECK(lobbyNormalizeCode("k7q f2m") == "K7Q-F2M");
    CHECK(lobbyNormalizeCode("K7Q-F2M") == "K7Q-F2M");
    CHECK(lobbyNormalizeCode("K7Q-F2").empty());
    CHECK(lobbyNormalizeCode("K7Q-F20").empty());
    CHECK(lobbyNormalizeCode("K7Q-F2O").empty());
}

TEST_CASE("NetLobbyClient/no contact before the first call") {
    TestServer server([](const std::string&, const std::string&, const std::string&) { return Reply{200, "{}"}; });
    { LobbyClient c(server.url()); std::this_thread::sleep_for(100ms); }
    CHECK(server.connections() == 0);
}

TEST_CASE("NetLobbyClient/missing service is a list error and cancel clears it") {
    LobbyClient c("");
    c.list(12);
    auto ev = c.poll();
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].kind == LobbyEvent::Kind::ListError);
    CHECK(ev[0].errorCode == "no_service");
    c.list(12);
    c.cancel();
    CHECK(c.poll().empty());
    LobbyClient invalid("http://example.com");   // plain http to another host is no address
    invalid.list(12);
    CHECK(invalid.poll()[0].errorCode == "no_service");
}

TEST_CASE("NetLobbyClient/list, host with a guest, join by code, close") {
    std::atomic<int> waits{0};
    std::string closed, hostBody, joinBody, lastWait;
    std::mutex m;
    TestServer server([&](const std::string& method, const std::string& path, const std::string& body) {
        std::lock_guard lk(m);
        if (method == "GET" && path == "/v1/games?proto=12")
            return Reply{200, R"({"games":[{"id":"g1","name":"Ann‮\u0001 the very long name of a host","mission":"mc2_01","title":"T","build":"0123456789abcdef","mods":"0123456789abcdef","age":5}]})"};
        if (path == "/v1/games") { hostBody = body; return Reply{200, R"({"id":"g1","code":"K7QF2M","token":"tok-1","wait":25})"}; }
        if (path == "/v1/games/g1/wait") lastWait = body;
        if (path == "/v1/games/g1/wait") return waits++ == 0 ? Reply{200, R"({"guests":[{"guest":"x1","address":"203.0.113.5:23460","local":["192.168.1.7:23460"]}]})"} : Reply{200, R"({"guests":[]})"};
        if (path == "/v1/join") { joinBody = body; return Reply{200, R"({"address":"198.51.100.2:5000","local":["10.0.0.4:5000"],"guest":"x1"})"}; }
        if (path == "/v1/games/g1/close") { closed = body; return Reply{200, "{}"}; }
        return Reply{404, R"({"error":"not_found"})"};
    });
    LobbyClient c(server.url());
    c.list(12);
    auto ev = waitEvents(c);
    REQUIRE(ev.size() == 1);
    REQUIRE(ev[0].kind == LobbyEvent::Kind::Games);
    REQUIRE(ev[0].games.size() == 1);
    CHECK(ev[0].games[0].name == "Ann the very long name o");   // cleaned and cut to 24
    CHECK(ev[0].games[0].age == 5);
    LobbyHostRequest h;
    h.proto = 12; h.build = hex16; h.name = "Ann"; h.port = 23460;
    c.host(h);
    ev = waitEvents(c);
    REQUIRE(ev.size() >= 1);
    REQUIRE(ev[0].kind == LobbyEvent::Kind::Hosted);
    CHECK(ev[0].hosted.code == "K7Q-F2M");
    if (ev.size() == 1) ev = waitEvents(c);
    REQUIRE(ev.back().kind == LobbyEvent::Kind::Guests);
    CHECK(ev.back().guests[0].address == "203.0.113.5:23460");
    LobbyJoinRequest j;
    j.proto = 12; j.build = hex16; j.code = "k7q f2m"; j.port = 23460;
    j.local = {"203.0.113.7:23460", "100.64.0.9:23460", "192.168.1.9:23460", "10.0.0.7:23460"};   // a public and a tunnel address stay here
    j.udp = "203.0.113.7:23460";
    c.join(j);
    ev = waitEvents(c);
    while (!ev.empty() && ev[0].kind != LobbyEvent::Kind::Joined) ev = waitEvents(c);
    REQUIRE(!ev.empty());
    CHECK(ev[0].joined.address == "198.51.100.2:5000");
    for (int i = 0; i < 400; ++i) {   // the next wait names the guest; close only after it reached the server
        { std::lock_guard lk(m); if (lastWait.find("x1") != std::string::npos) break; }
        std::this_thread::sleep_for(10ms);
    }
    c.closeHosted();
    for (int i = 0; i < 300 && c.busy(); ++i) std::this_thread::sleep_for(10ms);
    std::lock_guard lk(m);
    CHECK(hostBody.find(R"("local":[])") != std::string::npos);
    CHECK(joinBody.find(R"("local":["192.168.1.9:23460","10.0.0.7:23460"])") != std::string::npos);
    CHECK(closed.find(R"("token":"tok-1")") != std::string::npos);
    CHECK(lastWait.find(R"("seen":["x1"])") != std::string::npos);   // a guest already given is named, so it is not sent again
    CHECK(joinBody.find("\"code\":\"K7Q-F2M\"") != std::string::npos);
    CHECK(joinBody.find(R"("udp":"203.0.113.7")") != std::string::npos);
    CHECK(hostBody.find("udp") == std::string::npos);   // no STUN answer: nothing to say
}

TEST_CASE("NetLobbyClient/list reads the optional private flag and refuses a non-boolean") {
    auto open = firstOf(R"({"games":[{"id":"g1","name":"a","build":"0123456789abcdef","private":false}]})");
    REQUIRE(open.kind == LobbyEvent::Kind::Games);
    REQUIRE(open.games.size() == 1);
    CHECK_FALSE(open.games[0].isPrivate);
    auto hidden = firstOf(R"({"games":[{"id":"g1","name":"a","build":"0123456789abcdef","private":true}]})");
    REQUIRE(hidden.kind == LobbyEvent::Kind::Games);
    REQUIRE(hidden.games.size() == 1);
    CHECK(hidden.games[0].isPrivate);
    CHECK(firstOf(R"({"games":[{"id":"g1","name":"a","build":"0123456789abcdef","private":"yes"}]})").errorCode == "bad_response");
}

TEST_CASE("NetLobbyClient/broken, too long, 404, 429 and wrong answers are plain errors") {
    CHECK(firstOf("{\"games\":[{").errorCode == "bad_response");
    CHECK(firstOf("[1,2]").errorCode == "bad_response");
    CHECK(firstOf(R"({"games":[{"id":"../x","name":"a","build":"0123456789abcdef"}]})").errorCode == "bad_response");
    CHECK(firstOf(std::string(40000, 'x')).errorCode == "too_long");
    CHECK(firstOf(std::string(200, '[') + std::string(200, ']')).errorCode == "bad_response");
    CHECK(firstOf(R"({"error":"not_found"})", 404).errorCode == "not_found");
    CHECK(firstOf("{}", 302).errorCode == "bad_response");
    CHECK(firstOf(R"({"error":"closed"})", 503).errorCode == "closed");   // a closed list is not a broken connection
    CHECK(firstOf("{}", 503).errorCode == "server");
    TestServer server([](const std::string&, const std::string&, const std::string&) { return Reply{429, "{}"}; });
    LobbyClient c(server.url());
    c.list(12);
    auto ev = waitEvents(c);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].kind == LobbyEvent::Kind::ListError);
    CHECK(ev[0].errorCode == "too_many");
    CHECK(c.backoffSeconds() == 2);
    CHECK(server.connections() == 1);
}

TEST_CASE("NetLobbyClient/a silent server times out and a cancel ends a waiting request within a second") {
    TestServer server([](const std::string&, const std::string& path, const std::string&) {
        if (path == "/v1/games") return Reply{200, R"({"id":"g1","code":"K7QF2M","token":"t"})"};
        return Reply{200, "{}", 0, true};
    });
    LobbyClient c(server.url());
    c.setLimits(1, 30);
    c.list(12);
    auto ev = waitEvents(c, 4000ms);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].errorCode == "timeout");
    LobbyClient d(server.url());
    d.setLimits(5, 30);
    LobbyHostRequest h;
    h.proto = 12; h.build = hex16; h.port = 23460;
    d.host(h);
    ev = waitEvents(d);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].kind == LobbyEvent::Kind::Hosted);
    std::this_thread::sleep_for(300ms);   // the waiting request is open now
    const auto t0 = std::chrono::steady_clock::now();
    d.cancel();
    while (d.busy() && std::chrono::steady_clock::now() - t0 < 5s) std::this_thread::sleep_for(5ms);
    CHECK(std::chrono::steady_clock::now() - t0 < 1s);
    CHECK(d.poll().empty());
}

TEST_CASE("NetLobbyClient/a forgotten game is registered again with a new code") {
    std::atomic<int> posts{0};
    TestServer server([&](const std::string&, const std::string& path, const std::string&) {
        if (path == "/v1/games") return posts++ == 0 ? Reply{200, R"({"id":"g1","code":"K7QF2M","token":"t"})"} : Reply{200, R"({"id":"g2","code":"ABCDEF","token":"u"})"};
        if (path == "/v1/games/g1/wait") return Reply{404, R"({"error":"not_found"})"};
        return Reply{200, R"({"guests":[]})", 100};
    });
    LobbyClient c(server.url());
    LobbyHostRequest h;
    h.proto = 12; h.build = hex16; h.port = 23460;
    c.host(h);
    std::vector<LobbyEvent> all;
    for (int i = 0; i < 4 && all.size() < 3; ++i) for (auto& e : waitEvents(c)) all.push_back(e);
    REQUIRE(all.size() >= 3);
    CHECK(all[0].hosted.code == "K7Q-F2M");
    CHECK(all[1].kind == LobbyEvent::Kind::Reopening);
    CHECK(all[2].hosted.code == "ABC-DEF");
}

TEST_CASE("NetLobbyClient/a forgotten game that cannot be registered again ends with an error and a Closed") {
    std::atomic<int> posts{0};
    TestServer server([&](const std::string&, const std::string& path, const std::string&) {
        if (path == "/v1/games") return posts++ == 0 ? Reply{200, R"({"id":"g1","code":"K7QF2M","token":"t"})"} : Reply{429, R"({"error":"too_many"})"};
        if (path == "/v1/games/g1/wait") return Reply{404, R"({"error":"not_found"})"};
        return Reply{200, R"({"guests":[]})", 100};
    });
    LobbyClient c(server.url());
    LobbyHostRequest h;
    h.proto = 12; h.build = hex16; h.port = 23460;
    c.host(h);
    std::vector<LobbyEvent> all;
    for (int i = 0; i < 6 && all.size() < 4; ++i) for (auto& e : waitEvents(c)) all.push_back(e);
    REQUIRE(all.size() >= 4);
    CHECK(all[0].kind == LobbyEvent::Kind::Hosted);
    CHECK(all[1].kind == LobbyEvent::Kind::Reopening);
    CHECK(all[2].kind == LobbyEvent::Kind::Error);
    CHECK(all[2].errorCode == "too_many");
    CHECK(all[3].kind == LobbyEvent::Kind::Closed);
}

TEST_CASE("NetLobbyClient/cancel closes a late registration and drops unsent ones") {
    std::atomic<int> posts{0}, closes{0};
    TestServer server([&](const std::string&, const std::string& path, const std::string& body) {
        if (path == "/v1/games") {
            if (++posts == 1) return Reply{200, R"({"id":"old","code":"K7QF2M","token":"first"})", 400};
            return Reply{200, R"({"id":"new","code":"ABCDEF","token":"second"})"};
        }
        if (path == "/v1/games/old/close" && body.find("first") != std::string::npos) ++closes;
        return Reply{200, R"({"guests":[]})"};
    });
    LobbyClient c(server.url());
    LobbyHostRequest h; h.build = hex16; h.port = 23460;
    c.host(h);
    for (int i = 0; i < 200 && !posts; ++i) std::this_thread::sleep_for(5ms);
    REQUIRE(posts.load() == 1);
    c.closeHosted();
    c.host(h);
    c.closeHosted();
    c.host(h);
    const auto events = waitEvents(c);
    REQUIRE(events.size() == 1);
    CHECK(events[0].hosted.id == "new");
    CHECK(posts.load() == 2);
    CHECK(closes.load() == 1);
}

TEST_CASE("NetLobbyClient/refresh coalesces and a cancelled list cannot publish its error") {
    TestServer server([](const std::string&, const std::string&, const std::string&) { return Reply{503, "{}", 200}; });
    LobbyClient c(server.url());
    for (int i = 0; i < 10; ++i) c.list(12);
    auto events = waitEvents(c);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == LobbyEvent::Kind::ListError);
    for (int i = 0; i < 100 && c.busy(); ++i) std::this_thread::sleep_for(5ms);
    CHECK_FALSE(c.busy());
    c.list(12);
    c.cancel();
    CHECK_FALSE(c.busy());
    CHECK(c.poll().empty());
    CHECK(server.connections() == 1);
}

TEST_CASE("NetLobbyClient/advertised wait gets time and only the last eight guests are acknowledged") {
    std::atomic<int> waits{0};
    std::atomic<bool> bounded{false};
    TestServer server([&](const std::string&, const std::string& path, const std::string& body) {
        if (path == "/v1/games") return Reply{200, R"({"id":"g","code":"ABCDEF","token":"t","wait":50})"};
        const int n = ++waits;
        if (n == 3) bounded = body.find(R"("seen":["2","3","4","5","6","7","8","9"])") != std::string::npos;
        std::string guests;
        for (int i = n == 1 ? 1 : 9; i <= (n == 1 ? 8 : 9); ++i) {
            if (!guests.empty()) guests += ",";
            guests += R"({"guest":)" + std::to_string(i) + R"(,"address":"203.0.113.9:4000"})";
        }
        return Reply{200, R"({"guests":[)" + guests + "]}", n == 1 ? 1200 : 0};
    });
    LobbyClient c(server.url());
    c.setLimits(2, 1);
    LobbyHostRequest h; h.build = hex16; h.port = 23460;
    c.host(h);
    for (int i = 0; i < 600 && !bounded; ++i) std::this_thread::sleep_for(10ms);
    CHECK(bounded.load());
    for (const auto& e : c.poll()) CHECK(e.kind != LobbyEvent::Kind::Error);
}

TEST_CASE("NetLobbyClient/cancelling and destroying again and again with a request in flight leaves nothing behind") {
    TestServer server([](const std::string&, const std::string&, const std::string&) { return Reply{200, "{}", 0, true}; });
    for (int i = 0; i < 15; ++i) {
        LobbyClient c(server.url());
        c.list(12);
        std::this_thread::sleep_for(std::chrono::milliseconds(5 * (i % 4)));
        const auto t0 = std::chrono::steady_clock::now();
        if (i % 2) {
            c.cancel();
            while (c.busy() && std::chrono::steady_clock::now() - t0 < 2s) std::this_thread::sleep_for(5ms);
        }
        CHECK(std::chrono::steady_clock::now() - t0 < 1s);
    }   // the destructor aborts a request still in flight
}

TEST_CASE("NetLobbyClient/a failed IPv4 attempt on a line with only IPv6 keeps the IPv4-only message") {
    CHECK(lobbyFailureCode(7, true) == "ipv4_only");    // connect failed, the host answers over IPv6
    CHECK(lobbyFailureCode(6, true) == "ipv4_only");    // no IPv4 address found
    CHECK(lobbyFailureCode(7, false) == "network");
    CHECK(lobbyFailureCode(28, false) == "timeout");
    CHECK(lobbyProbesIpv6(7, 0, 0, false, false));     // no route over IPv4
    CHECK(lobbyProbesIpv6(28, 0, 0, false, false));    // blackholed IPv4 route: timed out before any connect
    CHECK_FALSE(lobbyProbesIpv6(28, 0, 1500, false, false));   // connected, then no answer: not an IPv6 matter
    CHECK_FALSE(lobbyProbesIpv6(7, 0, 0, true, false));        // through a proxy the probe would take another route
    CHECK_FALSE(lobbyProbesIpv6(35, 0, 0, false, false));      // a TLS failure
    CHECK_FALSE(lobbyProbesIpv6(7, 0, 0, false, true));   // IPv4 answered before: a hiccup, never "only IPv6"
}

TEST_CASE("NetLobbyClient/relay: relay:1 is sent, ticket and gameId are read, 202 asks again, 200 gives the credentials, a refusal is final") {
    const std::string ticket(32, 'a'), game = "00000000000000b1", guest = "00000000000000a1";
    std::string joinBody, relayBody;
    std::atomic<int> asks{0};
    std::mutex m;
    TestServer server([&](const std::string&, const std::string& path, const std::string& body) {
        std::lock_guard lk(m);
        if (path == "/v1/join") { joinBody = body; return Reply{200, R"({"address":"198.51.100.2:5000","guest":")" + guest + R"(","gameId":")" + game + R"(","relayTicket":")" + ticket + R"("})"}; }
        if (path == "/v1/relay") { relayBody = body; return asks++ == 0 ? Reply{202, "{}"} : Reply{200, R"({"username":"u1","credential":"c1"})"}; }
        return Reply{404, R"({"error":"not_found"})"};
    });
    LobbyClient c(server.url());
    LobbyJoinRequest j;
    j.proto = 12; j.build = hex16; j.id = "g1"; j.port = 23460;
    c.join(j);
    auto ev = waitEvents(c);
    REQUIRE(ev.size() == 1); REQUIRE(ev[0].kind == LobbyEvent::Kind::Joined);
    CHECK(ev[0].joined.gameId == game); CHECK(ev[0].joined.relayTicket == ticket);
    c.relay({game, guest, ticket, {}});
    ev = waitEvents(c);
    REQUIRE(ev.size() == 1); REQUIRE(ev[0].kind == LobbyEvent::Kind::Relay);
    CHECK(ev[0].relay.again); CHECK(ev[0].relay.username.empty());
    c.relay({game, guest, ticket, "203.0.113.5:49000"});
    ev = waitEvents(c);
    REQUIRE(ev.size() == 1);
    CHECK_FALSE(ev[0].relay.again); CHECK(ev[0].relay.username == "u1"); CHECK(ev[0].relay.credential == "c1");
    {
        std::lock_guard lk(m);
        CHECK(joinBody.find(R"("relay":1)") != std::string::npos);
        CHECK(relayBody.find(R"("offer":"203.0.113.5:49000")") != std::string::npos);
    }
    // A refusal (503 "closed"): final, no credentials.
    TestServer off([&](const std::string&, const std::string&, const std::string&) { return Reply{503, R"({"error":"closed"})"}; });
    LobbyClient d(off.url());
    d.relay({game, guest, ticket, {}});
    ev = waitEvents(d);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].relay.unavailable); CHECK_FALSE(ev[0].relay.again);
    // An old service has no ticket in its join answer and no endpoint (404): the direct way as before.
    TestServer old([&](const std::string&, const std::string& path, const std::string&) {
        if (path == "/v1/join") return Reply{200, R"({"address":"198.51.100.2:5000","guest":"00000000000000a1"})"};
        return Reply{404, R"({"error":"not_found"})"};
    });
    LobbyClient e(old.url());
    e.join(j);
    ev = waitEvents(e);
    REQUIRE(ev.size() == 1); CHECK(ev[0].joined.relayTicket.empty()); CHECK(ev[0].joined.gameId.empty());
    e.relay({game, guest, ticket, {}});
    ev = waitEvents(e);
    REQUIRE(ev.size() == 1); CHECK(ev[0].relay.unavailable);
    e.relay({game, guest, "not a ticket", {}});   // a call the client itself refuses is answered as a refusal, never silently dropped
    ev = waitEvents(e);
    REQUIRE(ev.size() == 1); CHECK(ev[0].relay.unavailable);
}

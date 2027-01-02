#pragma once
// Client of the list of open games (plans/MP-LOBBY-PROTOCOL-1226.md, "Service"). Own thread: no call blocks the game, the answers
// are fetched once per picture with poll(). Nothing is sent before the first request. Everything the service says is untrusted.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace mc2::net {
// The address of the service: https://host[/prefix]. MC2_MP_SERVICE overrides it for tests; an empty value there hides the internet part.
inline constexpr const char* lobbyServiceUrl = "https://mc2-lobby.mc2remastered.workers.dev";
inline constexpr std::size_t lobbyMaxAnswerBytes = 32 * 1024;

struct LobbyGame { std::string id, name, mission, title, build, mods; std::int64_t age = 0; bool isPrivate = false; };
struct LobbyHosted { std::string id, code, token; int wait = 25; };
// gameId and relayTicket: only when both players sent relay:1 and the service offers the relay; empty otherwise (the direct way as before).
struct LobbyGuest { std::string guest, address; std::vector<std::string> local; std::string gameId, relayTicket; };
struct LobbyJoined { std::string guest, address; std::vector<std::string> local; std::string gameId, relayTicket; };
// POST /v1/relay. The ticket and the credential are secrets: never logged, never saved.
struct LobbyRelayRequest { std::string gameId, guest, ticket, offer; };   // offer: the host publishing its relayed "ip:port"
struct LobbyRelayResult {
    std::string guest, username, credential, offer;   // username and credential for the host, offer for the guest
    bool published = false;
    bool again = false;         // 202 or a failed call: ask again
    bool unavailable = false;   // the service refuses the relay: no more asking
};

struct LobbyHostRequest {
    std::uint32_t proto = 0;
    std::string build, mods;              // 16 hex digits each
    std::string name, mission, title;     // name max 24 and title max 48 characters; cleaned and cut here
    bool isPrivate = false;
    int port = 0;                         // public UDP port from STUN
    std::vector<std::string> local;       // "ip:port" on the PC's own networks; only private ones are sent, four at most
    std::string udp;                      // "ip:port" the STUN server saw: a VPN can send web calls and game packets out by different addresses
};
struct LobbyJoinRequest {
    std::uint32_t proto = 0;
    std::string build, id, code;          // id or code; a code may use small letters, blanks and hyphen
    int port = 0;
    std::vector<std::string> local;       // as in LobbyHostRequest
    std::string udp;
};

struct LobbyEvent {
    enum class Kind { Games, ListError, Hosted, Reopening, Guests, Joined, Closed, Error, Relay } kind = Kind::Error;
    std::vector<LobbyGame> games;
    LobbyHosted hosted;
    std::vector<LobbyGuest> guests;
    LobbyJoined joined;
    LobbyRelayResult relay;
    std::string errorCode;                // bad_request, not_found, full, too_many, old_version, closed, ipv4_only, bad_code, no_service,
                                          // network, timeout, too_long, bad_response, server
    std::string errorText;                // one plain sentence
};

// Whether the list client itself sends this error code; the table is the client's own, so no second list can drift.
bool lobbyErrorKnown(std::string_view code);
// Screen text: no control, formatting or invalid characters, at most maxChars characters, no blanks at the ends.
std::string lobbyCleanText(std::string_view text, std::size_t maxChars);
// "k7q f2m" / "K7Q-F2M" -> "K7Q-F2M"; empty when it is not a code (6 characters without 0 O 1 I L).
std::string lobbyNormalizeCode(std::string_view text);
// The error code of a failed list request from libcurl's code, and whether the host answered over IPv6 after the IPv4 attempt failed before any answer.
std::string lobbyFailureCode(long curlCode, bool answersOverIpv6);
// Whether the IPv6 probe is worth making: a direct request (not through a proxy) that failed before any answer or connection.
bool lobbyProbesIpv6(long curlCode, long httpStatus, long long connectTimeUs, bool viaProxy, bool ipv4Reached);

class LobbyClient {
public:
    explicit LobbyClient(std::string address);
    ~LobbyClient();
    LobbyClient(const LobbyClient&) = delete;
    LobbyClient& operator=(const LobbyClient&) = delete;
    // Request timeout and minimum long poll timeout, in seconds.
    void setLimits(int requestSec, int waitSec);
    void list(std::uint32_t proto);
    // Registers, then keeps the waiting request open: Hosted, then Guests whenever a guest joined, until closeHosted().
    void host(const LobbyHostRequest& request);
    void join(const LobbyJoinRequest& request);
    void closeHosted();
    // One relay call; the answer comes as a Relay event. The caller keeps this on a client of its own: a waiting host request is not to be aborted for it.
    void relay(const LobbyRelayRequest& request);
    // Invalidates outstanding work. A registration already sent is closed if it succeeds.
    void cancel();
    std::vector<LobbyEvent> poll();
    bool busy() const;
    int backoffSeconds() const { return backoff_.load(); }
private:
    struct Job {
        enum class Kind { List, Host, Join, Wait, Close, Relay } kind = Kind::List;
        std::uint64_t gen = 0;
        LobbyHostRequest host;
        LobbyJoinRequest join;
        LobbyRelayRequest relay;
        std::uint32_t proto = 0;
        std::string id, token;
        std::vector<std::string> seen;   // Wait: guests already delivered
    };
    struct Http;
    void push(Job job);
    void cancelLocked();
    void queueClose(const LobbyHosted& host);
    void execute(const Job& job, std::uint64_t token);
    void reRegister(const Job& job);
    void emit(const Job& job, LobbyEvent event, int backOff = -1);   // backOff: -1 none (resets), 0 keep, 1 grow
    void run();
    void ensureThread();
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    std::vector<LobbyEvent> events_;
    std::thread thread_;
    bool stop_ = false, inFlight_ = false, hosting_ = false, listPending_ = false;
    Job::Kind active_ = Job::Kind::List;
    std::uint64_t gen_ = 0;
    int reregs_ = 0;
    std::atomic<int> backoff_{0};
    int requestSec_ = 10, waitSec_ = 0;
    std::chrono::steady_clock::time_point nextAllowed_{};
    std::chrono::steady_clock::time_point reregAllowed_{};   // earliest start of a re-register Host job; List and Join are not held by it
    const std::string address_;
    LobbyHosted hosted_;
    LobbyHostRequest hostRequest_;       // registered again when the service has forgotten the game
    std::vector<std::string> seen_;
    std::unique_ptr<Http> http_;
};
}

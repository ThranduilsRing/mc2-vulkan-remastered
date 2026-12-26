#pragma once
// Internet play from the co-op page: the list of open games, NAT discovery, the meeting, and the hand-off to the
// normal lobby. No drawing and no wall clock: every call takes the time in milliseconds and the pieces are
// interfaces, so the unit test can walk every state.
#include "lobby_client.h"
#include "session.h"
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::net {
inline constexpr std::size_t internetNameChars = 24;
inline constexpr std::uint32_t internetNatWaitMs = 3000;
inline constexpr std::uint32_t internetListRefreshMs = 10000;

// The player name for the list: cleaned, at most 24 characters, "Player" when there is none.
std::string internetPlayerName(std::string_view configured);
// The 16 hex digits of a guest id ("00000000000000ab" or upper case) as the meeting number.
std::optional<std::uint64_t> internetMeetingNumber(std::string_view guest);
// The same number as exactly 16 lower case hex digits.
std::string internetMeetingNumberText(std::uint64_t number);
// Local addresses first, then the service's public address; valid unique "ip:port" entries only.
std::vector<std::string> internetMeetingAddresses(const std::string& publicAddress, const std::vector<std::string>& local);
// MC2_MP_STUN (or MC2_MP_STUN_SERVERS): "host:port[,host:port]"; one server stands in for both.
std::vector<std::string> internetStunServersFromEnv(std::string_view value);
std::vector<std::string> internetStunServers();
// The internet test service runs on loopback; both copies then bind 127.0.0.1 and no firewall question appears.
bool internetLoopbackService(std::string_view serviceAddress);
std::string internetBindEndpoint(bool host, std::string_view serviceAddress);
// A plain sentence for a transport failure.
std::string internetSessionErrorText(std::string_view error);

class InternetSession {
public:
    virtual ~InternetSession() = default;
    virtual void openForMeeting(bool host, std::string_view bindEndpoint, Identity identity, SimFiles files, std::string cacheBase) = 0;
    virtual void natStart(const std::vector<std::string>& stunServers, bool routerPort) = 0;
    virtual Session::NatReport natReport() const = 0;
    virtual void meet(std::uint64_t number, std::vector<std::string> addresses) = 0;
    virtual Session::MeetingReport meetingReport() const = 0;
    virtual void natCancel() = 0;
    virtual std::string localEndpoint() const = 0;
    virtual bool connected() const = 0;
    virtual std::string error() const = 0;
};

class SessionInternet final : public InternetSession {
public:
    explicit SessionInternet(Session& session) : session_(session) {}
    void openForMeeting(bool host, std::string_view bindEndpoint, Identity identity, SimFiles files, std::string cacheBase) override {
        session_.openForMeeting(host, bindEndpoint, std::move(identity), std::move(files), std::move(cacheBase));
    }
    void natStart(const std::vector<std::string>& stunServers, bool routerPort) override { session_.natStart(stunServers, routerPort); }
    Session::NatReport natReport() const override { return session_.natReport(); }
    void meet(std::uint64_t number, std::vector<std::string> addresses) override { session_.meet(number, std::move(addresses)); }
    Session::MeetingReport meetingReport() const override { return session_.meetingReport(); }
    void natCancel() override { session_.natCancel(); }
    std::string localEndpoint() const override { return session_.localEndpoint(); }
    bool connected() const override { return session_.connected(); }
    std::string error() const override { return session_.error(); }
private:
    Session& session_;
};

class InternetLobby {
public:
    virtual ~InternetLobby() = default;
    virtual void list(std::uint32_t proto) = 0;
    virtual void host(const LobbyHostRequest& request) = 0;
    virtual void join(const LobbyJoinRequest& request) = 0;
    virtual void closeHosted() = 0;
    virtual void cancel() = 0;
    virtual std::vector<LobbyEvent> poll() = 0;
};

class LobbyClientInternet final : public InternetLobby {
public:
    explicit LobbyClientInternet(LobbyClient& client) : client_(client) {}
    void list(std::uint32_t proto) override { client_.list(proto); }
    void host(const LobbyHostRequest& request) override { client_.host(request); }
    void join(const LobbyJoinRequest& request) override { client_.join(request); }
    void closeHosted() override { client_.closeHosted(); }
    void cancel() override { client_.cancel(); }
    std::vector<LobbyEvent> poll() override { return client_.poll(); }
private:
    LobbyClient& client_;
};

struct InternetMatchSetup {
    std::string bindEndpoint;
    Identity identity;
    SimFiles files;
    std::string cacheBase;
    std::uint32_t proto = protocolVersion;
    std::string build, mods;
    std::string name, mission, title;
    std::vector<std::string> localIps;
    std::vector<std::string> stunServers;
    bool routerPort = true;
};

// Host: openForMeeting -> natStart -> host in the list -> Guests: meet -> Reached -> normal lobby.
// Guest: openForMeeting -> natStart -> join -> Joined: meet -> Reached -> ENet connects -> normal lobby.
class InternetMatch {
public:
    enum class State { Idle, NatWait, HostRegistering, HostWaiting, HostMeeting, GuestJoining, GuestMeeting, Reached, Failed, Closed };
    InternetMatch(InternetSession& session, InternetLobby& lobby);
    InternetMatch(const InternetMatch&) = delete;
    InternetMatch& operator=(const InternetMatch&) = delete;
    void host(std::uint64_t nowMs, InternetMatchSetup setup, bool onlyWithCode);
    void joinCode(std::uint64_t nowMs, InternetMatchSetup setup, std::string_view code);
    void joinId(std::uint64_t nowMs, InternetMatchSetup setup, std::string_view id);
    void tick(std::uint64_t nowMs);
    // Closing the page, start of the match or quit: close the hosted entry, stop NAT and meeting, no more sends.
    void cancel();
    State state() const { return state_; }
    bool active() const { return state_ != State::Idle && state_ != State::Closed; }
    bool hosts() const { return hosting_; }
    bool onlyWithCode() const { return onlyWithCode_; }
    bool waiting() const;
    bool reached() const { return state_ == State::Reached; }
    const std::string& code() const { return code_; }
    const std::string& statusText() const { return status_; }
    const std::string& error() const { return error_; }
    const std::string& notice() const { return notice_; }
private:
    void start(std::uint64_t nowMs, bool host);
    void startHostRequest(std::uint64_t nowMs);
    void startJoinRequest(std::uint64_t nowMs);
    void startGuestMeeting(const LobbyGuest& guest);
    void processEvents();
    void fail(std::string message);
    void serviceError(const LobbyEvent& event);
    int reportedPort() const;
    std::vector<std::string> localEndpoints() const;

    InternetSession& session_;
    InternetLobby& lobby_;
    State state_ = State::Idle;
    bool hosting_ = false, onlyWithCode_ = false, hostRequested_ = false, joinRequested_ = false, joinCode_ = false;
    std::string code_, status_, error_, notice_, joinTarget_;
    std::uint64_t began_ = 0, natBegan_ = 0;
    InternetMatchSetup setup_;
    std::deque<LobbyGuest> guests_;
};

// The open games list: latest rows with "same version", "other version" or "other mods"; refreshes every 10 s
// while open (the page calls stop when it closes).
class InternetGames {
public:
    InternetGames(InternetLobby& lobby, std::uint32_t proto, std::string localBuild, std::string localMods);
    void start(std::uint64_t nowMs);
    void stop();
    void refresh(std::uint64_t nowMs);
    void tick(std::uint64_t nowMs);
    bool open() const { return open_; }
    const std::vector<InternetGameRow>& rows() const { return rows_; }
    const std::string& error() const { return error_; }
private:
    void rebuild(std::vector<LobbyGame> games);
    InternetLobby& lobby_;
    std::uint32_t proto_ = 0;
    std::string build_, mods_;
    bool open_ = false, waiting_ = false;
    std::uint64_t lastRequest_ = 0;
    std::vector<InternetGameRow> rows_;
    std::string error_;
};
}

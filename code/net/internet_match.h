#pragma once
// The path of an internet match as one small state machine (plans/MP-LOBBY-PROTOCOL-1226.md, "Path of a match"). No drawing, no clock of
// its own, no socket: the list service and the meeting pieces come in through two small interfaces, so the unit test walks every step.
#include "lobby_client.h"
#include "session.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace mc2::net {
// The list service as the machine uses it (LobbyClient is the real one).
class InternetService {
public:
    virtual ~InternetService() = default;
    virtual void list(std::uint32_t proto) = 0;
    virtual void host(const LobbyHostRequest& request) = 0;
    virtual void join(const LobbyJoinRequest& request) = 0;
    virtual void closeHosted() = 0;
    virtual void cancel() = 0;
    // The relay call of a meeting (answer: a Relay event in poll()), and the end of every call still open. Defaults: a service without a relay.
    virtual void relay(const LobbyRelayRequest&) {}
    virtual void cancelRelay() {}
    virtual std::vector<LobbyEvent> poll() = 0;
    virtual bool busy() const = 0;
};
// The ENet socket's side of a meeting (Session is the real one).
class InternetNat {
public:
    virtual ~InternetNat() = default;
    virtual bool ready() = 0;                                  // the socket is open
    // The socket is not open yet but is being opened (the lobby still reads the match files): Opening waits for that without a limit.
    virtual bool opening() { return false; }
    virtual std::uint16_t localPort() = 0;                     // its UDP port
    virtual bool peerPresent() = 0;
    virtual void natStart() = 0;
    virtual Session::NatReport natReport() = 0;
    virtual void meet(std::uint64_t number, std::vector<std::string> partner) = 0;
    // The same, and the relay may carry the match when no direct way answers (both players sent relay:1).
    virtual void meetWithRelay(std::uint64_t number, std::vector<std::string> partner) { meet(number, std::move(partner)); }
    // Host: the credentials of the list service. Guest: the relayed address of the host.
    virtual void configureRelay(TurnCredentials, std::string_view) {}
    virtual Session::MeetingReport meetingReport() = 0;
    virtual void natCancel() = 0;
    // PLAY NOW opens a meeting lobby once it knows whether this PC joins or hosts.
    virtual void openLobby(bool, std::string_view, std::string_view) {}
};

// The real service: a LobbyClient (own thread, started by the first request).
std::unique_ptr<InternetService> makeLobbyService(std::string address);

enum class GameState { Same, OtherVersion, OtherMods };
// A listed game against this copy of the game (16 hex digits each): version first, then mods.
GameState gameState(const LobbyGame& game, std::string_view build, std::string_view mods);
const char* gameStateText(GameState state);
// One plain sentence for a service error code.
std::string internetErrorText(const std::string& code, const std::string& fallback);
// The 16 hex digits of a guest as the number of the meeting; false when it is not 16 hex digits.
bool meetingNumber(std::string_view guest, std::uint64_t& number);
// The name sent to the service: the player's name or "Player", at most 24 characters, clean.
std::string internetPlayerName(std::string_view name);
// PLAY NOW's choice: the oldest public open game of the same build and mods, never our own, never private, never already tried.
const LobbyGame* playNowPick(const std::vector<LobbyGame>& games, std::string_view build, std::string_view mods,
                             const std::set<std::string>& ownIds, const std::set<std::string>& triedIds);
inline constexpr const char* playNowNoGameNotice = "No open game. Yours is in the list; waiting for a player.";

// One line each for a player's report: what the address search and the relay tried, never an address, port, name or credential.
std::string stunLogLine(const Session::NatReport& report, std::uint32_t waitedMs);
std::string relayLogLine(bool offered, bool unavailable, const Session::MeetingReport& report);
// reason: a label of the relay server's refusal (Session::MeetingReport::turnFailure); any other text prints as "other".
std::string relayRefusalLine(std::string_view reason, std::uint32_t afterMs);

class InternetMatch {
public:
    enum class Phase { Idle, Listing, Opening, Finding, Registering, Waiting, Joining, Meeting, Connected, Failed };
    struct Setup {
        std::uint32_t proto = 0;
        std::string build, mods, name, mission, title;
        bool isPrivate = true;
        std::string id, code;    // guest: one of them
    };
    static constexpr std::uint32_t listEveryMs = 10000, publicPortWaitMs = 3000, portRefreshMs = 25000, relayEveryMs = 350;
    // Every phase either rests (Idle, Failed, Connected, Waiting with a code), waits for an answer somebody owes, or has a time limit.
    // Opening: this long with a socket that is neither open nor being opened, then it fails with its own sentence.
    static constexpr std::uint32_t openWaitMs = 5000;
    static constexpr const char* openFailedText = "The connection could not be opened. Press the button again to retry.";
    InternetMatch(InternetService& service, InternetNat& nat) : service_(service), nat_(nat) {}
    void startHost(Setup setup, std::uint32_t nowMs);
    void startGuest(Setup setup, std::uint32_t nowMs);
    // PLAY NOW: takes a fresh list, joins the oldest open game of the same build and mods, or hosts hostSetup in the open
    // list when there is none. A failed join tries the next game once, then hosts.
    void startPlayNow(Setup joinSetup, Setup hostSetup, std::uint32_t nowMs);
    // Closes the game at the service and stops the meeting; nothing is sent afterwards. Safe at every step and twice.
    void cancel();
    // As cancel() but touches nothing through the nat interface: for a destructor that may run after the session is gone.
    void abandon();
    // The list: on while the page is open; refreshes by itself every listEveryMs, and at once with refreshList().
    void setListing(bool on, std::uint32_t proto, std::uint32_t nowMs);
    void refreshList();
    void step(std::uint32_t nowMs);
    Phase phase() const { return phase_; }
    bool busy() const { return phase_ != Phase::Idle && phase_ != Phase::Failed && phase_ != Phase::Connected; }
    const std::string& code() const { return code_; }            // shown as K7Q-F2M, host only
    const std::string& status() const { return status_; }        // what is going on, one plain sentence
    const std::string& error() const { return error_; }          // Failed: why
    const std::string& notice() const { return serviceWarning_.empty() ? notice_ : serviceWarning_; }   // a failed meeting the host survives, or the service lost
    const std::vector<LobbyGame>& games() const { return games_; }
    void pick(const std::string& id) { picked_ = id; }
    const LobbyGame* picked() const;
    const std::string& listError() const { return listError_; }
    bool listed() const { return listed_; }
    bool hosting() const { return host_; }
    std::uint32_t meetingsFailed() const { return meetingsFailed_; }
    // The player's report of this attempt: fixed labels and counters, never an address, name, ticket or credential. Also printed to stderr.
    static constexpr std::size_t maxNotes = 40;
    void note(std::string line);
    const std::vector<std::string>& notes() const { return notes_; }
    // Changes on every note and on every new attempt, so a writer can tell a changed list from an unchanged one.
    std::uint32_t notesRevision() const { return notesRevision_; }
private:
    void resetNotes();
    void stopCurrent();
    void begin(Setup setup, bool host, std::uint32_t nowMs);
    void fail(std::string text, std::string_view label);
    void release();
    void playNowChoose(std::uint32_t nowMs);
    void playNowJoinFailed(std::uint32_t nowMs);
    void onEvent(const LobbyEvent& event, std::uint32_t nowMs);
    void startMeeting(const std::string& guest, const std::string& address, const std::vector<std::string>& local, const std::string& gameId, const std::string& ticket,
                      std::uint32_t nowMs);
    void relayStep(const Session::MeetingReport& report, std::uint32_t nowMs);
    void endRelay();
    void clearList();
    int chosenPort(const Session::NatReport& report) const;
    LobbyHostRequest hostRequest(int port) const;
    InternetService& service_;
    InternetNat& nat_;
    Phase phase_ = Phase::Idle;
    Setup setup_;
    bool host_ = false, registered_ = false, closed_ = false, serviceClosed_ = false, natOn_ = false, listed_ = false, listWanted_ = false, listNow_ = false;
    bool playNow_ = false;
    int playNowAttempts_ = 0;
    Setup playNowJoin_, playNowHost_;
    std::vector<LobbyGame> playNowGames_;
    std::set<std::string> attemptedGames_, ownIds_;
    enum class Relist { service, port, address };
    Relist relist_ = Relist::service;
    LobbyRelayRequest relayRequest_;   // the ticket is a secret: cleared with the meeting, never logged
    bool relayPending_ = false, relayPublished_ = false, relayUnavailable_ = false;
    std::uint32_t relayAt_ = 0;
    std::uint32_t began_ = 0, listAt_ = 0, listProto_ = 0, meetingsFailed_ = 0, portAskedAt_ = 0;
    int hostedPort_ = 0;
    std::string code_, status_, error_, notice_, listError_, picked_;
    std::vector<std::string> notes_;
    std::uint32_t notesRevision_ = 0;
    std::string serviceWarning_;   // the transient list-service loss; cleared by the next renewal
    std::optional<Endpoint> publicEndpoint_;
    std::set<std::string> tried_;
    std::vector<LobbyGuest> queue_;   // guests that came while another meeting ran
    std::vector<LobbyGame> games_;
};
}

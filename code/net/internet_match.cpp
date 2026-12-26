#include "internet_match.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>

namespace mc2::net {
namespace {
const char* const homeHint = "Try the home network button when both PCs are in the same house.";
std::string codeText(const std::string& code) {
    return code.size() == 6 ? code.substr(0, 3) + "-" + code.substr(3) : code;
}
}

namespace {
class ClientService final : public InternetService {
public:
    void list(std::uint32_t proto) override { client_.list(proto); }
    void host(const LobbyHostRequest& request) override { client_.host(request); }
    void join(const LobbyJoinRequest& request) override { client_.join(request); }
    void closeHosted() override { client_.closeHosted(); }
    void cancel() override { client_.cancel(); }
    std::vector<LobbyEvent> poll() override { return client_.poll(); }
    bool busy() const override { return client_.busy(); }
private:
    LobbyClient client_;
};
}
std::unique_ptr<InternetService> makeLobbyService() { return std::make_unique<ClientService>(); }

GameState gameState(const LobbyGame& game, std::string_view build, std::string_view mods) {
    if (game.build != build) return GameState::OtherVersion;
    if (game.mods != mods) return GameState::OtherMods;
    return GameState::Same;
}
const char* gameStateText(GameState state) {
    switch (state) {
    case GameState::Same: return "same version";
    case GameState::OtherVersion: return "other version";
    case GameState::OtherMods: return "other mods";
    }
    return "";
}
std::string internetErrorText(const std::string& code, const std::string& fallback) {
    if (code == "full") return "That game already has a second player.";
    if (code == "not_found") return "That game is not open any more.";
    if (code == "old_version") return "The other player has another version of the game, so the two games cannot play together.";
    if (code == "closed") return "The game list is closed for now. Use the home network button or type the address.";
    if (code == "too_many") return "Too many tries. Wait a minute and try again.";
    if (code == "ipv4_only") return "This needs an IPv4 internet connection, and yours has only IPv6. Type the address instead.";
    if (code == "bad_code") return "That is not a game code. A code has 6 letters and digits, like K7Q-F2M.";
    if (code == "no_service" || code == "network" || code == "timeout" || code == "server")
        return "The game list does not answer. Check your internet connection, or type the address instead.";
    return fallback.empty() ? "Something went wrong with the game list." : fallback;
}
bool meetingNumber(std::string_view guest, std::uint64_t& number) {
    if (guest.size() != 16) return false;
    std::uint64_t value = 0;
    const auto result = std::from_chars(guest.data(), guest.data() + guest.size(), value, 16);
    if (result.ec != std::errc{} || result.ptr != guest.data() + guest.size()) return false;
    number = value;
    return true;
}
std::string internetPlayerName(std::string_view name) {
    auto clean = lobbyCleanText(name, 24);
    return clean.empty() ? std::string("Player") : clean;
}

void InternetMatch::begin(Setup setup, bool host, std::uint32_t nowMs) {
    cancel();
    setup_ = std::move(setup);
    setup_.name = internetPlayerName(setup_.name);
    host_ = host;
    registered_ = closed_ = natOn_ = serviceClosed_ = false;
    code_.clear(); error_.clear(); notice_.clear();
    tried_.clear(); queue_.clear();
    meetingsFailed_ = 0;
    began_ = nowMs;
    phase_ = Phase::Opening;
    status_ = "Opening the connection ...";
}
void InternetMatch::startHost(Setup setup, std::uint32_t nowMs) { begin(std::move(setup), true, nowMs); }
void InternetMatch::startGuest(Setup setup, std::uint32_t nowMs) { begin(std::move(setup), false, nowMs); }

// Stops everything this match started. The close request of a host (also one still being registered) is the one thing sent
// afterwards; cancel() of the client would drop it.
// Once the meeting is reached the lobby's session owns the socket, its mapping and the end of both: nothing is done through nat_ then.
void InternetMatch::release() {
    if (host_ && (registered_ || phase_ == Phase::Registering)) { if (!closed_) service_.closeHosted(); }
    else service_.cancel();
    closed_ = true;
    if (natOn_ && phase_ != Phase::Connected) nat_.natCancel();
    natOn_ = false;
    queue_.clear();
}
void InternetMatch::abandon() {
    if (phase_ == Phase::Idle) return;
    natOn_ = false;   // a destructor at process end: the session behind nat_ may be gone already
    release();
    phase_ = Phase::Idle;
    status_.clear();
}
void InternetMatch::cancel() {
    if (phase_ == Phase::Idle) return;
    release();
    phase_ = Phase::Idle;
    status_.clear();
}
void InternetMatch::fail(std::string text) {
    release();
    error_ = std::move(text);
    status_.clear();
    phase_ = Phase::Failed;
}
void InternetMatch::setListing(bool on, std::uint32_t proto, std::uint32_t nowMs) {
    if (on && !listWanted_) { listNow_ = true; listAt_ = nowMs; }
    if (!on) { listed_ = false; games_.clear(); listError_.clear(); }
    listWanted_ = on;
    listProto_ = proto;
}
void InternetMatch::refreshList() { listNow_ = true; }

std::vector<std::string> InternetMatch::localList() {
    auto local = nat_.localAddresses();
    if (local.size() > 4) local.resize(4);
    return local;
}
void InternetMatch::startMeeting(const std::string& guest, const std::string& address, const std::vector<std::string>& local) {
    std::uint64_t number = 0;
    if (!meetingNumber(guest, number)) { fail("The game list sent something this game does not understand."); return; }
    std::vector<std::string> partner(local.begin(), local.end());   // local ones first
    if (partner.size() > 7) partner.resize(7);
    partner.push_back(address);
    tried_.insert(guest);
    phase_ = Phase::Meeting;
    status_ = "Finding the other player ...";
    nat_.meet(number, std::move(partner));
}

void InternetMatch::onEvent(const LobbyEvent& event, std::uint32_t) {
    using Kind = LobbyEvent::Kind;
    switch (event.kind) {
    case Kind::Games:
        games_ = event.games;
        listed_ = true;
        listError_.clear();
        break;
    case Kind::Hosted:
        // Also the second time: the service forgot the game and gave a new code.
        if (phase_ == Phase::Registering || phase_ == Phase::Waiting || phase_ == Phase::Meeting) {
            code_ = codeText(event.hosted.code);
            registered_ = true;
            if (phase_ == Phase::Registering) { phase_ = Phase::Waiting; status_ = "Waiting for the other player ..."; }
            else notice_ = "The game list started your game again. The new code is shown.";
        }
        break;
    case Kind::Guests:
        if (!host_) break;
        for (const auto& guest : event.guests)
            if (!tried_.count(guest.guest) &&
                std::none_of(queue_.begin(), queue_.end(), [&](const LobbyGuest& q) { return q.guest == guest.guest; }))
                queue_.push_back(guest);
        break;
    case Kind::Joined:
        if (phase_ == Phase::Joining) startMeeting(event.joined.guest, event.joined.address, event.joined.local);
        break;
    case Kind::Closed:
        // The service ended the wait of the host (the list is switched off): the code is dead, say so.
        if (host_ && phase_ == Phase::Waiting) fail(internetErrorText("closed", {}));
        else if (host_ && phase_ == Phase::Meeting) { notice_ = internetErrorText("closed", {}); serviceClosed_ = true; }
        break;
    case Kind::Error: {
        const std::string text = internetErrorText(event.errorCode, event.errorText);
        // The client retries too_many and bad_response of a wait by itself; a failed registration ends with a Closed from the client.
        const bool transient = event.errorCode == "network" || event.errorCode == "timeout" || event.errorCode == "server" ||
                               event.errorCode == "no_service" || event.errorCode == "too_many" || event.errorCode == "bad_response";
        if (phase_ == Phase::Idle) {
            if (listWanted_) listError_ = text;
        } else if (event.errorCode == "no_service" || (phase_ == Phase::Registering || phase_ == Phase::Joining)) {
            fail(text);
        } else if (phase_ == Phase::Waiting || phase_ == Phase::Meeting) {
            if (transient) notice_ = text;   // the game list is lost: the meeting itself needs only the other side
            else fail(text);
        }
        break;
    }
    }
}

void InternetMatch::step(std::uint32_t nowMs) {
    if (phase_ == Phase::Idle) {
        // A list answer may arrive while no match is on.
        for (const auto& event : service_.poll()) if (listWanted_ && (event.kind == LobbyEvent::Kind::Games || event.kind == LobbyEvent::Kind::Error)) onEvent(event, nowMs);
        if (listWanted_ && (listNow_ || nowMs - listAt_ >= listEveryMs)) {
            listNow_ = false; listAt_ = nowMs;
            service_.list(listProto_);
        }
        return;
    }
    if (phase_ == Phase::Failed || phase_ == Phase::Connected) return;
    for (const auto& event : service_.poll()) {
        onEvent(event, nowMs);
        if (phase_ == Phase::Failed || phase_ == Phase::Idle) return;
    }
    switch (phase_) {
    case Phase::Opening:
        if (nat_.ready()) {
            nat_.natStart();
            natOn_ = true;
            began_ = nowMs;
            phase_ = Phase::Finding;
            status_ = "Finding your internet address ...";
        }
        break;
    case Phase::Finding: {
        const auto report = nat_.natReport();
        const bool routerSettled = report.router != PortBackend::State::Pending;
        if (!((report.stunDone && routerSettled) || nowMs - began_ >= publicPortWaitMs)) break;
        int port = report.routerPort;
        if (!port && !report.publicEndpoint.empty()) {
            const auto colon = report.publicEndpoint.rfind(':');
            if (colon != std::string::npos) port = std::atoi(report.publicEndpoint.c_str() + colon + 1);
        }
        if (port <= 0 || port > 65535) {
            fail("Your internet address could not be found. Check your internet connection. Typed addresses and the home network button still work.");
            break;
        }
        if (host_) {
            LobbyHostRequest request;
            request.proto = setup_.proto;
            request.build = setup_.build;
            request.mods = setup_.mods;
            request.name = setup_.name;
            request.mission = setup_.mission;
            request.title = setup_.title;
            request.isPrivate = setup_.isPrivate;
            request.port = port;
            request.local = localList();
            phase_ = Phase::Registering;
            status_ = "Opening your game in the list ...";
            service_.host(request);
        } else {
            LobbyJoinRequest request;
            request.proto = setup_.proto;
            request.build = setup_.build;
            request.id = setup_.id;
            request.code = setup_.code;
            request.port = port;
            request.local = localList();
            phase_ = Phase::Joining;
            status_ = "Asking the list for the game ...";
            service_.join(request);
        }
        break;
    }
    case Phase::Waiting:
        if (!queue_.empty()) {
            const auto guest = queue_.front();
            queue_.erase(queue_.begin());
            startMeeting(guest.guest, guest.address, guest.local);
            notice_.clear();
        }
        break;
    case Phase::Meeting: {
        const auto report = nat_.meetingReport();
        if (report.state == Meeting::State::Reached) {
            phase_ = Phase::Connected;
            status_ = "Connecting ...";
            // The game is taken by this guest: the list has no more use for it. natCancel waits for the end of the lobby.
            if (host_ && registered_ && !closed_) { service_.closeHosted(); closed_ = true; }
        } else if (report.state == Meeting::State::Failed || report.state == Meeting::State::Cancelled) {
            ++meetingsFailed_;
            const std::string reason = (report.reason.empty() ? std::string("The other player could not be reached.") : report.reason) + " " + homeHint;
            if (host_ && serviceClosed_) {   // the code died during the meeting: waiting again would show a code nobody can use
                fail(internetErrorText("closed", {}));
            } else if (host_) {
                notice_ = reason;
                phase_ = Phase::Waiting;
                status_ = "Waiting for the other player ...";
            } else {
                fail(reason);
            }
        }
        break;
    }
    default: break;
    }
}
}

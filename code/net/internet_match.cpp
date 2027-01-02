#include "internet_match.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <format>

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
    // The relay calls have a client of their own: the host's client may sit in a 25 s wait request that must not be aborted for them.
    explicit ClientService(std::string address) : client_(address), relay_(std::move(address)) {}
    void list(std::uint32_t proto) override { client_.list(proto); }
    void host(const LobbyHostRequest& request) override { client_.host(request); }
    void join(const LobbyJoinRequest& request) override { client_.join(request); }
    void closeHosted() override { relay_.cancel(); client_.closeHosted(); }
    void cancel() override { relay_.cancel(); client_.cancel(); }
    void relay(const LobbyRelayRequest& request) override { relay_.relay(request); }
    void cancelRelay() override { relay_.cancel(); }
    std::vector<LobbyEvent> poll() override {
        auto events = client_.poll();
        for (auto& event : relay_.poll())
            if (event.kind == LobbyEvent::Kind::Relay) events.push_back(std::move(event));
        return events;
    }
    bool busy() const override { return client_.busy() || relay_.busy(); }
private:
    LobbyClient client_, relay_;
};
}
std::unique_ptr<InternetService> makeLobbyService(std::string address) { return std::make_unique<ClientService>(std::move(address)); }

GameState gameState(const LobbyGame& game, std::string_view build, std::string_view mods) {
    if (game.build != build) return GameState::OtherVersion;
    if (game.mods != mods) return GameState::OtherMods;
    return GameState::Same;
}
const char* gameStateText(GameState state) {
    switch (state) {
    case GameState::Same: return "same rules";
    case GameState::OtherVersion: return "other rules";
    case GameState::OtherMods: return "other mods";
    }
    return "";
}
std::string internetErrorText(const std::string& code, const std::string& fallback) {
    if (code == "full") return "That game already has a second player.";
    if (code == "not_found") return "That game is not open any more.";
    if (code == "old_version") return "The other player's game cannot play with yours. Install the newest version on both PCs.";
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
const LobbyGame* playNowPick(const std::vector<LobbyGame>& games, std::string_view build, std::string_view mods,
                             const std::set<std::string>& ownIds, const std::set<std::string>& triedIds) {
    const LobbyGame* best = nullptr;
    for (const auto& game : games) {
        if (game.isPrivate || ownIds.contains(game.id) || triedIds.contains(game.id)) continue;
        if (gameState(game, build, mods) != GameState::Same) continue;
        if (!best || game.age > best->age) best = &game;
    }
    return best;
}

std::string stunLogLine(const Session::NatReport& report, std::uint32_t waitedMs) {
    const char* router = report.router == PortBackend::State::Open ? "open" : report.router == PortBackend::State::Direct ? "direct"
                       : report.router == PortBackend::State::Pending ? "pending" : "none";
    // The label follows the answers received, not the probe's own text: the wait here ends before the probe has written its reason.
    const char* reason = report.stunAnswers == 0 ? "no_reply" : report.stunAnswers == 1 ? "one_reply" : report.reason.empty() ? "none" : "other";
    return "lobby: stun waited " + std::to_string(waitedMs) + " ms, answers " + std::to_string(report.stunAnswers) + ", mapping changed " +
           (report.stunAnswers < 2 ? "unknown" : report.symmetric ? "yes" : "no") + ", router port " + router + ", reason " + reason +
           ", lookup " + (report.lookingUp ? "yes" : "no");
}

std::string relayLogLine(bool offered, bool unavailable, const Session::MeetingReport& report) {
    // A ticket without any result yet is unknown, not refused.
    const char* available = !offered || unavailable ? "no" : report.relayCredentials || report.relayOffer ? "yes" : "unknown";
    const char* way = report.relaySelected ? "relay" : report.state == Meeting::State::Reached ? "direct" : "none";
    return std::string("lobby: relay offered ") + (offered ? "yes" : "no") + ", available " + available + ", credentials " +
           (report.relayCredentials ? "yes" : "no") + ", offer " + (report.relayOffer ? "yes" : "no") + ", way " + way;
}

std::string relayRefusalLine(std::string_view reason, std::uint32_t afterMs) {
    // Only the fixed labels pass: free text could carry a name, a token or an address.
    constexpr std::string_view known[] = {"sign_in_refused", "sign_in_expired", "connection_refused"};
    const auto label = std::ranges::find(known, reason) != std::end(known) ? reason : std::string_view("other");
    return "lobby: relay ended after " + std::to_string(afterMs) + " ms, reason " + std::string(label);
}

namespace {
// Only the codes the list client and this class know pass: free text could carry a name, a ticket or an address.
std::string_view errorLabel(std::string_view code) {
    constexpr std::string_view known[] = {"full", "not_found", "old_version", "closed", "too_many", "ipv4_only", "bad_code", "no_service", "network", "timeout", "server", "bad_response"};
    return std::ranges::find(known, code) != std::end(known) ? code : std::string_view("other");
}
}

void InternetMatch::note(std::string line) {
    std::fprintf(stderr, "%s\n", line.c_str());
    if (notes_.size() >= maxNotes) notes_.erase(notes_.begin());
    notes_.push_back(std::move(line));
    ++notesRevision_;
}
void InternetMatch::resetNotes() { notes_.clear(); ++notesRevision_; }

void InternetMatch::begin(Setup setup, bool host, std::uint32_t nowMs) {
    stopCurrent();
    setup_ = std::move(setup);
    setup_.name = internetPlayerName(setup_.name);
    host_ = host;
    registered_ = closed_ = natOn_ = serviceClosed_ = false;
    relist_ = Relist::service;
    publicEndpoint_.reset();
    code_.clear(); error_.clear(); notice_.clear(); serviceWarning_.clear();
    tried_.clear(); queue_.clear();
    meetingsFailed_ = 0;
    began_ = nowMs;
    phase_ = Phase::Opening;
    status_ = "Opening the connection ...";
}
void InternetMatch::startHost(Setup setup, std::uint32_t nowMs) { playNow_ = false; resetNotes(); begin(std::move(setup), true, nowMs); }
void InternetMatch::startGuest(Setup setup, std::uint32_t nowMs) { playNow_ = false; resetNotes(); begin(std::move(setup), false, nowMs); }
void InternetMatch::startPlayNow(Setup joinSetup, Setup hostSetup, std::uint32_t nowMs) {
    cancel();
    resetNotes();
    host_ = registered_ = closed_ = serviceClosed_ = natOn_ = false;
    clearList();
    listError_.clear();
    code_.clear(); error_.clear(); notice_.clear();
    playNowJoin_ = std::move(joinSetup);
    playNowJoin_.name = internetPlayerName(playNowJoin_.name);
    playNowHost_ = std::move(hostSetup);
    playNowHost_.name = internetPlayerName(playNowHost_.name);
    playNowHost_.isPrivate = false;
    playNow_ = true;
    playNowAttempts_ = 0;
    attemptedGames_.clear();
    playNowGames_.clear();
    listed_ = false;
    listWanted_ = true;
    listProto_ = playNowJoin_.proto;
    listNow_ = true;
    listAt_ = nowMs;
    phase_ = Phase::Listing;
    status_ = "Looking for open games ...";
}
void InternetMatch::playNowChoose(std::uint32_t nowMs) {
    if (!playNow_) return;
    playNowGames_ = games_;
    if (const auto* next = playNowPick(playNowGames_, playNowJoin_.build, playNowJoin_.mods, ownIds_, attemptedGames_)) {
        Setup setup = playNowJoin_;
        setup.id = next->id;
        ++playNowAttempts_;
        attemptedGames_.insert(next->id);
        stopCurrent();
        nat_.openLobby(false, "mc2_01", playNowJoin_.name);
        begin(std::move(setup), false, nowMs);
        return;
    }
    playNow_ = false;
    Setup host = playNowHost_;
    stopCurrent();
    nat_.openLobby(true, host.mission, host.name);
    begin(std::move(host), true, nowMs);
    notice_ = std::string(playNowNoGameNotice);
}
void InternetMatch::playNowJoinFailed(std::uint32_t nowMs) {
    if (!playNow_) return;
    if (playNowAttempts_ < 2) {
        if (const auto* next = playNowPick(playNowGames_, playNowJoin_.build, playNowJoin_.mods, ownIds_, attemptedGames_)) {
            Setup setup = playNowJoin_;
            setup.id = next->id;
            ++playNowAttempts_;
            attemptedGames_.insert(next->id);
            stopCurrent();
            nat_.openLobby(false, "mc2_01", playNowJoin_.name);
            begin(std::move(setup), false, nowMs);
            return;
        }
    }
    playNow_ = false;
    Setup host = playNowHost_;
    stopCurrent();
    nat_.openLobby(true, host.mission, host.name);
    begin(std::move(host), true, nowMs);
    notice_ = std::string(playNowNoGameNotice);
}

void InternetMatch::endRelay() {
    service_.cancelRelay();
    relayRequest_ = {};
    relayPending_ = relayPublished_ = relayUnavailable_ = false;
}
void InternetMatch::release() {
    endRelay();
    // A relist between close and Hosted has registered_ off while the service already holds a request: the phase says so.
    if (host_ && (registered_ || phase_ == Phase::Registering || phase_ == Phase::Waiting || phase_ == Phase::Meeting)) { if (!closed_) service_.closeHosted(); }
    else service_.cancel();
    closed_ = true;
    code_.clear();
    if (natOn_ && phase_ != Phase::Connected) nat_.natCancel();
    natOn_ = false;
    queue_.clear();
}
void InternetMatch::abandon() {
    natOn_ = false;   // a destructor at process end: the session behind nat_ may be gone already
    cancel();
}
void InternetMatch::stopCurrent() {
    setListing(false, 0, 0);
    if (phase_ == Phase::Idle) return;
    release();
    phase_ = Phase::Idle;
    status_.clear();
}
void InternetMatch::cancel() {
    stopCurrent();
    playNow_ = false;
    playNowAttempts_ = 0;
    playNowJoin_ = {};
    playNowHost_ = {};
    playNowGames_.clear();
    attemptedGames_.clear();
}
void InternetMatch::fail(std::string text, std::string_view label) {
    note("lobby: ended, " + std::string(label));
    release();
    error_ = std::move(text);
    status_.clear();
    phase_ = Phase::Failed;
}
void InternetMatch::setListing(bool on, std::uint32_t proto, std::uint32_t nowMs) {
    if (on && !listWanted_) { listNow_ = true; listAt_ = nowMs; }
    if (!on && listWanted_) { service_.cancel(); clearList(); listError_.clear(); }
    listWanted_ = on;
    listProto_ = proto;
}
void InternetMatch::refreshList() { listNow_ = true; }

void InternetMatch::clearList() {
    listed_ = false;
    picked_.clear();
    games_.clear();
}
const LobbyGame* InternetMatch::picked() const {
    const auto game = std::ranges::find(games_, picked_, &LobbyGame::id);
    return game == games_.end() ? nullptr : &*game;
}
void InternetMatch::startMeeting(const std::string& guest, const std::string& address, const std::vector<std::string>& local, const std::string& gameId,
                                 const std::string& ticket, std::uint32_t nowMs) {
    std::uint64_t number = 0;
    if (!meetingNumber(guest, number)) { fail("The game list sent something this game does not understand.", "bad_meeting"); return; }
    std::vector<std::string> partner;
    const auto peer = parseEndpoint(address);
    const auto report = nat_.natReport();
    if (peer && publicEndpoint_ && peer->ip == publicEndpoint_->ip) {
        // An address of this PC (a VirtualBox or Docker adapter many PCs share) would reach this PC itself, never the partner.
        for (const auto& text : local) {
            const auto home = parseEndpoint(text);
            const bool own = home && std::ranges::any_of(report.home, [&](const std::string& mine) {
                const auto ours = parseEndpoint(mine);
                return ours && ours->ip == home->ip;
            });
            if (!own) partner.push_back(text);
        }
    }
    if (partner.size() > 7) partner.resize(7);
    partner.push_back(address);
    // For a player's report: which way was tried, never an address.
    note(std::format("lobby: meeting, same public address {}, {} home addresses received, {} addresses tried, router port {}",
        !publicEndpoint_ ? "unknown" : peer && peer->ip == publicEndpoint_->ip ? "yes" : "no", local.size(), partner.size(),
        !report.routerPort ? "none" : publicEndpoint_ && publicEndpoint_->port == report.routerPort ? "the same as seen outside" : "another than seen outside"));
    tried_.insert(guest);
    phase_ = Phase::Meeting;
    status_ = "Finding the other player ...";
    endRelay();
    // Both players sent relay:1 and the service offers the relay: the service gave a ticket. Otherwise the direct way exactly as before.
    if (!gameId.empty() && !ticket.empty()) {
        relayRequest_ = {gameId, guest, ticket, {}};
        relayAt_ = nowMs - relayEveryMs;
        nat_.meetWithRelay(number, std::move(partner));
    } else {
        nat_.meet(number, std::move(partner));
    }
}

// While the direct way is silent (the session says so after 3 s) the service is asked for the relay, every 350 ms until it answers.
void InternetMatch::relayStep(const Session::MeetingReport& report, std::uint32_t nowMs) {
    status_ = "Finding the other player ...";
    if (relayRequest_.ticket.empty() || relayUnavailable_) return;
    if (report.relaySelected) { status_ = "Connecting through a relay ..."; return; }
    // The host's relayed address is published even after the 10 s end of the asking, while its relay is being completed.
    const bool publish = host_ && report.relayCredentials && !report.relayAddress.empty() && !relayPublished_;
    if (!report.relayWanted && !publish) return;
    status_ = "Trying another way to connect ...";
    if (relayPending_ || nowMs - relayAt_ < relayEveryMs) return;
    auto request = relayRequest_;
    if (host_) {
        if (report.relayCredentials) {
            if (!publish) return;
            request.offer = report.relayAddress;
        }
    } else if (report.relayOffer) {
        return;
    }
    relayPending_ = true;
    relayAt_ = nowMs;
    service_.relay(request);
}

int InternetMatch::chosenPort(const Session::NatReport& report) const {
    const auto endpoint = parseEndpoint(report.publicEndpoint);
    // The port a server on the internet saw goes with the address the list service sees. The router's own port can belong to another way
    // out (a VPN on this PC, a router behind a router), so it counts only when no answer came or the router picks a port per destination.
    const bool routerOnly = report.router == PortBackend::State::Open && report.routerPort && report.symmetric;
    return endpoint && !routerOnly ? endpoint->port : report.routerPort;
}
LobbyHostRequest InternetMatch::hostRequest(int port) const {
    LobbyHostRequest request;
    request.proto = setup_.proto;
    request.build = setup_.build;
    request.mods = setup_.mods;
    request.name = setup_.name;
    request.mission = setup_.mission;
    request.title = setup_.title;
    request.isPrivate = setup_.isPrivate;
    request.port = port;
    const auto report = nat_.natReport();
    request.local = report.home;
    request.udp = report.publicEndpoint;
    return request;
}

void InternetMatch::onEvent(const LobbyEvent& event, std::uint32_t nowMs) {
    using Kind = LobbyEvent::Kind;
    switch (event.kind) {
    case Kind::Relay:
        // Never a fatal event: a refusal only means the direct way is all there is, and it ends the meeting with its own sentence.
        if (phase_ != Phase::Meeting || relayRequest_.ticket.empty() || event.relay.guest != relayRequest_.guest) break;
        relayPending_ = false;
        if (event.relay.unavailable) { relayUnavailable_ = true; status_ = "Finding the other player ..."; break; }
        if (event.relay.published) relayPublished_ = true;
        if (host_ && !event.relay.username.empty()) nat_.configureRelay({event.relay.username, event.relay.credential}, {});
        if (!host_ && !event.relay.offer.empty()) nat_.configureRelay({}, event.relay.offer);
        break;
    case Kind::Games:
        games_ = event.games;
        if (!picked()) picked_.clear();
        listed_ = true;
        listError_.clear();
        if (phase_ != Phase::Idle) note("lobby: list answered, " + std::to_string(event.games.size()) + " games");
        if (playNow_ && phase_ == Phase::Listing) playNowChoose(nowMs);
        break;
    case Kind::ListError:
        if (phase_ != Phase::Idle) note("lobby: list error, " + std::string(errorLabel(event.errorCode)));
        if (listWanted_) { clearList(); listError_ = internetErrorText(event.errorCode, event.errorText); }
        // PLAY NOW hosts only after a list that answered: a failed one says nothing about open games.
        if (playNow_ && phase_ == Phase::Listing) { playNow_ = false; fail(internetErrorText(event.errorCode, event.errorText), errorLabel(event.errorCode)); }
        break;
    case Kind::Reopening:
        code_.clear();
        if (phase_ == Phase::Waiting) status_ = "Opening your game in the list ...";
        break;
    case Kind::Hosted:
        // Also the second time: the service forgot the game and gave a new code.
        if (phase_ == Phase::Registering || phase_ == Phase::Waiting || phase_ == Phase::Meeting) {
            serviceWarning_.clear();
            note("lobby: hosted, code received");
            code_ = codeText(event.hosted.code);
            ownIds_.insert(event.hosted.id);
            registered_ = true;
            if (phase_ != Phase::Registering) {
                if (relist_ == Relist::address) notice_ = "Your internet address changed. The new code is shown.";
                else if (relist_ == Relist::port) notice_ = "Your internet port changed. The new code is shown.";
                else notice_ = "The game list started your game again. The new code is shown.";
            }
            relist_ = Relist::service;
            if (phase_ != Phase::Meeting) { phase_ = Phase::Waiting; status_ = "Waiting for the other player ..."; }
        }
        break;
    case Kind::Guests:
        if (!host_) break;
        serviceWarning_.clear();
        for (const auto& guest : event.guests)
            if (!tried_.count(guest.guest) &&
                std::none_of(queue_.begin(), queue_.end(), [&](const LobbyGuest& q) { return q.guest == guest.guest; }))
                queue_.push_back(guest);
        break;
    case Kind::Joined:
        if (phase_ == Phase::Joining) note("lobby: joined, partner data received");
        if (phase_ == Phase::Joining) startMeeting(event.joined.guest, event.joined.address, event.joined.local, event.joined.gameId, event.joined.relayTicket, nowMs);
        break;
    case Kind::Closed:
        serviceWarning_.clear();
        code_.clear();
        // The service ended the wait of the host (the list is switched off): the code is dead, say so.
        if (host_ && phase_ == Phase::Waiting) fail(internetErrorText("closed", {}), "closed");
        else if (host_ && phase_ == Phase::Meeting) { notice_ = internetErrorText("closed", {}); serviceClosed_ = true; }
        break;
    case Kind::Error: {
        if (phase_ != Phase::Idle) note("lobby: service error, " + std::string(errorLabel(event.errorCode)));
        if (playNow_ && !host_ && phase_ == Phase::Joining) { playNowJoinFailed(nowMs); break; }
        const std::string text = internetErrorText(event.errorCode, event.errorText);
        // The client retries too_many and bad_response of a wait by itself; a failed registration ends with a Closed from the client.
        const bool transient = event.errorCode == "network" || event.errorCode == "timeout" || event.errorCode == "server" ||
                               event.errorCode == "no_service" || event.errorCode == "too_many" || event.errorCode == "bad_response";
        if (event.errorCode == "no_service" || phase_ == Phase::Registering || phase_ == Phase::Joining ||
            (phase_ == Phase::Waiting && code_.empty())) {
            fail(text, errorLabel(event.errorCode));
        } else if (phase_ == Phase::Waiting || phase_ == Phase::Meeting) {
            if (transient) serviceWarning_ = text;   // the game list is lost: the meeting itself needs only the other side; a renewal clears it
            else fail(text, errorLabel(event.errorCode));
        }
        break;
    }
    }
}

void InternetMatch::step(std::uint32_t nowMs) {
    if (phase_ == Phase::Listing) {
        for (const auto& event : service_.poll()) {
            if (event.kind == LobbyEvent::Kind::Games || event.kind == LobbyEvent::Kind::ListError) onEvent(event, nowMs);
            if (phase_ != Phase::Listing) return;
        }
        if (playNow_ && listWanted_ && (listNow_ || nowMs - listAt_ >= listEveryMs)) {
            listNow_ = false; listAt_ = nowMs;
            service_.list(listProto_);
        }
        return;
    }
    if (phase_ == Phase::Idle) {
        // A list answer may arrive while no match is on.
        for (const auto& event : service_.poll()) if (listWanted_ && (event.kind == LobbyEvent::Kind::Games || event.kind == LobbyEvent::Kind::ListError)) onEvent(event, nowMs);
        if (listWanted_ && (listNow_ || nowMs - listAt_ >= listEveryMs)) {
            listNow_ = false; listAt_ = nowMs;
            service_.list(listProto_);
        }
        return;
    }
    if (phase_ == Phase::Failed) return;
    if (phase_ == Phase::Connected) {
        if (host_ && nowMs - began_ >= Meeting::limitMs && !nat_.peerPresent()) {
            nat_.natCancel();
            fail("The other player did not finish connecting. Press HOST GAME to try again.", "not_finished");
        }
        return;
    }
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
        } else if (nat_.opening()) {
            began_ = nowMs;   // the files are still being read: the limit counts only the time nothing is being opened
        } else if (nowMs - began_ >= openWaitMs) {
            fail(openFailedText, "open_failed");
        }
        break;
    case Phase::Finding: {
        const auto report = nat_.natReport();
        const bool routerSettled = report.router != PortBackend::State::Pending;
        // With no port yet, the first probe may still be looking up names or waiting for its first answer: it ends by itself.
        const bool cutoff = nowMs - began_ >= publicPortWaitMs && !(report.lookingUp && chosenPort(report) <= 0);
        if (!((report.stunDone && routerSettled) || cutoff)) break;
        publicEndpoint_ = parseEndpoint(report.publicEndpoint);
        const int port = chosenPort(report);
        note(stunLogLine(report, nowMs - began_));
        if (port <= 0 || port > 65535) {
            fail("Your internet address could not be found. Check your internet connection. Typed addresses and the home network button still work.", "no_port");
            break;
        }
        if (host_) {
            hostedPort_ = port;
            portAskedAt_ = nowMs;
            const auto request = hostRequest(port);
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
            request.local = report.home;
            request.udp = report.publicEndpoint;
            phase_ = Phase::Joining;
            status_ = "Asking the list for the game ...";
            service_.join(request);
        }
        break;
    }
    case Phase::Waiting:
        if (host_ && registered_ && nowMs - portAskedAt_ >= portRefreshMs) {
            // A home router forgets an idle outside port: the NAT agent asks again (about every 25 s). The listed port stays while
            // the router's grant or the fresh answer still shows it; only a port neither shows any more is listed anew.
            const auto report = nat_.natReport();
            const auto seen = parseEndpoint(report.publicEndpoint);
            const int port = chosenPort(report);
            const bool routerHolds = (report.router == PortBackend::State::Open || report.router == PortBackend::State::Direct) && hostedPort_ == report.routerPort;
            // A router can keep its port across a WAN address change. Guests still need the new IP,
            // and local peers must be compared with the same address we advertise.
            const bool moved = seen && publicEndpoint_ && seen->ip != publicEndpoint_->ip;
            const bool alive = routerHolds || (seen && hostedPort_ == seen->port);
            if (report.stunDone && seen && port > 0 && port <= 65535 && (moved || !alive)) {
                publicEndpoint_ = seen;
                portAskedAt_ = nowMs;
                hostedPort_ = port;
                service_.closeHosted();
                registered_ = false;
                code_.clear();
                relist_ = moved ? Relist::address : Relist::port;
                status_ = "Opening your game in the list ...";
                service_.host(hostRequest(port));
            }
        }
        if (!queue_.empty()) {
            const auto guest = queue_.front();
            queue_.erase(queue_.begin());
            startMeeting(guest.guest, guest.address, guest.local, guest.gameId, guest.relayTicket, nowMs);
            notice_.clear();
        }
        break;
    case Phase::Meeting: {
        const auto report = nat_.meetingReport();
        if (report.state == Meeting::State::Probing) relayStep(report, nowMs);
        // Read before endRelay() clears them: the log says what the relay did at both ends of a meeting.
        const bool terminal = report.state == Meeting::State::Reached || report.state == Meeting::State::Failed || report.state == Meeting::State::Cancelled;
        if (terminal) {
            note(relayLogLine(!relayRequest_.ticket.empty(), relayUnavailable_, report));
            if (!report.turnFailure.empty()) note(relayRefusalLine(report.turnFailure, report.turnFailureMs));
        }
        if (report.state == Meeting::State::Reached) {
            endRelay();
            began_ = nowMs;
            phase_ = Phase::Connected;
            playNow_ = false;
            code_.clear();
            status_ = report.relaySelected ? "Connecting through a relay ..." : "Connecting ...";
            // The game is taken by this guest: the list has no more use for it. natCancel waits for the end of the lobby.
            if (host_ && !closed_) { service_.closeHosted(); closed_ = true; }
        } else if (report.state == Meeting::State::Failed || report.state == Meeting::State::Cancelled) {
            ++meetingsFailed_;
            endRelay();
            note(std::format("lobby: meeting failed, {} packets came from an address that was not given", report.strangers));
            if (playNow_ && !host_) { playNowJoinFailed(nowMs); break; }
            const std::string reason = (report.reason.empty() ? std::string("The other player could not be reached.") : report.reason) + " " + homeHint;
            if (host_ && serviceClosed_) {   // the code died during the meeting: waiting again would show a code nobody can use
                fail(internetErrorText("closed", {}), "closed");
            } else if (host_) {
                notice_ = reason;
                phase_ = Phase::Waiting;
                status_ = "Waiting for the other player ...";
            } else {
                fail(reason, "unreachable");
            }
        }
        break;
    }
    default: break;
    }
}
}

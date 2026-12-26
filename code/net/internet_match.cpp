#include "internet_match.h"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>

namespace mc2::net {
namespace {
std::string trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1));
}
int parsePort(std::string_view text) {
    const auto endpoint = parseEndpoint(text);
    return endpoint ? static_cast<int>(endpoint->port) : 0;
}
std::string eventText(const LobbyEvent& event) {
    if (!event.errorText.empty()) return event.errorText;
    if (!event.errorCode.empty()) return "The list service reported an error (" + event.errorCode + ").";
    return "The list service did not answer.";
}
bool localPortName(std::string_view text) { return !text.empty() && text.find(':') == text.npos; }
}

std::string internetPlayerName(std::string_view configured) {
    const auto name = lobbyCleanText(configured, internetNameChars);
    return name.empty() ? std::string("Player") : name;
}

std::optional<std::uint64_t> internetMeetingNumber(std::string_view guest) {
    if (guest.size() != 16) return std::nullopt;
    std::uint64_t number = 0;
    for (const char c : guest) {
        unsigned digit = 0;
        if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A' + 10);
        else return std::nullopt;
        number = (number << 4) | digit;
    }
    return number;
}

std::string internetMeetingNumberText(std::uint64_t number) {
    constexpr char hex[] = "0123456789abcdef";
    std::string text(16, '0');
    for (int i = 15; i >= 0; --i) {
        text[static_cast<std::size_t>(i)] = hex[number & 15u];
        number >>= 4;
    }
    return text;
}

std::vector<std::string> internetMeetingAddresses(const std::string& publicAddress, const std::vector<std::string>& local) {
    std::vector<std::string> out;
    const auto add = [&](const std::string& text) {
        if (!parseEndpoint(text)) return;
        if (std::find(out.begin(), out.end(), text) != out.end()) return;
        out.push_back(text);
    };
    for (const auto& address : local) add(address);
    add(publicAddress);
    return out;
}

std::vector<std::string> internetStunServersFromEnv(std::string_view value) {
    std::vector<std::string> servers;
    std::size_t begin = 0;
    while (begin <= value.size()) {
        const auto comma = value.find(',', begin);
        const auto part = trim(value.substr(begin, comma == std::string_view::npos ? value.size() - begin : comma - begin));
        if (!part.empty()) servers.push_back(part);
        if (comma == std::string_view::npos) break;
        begin = comma + 1;
    }
    if (servers.size() == 1) servers.push_back(servers[0]);
    if (servers.size() > 2) servers.resize(2);
    return servers;
}

std::vector<std::string> internetStunServers() {
    for (const char* name : {"MC2_MP_STUN", "MC2_MP_STUN_SERVERS", "MC2_STUN"})
        if (const char* env = std::getenv(name); env && *env) return internetStunServersFromEnv(env);
    return {};
}

bool internetLoopbackService(std::string_view serviceAddress) {
    if (serviceAddress.starts_with("https://")) serviceAddress.remove_prefix(8);
    else if (serviceAddress.starts_with("http://")) serviceAddress.remove_prefix(7);
    else return false;
    const auto slash = serviceAddress.find('/');
    if (slash != std::string_view::npos) serviceAddress = serviceAddress.substr(0, slash);
    const auto colon = serviceAddress.find(':');
    const auto host = serviceAddress.substr(0, colon);
    return host == "127.0.0.1" || host.starts_with("127.") || host == "localhost";
}

std::string internetBindEndpoint(bool host, std::string_view serviceAddress) {
    const bool loopback = internetLoopbackService(serviceAddress);
    if (host) return loopback ? "127.0.0.1:23460" : "0.0.0.0:23460";
    return loopback ? "127.0.0.1:0" : "0.0.0.0:0";
}

std::string internetSessionErrorText(std::string_view error) {
    if (error.empty()) return "The internet game stopped.";
    if (error == "ENet host creation failed") return "This port is in use, perhaps by another copy of the game. Close it and try again.";
    if (error.starts_with("invalid MP endpoint")) return "The game could not open its network address.";
    if (error == "MP peer disconnected") return "The connection to the other player was lost.";
    if (error.starts_with("MP loading timeout")) return "The other player did not finish connecting within 10 minutes. Try again.";
    if (error == "protocol version mismatch" || error.starts_with("simulation code version mismatch"))
        return "The two players have different versions of the game.";
    return std::string(error);
}

InternetMatch::InternetMatch(InternetSession& session, InternetLobby& lobby) : session_(session), lobby_(lobby) {}

void InternetMatch::host(std::uint64_t nowMs, InternetMatchSetup setup, bool onlyWithCode) {
    hosting_ = true;
    onlyWithCode_ = onlyWithCode;
    setup_ = std::move(setup);
    start(nowMs, true);
}

void InternetMatch::joinCode(std::uint64_t nowMs, InternetMatchSetup setup, std::string_view code) {
    hosting_ = false;
    onlyWithCode_ = false;
    joinCode_ = true;
    joinTarget_ = lobbyNormalizeCode(code);
    setup_ = std::move(setup);
    start(nowMs, false);
}

void InternetMatch::joinId(std::uint64_t nowMs, InternetMatchSetup setup, std::string_view id) {
    hosting_ = false;
    onlyWithCode_ = false;
    joinCode_ = false;
    joinTarget_ = std::string(id);
    setup_ = std::move(setup);
    start(nowMs, false);
}

void InternetMatch::start(std::uint64_t nowMs, bool host) {
    state_ = State::NatWait;
    began_ = natBegan_ = nowMs;
    code_.clear();
    error_.clear();
    notice_.clear();
    status_ = "Finding your internet address ...";
    guests_.clear();
    hostRequested_ = joinRequested_ = false;
    if (!host && joinCode_ && joinTarget_.empty()) {
        fail("That is not a valid game code.");
        return;
    }
    if (!host && !joinCode_ && joinTarget_.empty()) {
        fail("The list service did not name the game to join.");
        return;
    }
    try {
        session_.openForMeeting(host, setup_.bindEndpoint, setup_.identity, std::move(setup_.files), setup_.cacheBase);
        session_.natStart(setup_.stunServers, setup_.routerPort);
    } catch (const std::exception& error) {
        fail(internetSessionErrorText(error.what()));
    }
}

bool InternetMatch::waiting() const {
    switch (state_) {
    case State::NatWait:
    case State::HostRegistering:
    case State::HostWaiting:
    case State::HostMeeting:
    case State::GuestJoining:
    case State::GuestMeeting:
        return true;
    default:
        return false;
    }
}

int InternetMatch::reportedPort() const {
    const auto report = session_.natReport();
    if (report.router == PortBackend::State::Open && report.routerPort != 0) return report.routerPort;
    if (const auto port = parsePort(report.publicEndpoint); port != 0) return port;
    if (const auto port = parsePort(session_.localEndpoint()); port != 0) return port;
    return parsePort(setup_.bindEndpoint);
}

std::vector<std::string> InternetMatch::localEndpoints() const {
    std::vector<std::string> out;
    int port = parsePort(setup_.bindEndpoint);
    if (port == 0) port = parsePort(session_.localEndpoint());
    if (port == 0) return out;
    for (const auto& ip : setup_.localIps) {
        if (!localPortName(ip)) continue;
        const auto endpoint = ip + ":" + std::to_string(port);
        if (std::find(out.begin(), out.end(), endpoint) == out.end()) out.push_back(endpoint);
    }
    return out;
}

void InternetMatch::startHostRequest(std::uint64_t nowMs) {
    const int port = reportedPort();
    if (port <= 0 || port > 65535) {
        fail("The game did not find a port to host on.");
        return;
    }
    LobbyHostRequest request;
    request.proto = setup_.proto;
    request.build = setup_.build;
    request.mods = setup_.mods;
    request.name = internetPlayerName(setup_.name);
    request.mission = lobbyCleanText(setup_.mission, 64);
    request.title = lobbyCleanText(setup_.title, 48);
    request.isPrivate = onlyWithCode_;
    request.port = port;
    request.local = localEndpoints();
    hostRequested_ = true;
    state_ = State::HostRegistering;
    status_ = "Registering your game ...";
    lobby_.host(request);
    (void)nowMs;
}

void InternetMatch::startJoinRequest(std::uint64_t nowMs) {
    const int port = reportedPort();
    if (port <= 0 || port > 65535) {
        fail("The game did not find a port to join from.");
        return;
    }
    LobbyJoinRequest request;
    request.proto = setup_.proto;
    request.build = setup_.build;
    request.port = port;
    request.local = localEndpoints();
    if (joinCode_) request.code = joinTarget_;
    else request.id = joinTarget_;
    joinRequested_ = true;
    state_ = State::GuestJoining;
    status_ = "Finding the other player ...";
    lobby_.join(request);
    (void)nowMs;
}

void InternetMatch::startGuestMeeting(const LobbyGuest& guest) {
    if (state_ == State::HostMeeting) {
        guests_.push_back(guest);
        return;
    }
    const auto number = internetMeetingNumber(guest.guest);
    if (!number) return;
    const auto addresses = internetMeetingAddresses(guest.address, guest.local);
    if (addresses.empty()) return;
    notice_.clear();
    state_ = State::HostMeeting;
    status_ = "Finding the other player ...";
    session_.meet(*number, addresses);
}

void InternetMatch::fail(std::string message) {
    error_ = std::move(message);
    status_.clear();
    state_ = State::Failed;
}

void InternetMatch::serviceError(const LobbyEvent& event) {
    fail(eventText(event));
}

void InternetMatch::processEvents() {
    if (!hostRequested_ && !joinRequested_) return;
    for (const auto& event : lobby_.poll()) {
        if (state_ == State::Closed || state_ == State::Failed) continue;
        switch (event.kind) {
        case LobbyEvent::Kind::Hosted:
            if (hosting_) {
                code_ = event.hosted.code;
                if (state_ == State::HostRegistering || state_ == State::HostWaiting) {
                    state_ = State::HostWaiting;
                    status_ = "Waiting for the other player to join ...";
                }
            }
            break;
        case LobbyEvent::Kind::Guests:
            if (hosting_ && (state_ == State::HostWaiting || state_ == State::HostMeeting)) {
                for (const auto& guest : event.guests) startGuestMeeting(guest);
            }
            break;
        case LobbyEvent::Kind::Joined:
            if (!hosting_ && state_ == State::GuestJoining) {
                const auto number = internetMeetingNumber(event.joined.guest);
                if (!number) {
                    fail("The list service did not say which guest joined.");
                    break;
                }
                const auto addresses = internetMeetingAddresses(event.joined.address, event.joined.local);
                if (addresses.empty()) {
                    fail("The list service did not give an address for the host.");
                    break;
                }
                state_ = State::GuestMeeting;
                status_ = "Finding the other player ...";
                session_.meet(*number, addresses);
            }
            break;
        case LobbyEvent::Kind::Closed:
            fail(hosting_ ? "The list service closed your game." : "The list service closed the request.");
            break;
        case LobbyEvent::Kind::Error:
            serviceError(event);
            break;
        case LobbyEvent::Kind::Games:
            break;
        }
    }
}

void InternetMatch::tick(std::uint64_t nowMs) {
    if (state_ == State::Idle || state_ == State::Closed || state_ == State::Failed || state_ == State::Reached) return;
    processEvents();
    if (state_ == State::Closed || state_ == State::Failed) return;
    const auto transportError = session_.error();
    if (!transportError.empty()) {
        fail(internetSessionErrorText(transportError));
        return;
    }
    if (state_ == State::NatWait) {
        const auto report = session_.natReport();
        const bool known = (report.router == PortBackend::State::Open && report.routerPort != 0) ||
            (report.stunDone && !report.publicEndpoint.empty());
        if (known || nowMs - natBegan_ >= internetNatWaitMs) {
            if (hosting_) startHostRequest(nowMs);
            else startJoinRequest(nowMs);
        }
        return;
    }
    if (state_ == State::HostMeeting || state_ == State::GuestMeeting) {
        const auto report = session_.meetingReport();
        if (report.state == Meeting::State::Reached) {
            state_ = State::Reached;
            status_.clear();
            notice_.clear();
            guests_.clear();
            return;
        }
        if (report.state == Meeting::State::Failed || report.state == Meeting::State::Cancelled) {
            std::string text = report.reason.empty() ? std::string("The other player did not answer.") : report.reason;
            text += " Try the home network button when both PCs are in the same house.";
            if (hosting_) {
                notice_ = text;
                state_ = State::HostWaiting;
                status_ = "Waiting for the other player to join ...";
                if (!guests_.empty()) {
                    auto guest = std::move(guests_.front());
                    guests_.pop_front();
                    startGuestMeeting(guest);
                }
            } else {
                fail(text);
                session_.natCancel();
            }
            return;
        }
        return;
    }
}

void InternetMatch::cancel() {
    if (state_ == State::Idle || state_ == State::Closed) return;
    try { session_.natCancel(); } catch (...) {}
    if (hosting_) lobby_.closeHosted();
    else lobby_.cancel();
    state_ = State::Closed;
    status_.clear();
    notice_.clear();
    code_.clear();
    error_.clear();
    guests_.clear();
}

InternetGames::InternetGames(InternetLobby& lobby, std::uint32_t proto, std::string localBuild, std::string localMods)
    : lobby_(lobby), proto_(proto), build_(std::move(localBuild)), mods_(std::move(localMods)) {}

void InternetGames::start(std::uint64_t nowMs) {
    if (open_) return;
    open_ = true;
    error_.clear();
    refresh(nowMs);
}

void InternetGames::stop() {
    if (!open_) return;
    open_ = false;
    waiting_ = false;
    lobby_.cancel();
    rows_.clear();
    error_.clear();
}

void InternetGames::refresh(std::uint64_t nowMs) {
    if (!open_) return;
    waiting_ = true;
    lastRequest_ = nowMs;
    error_.clear();
    lobby_.list(proto_);
}

void InternetGames::rebuild(std::vector<LobbyGame> games) {
    rows_.clear();
    const std::string localMods = mods_.empty() ? std::string(16, '0') : mods_;
    for (const auto& game : games) {
        InternetGameRow row;
        row.id = game.id;
        row.name = game.name;
        row.mission = game.mission;
        row.title = game.title;
        if (game.build != build_) {
            row.state = InternetGameState::OtherVersion;
            row.stateText = "other version";
        } else if ((game.mods.empty() ? std::string(16, '0') : game.mods) != localMods) {
            row.state = InternetGameState::OtherMods;
            row.stateText = "other mods";
        } else {
            row.state = InternetGameState::SameVersion;
            row.stateText = "same version";
            row.joinable = true;
        }
        rows_.push_back(std::move(row));
    }
}

void InternetGames::tick(std::uint64_t nowMs) {
    if (!open_) return;
    for (const auto& event : lobby_.poll()) {
        if (event.kind == LobbyEvent::Kind::Games) {
            waiting_ = false;
            error_.clear();
            rebuild(event.games);
        } else if (event.kind == LobbyEvent::Kind::Error || event.kind == LobbyEvent::Kind::Closed) {
            waiting_ = false;
            error_ = eventText(event);
        }
    }
    if (!waiting_ && nowMs >= lastRequest_ && nowMs - lastRequest_ >= internetListRefreshMs) refresh(nowMs);
}
}

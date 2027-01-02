#include "relay_path.h"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace mc2::net {
namespace {
constexpr std::array<std::uint8_t, 4> raceMagic{'M', 'C', '2', 'R'};
constexpr std::size_t raceBytes = 13;   // magic 4, kind 1, number 8
bool isRacePacket(std::span<const std::uint8_t> p) { return p.size() == raceBytes && std::equal(raceMagic.begin(), raceMagic.end(), p.begin()); }
std::uint64_t packetNumber(std::span<const std::uint8_t> p) {
    std::uint64_t value = 0;
    for (std::size_t i = 5; i < 13; ++i) value = (value << 8) | p[i];
    return value;
}
}

RelayPath::RelayPath(bool host, std::uint64_t number, std::vector<Endpoint> candidates, Endpoint advertised, std::uint32_t now, bool forceRelay, bool localSymmetric)
    : host_(host), number_(number), candidates_(std::move(candidates)), advertised_(advertised), begin_(now), forceRelay_(forceRelay), symmetric_(localSymmetric) {
    if (candidates_.size() > Meeting::maxAddresses) candidates_.resize(Meeting::maxAddresses);
    if (!advertised_.ip || !advertised_.port) {
        failed_ = true;
        reason_ = meetingFailureText(symmetric_);
    }
}

void RelayPath::server(Endpoint endpoint) {
    if (!startedTurn_) server_ = endpoint;
}

void RelayPath::credentials(TurnCredentials credentials) {
    if (host_ && !haveCredentials_ && !failed_ && credentials.valid()) {
        credentials_ = std::move(credentials);
        haveCredentials_ = true;
    }
}

void RelayPath::offer(Endpoint relay) {
    if (!host_ && !offer_.port && !failed_ && relay.ip && relay.port) offer_ = relay;
}

bool RelayPath::assistanceWanted(std::uint32_t now) const {
    return !failed_ && !connected_ && selected_ == Route::None && (forceRelay_ || now - begin_ >= relayDelay) && now - begin_ < deadline;
}

Endpoint RelayPath::publishable() const { return host_ && turn_.usable() && selected_ != Route::Direct ? turn_.relayed() : Endpoint{}; }

// A relay that is just being completed gets up to 5 s more than the 10 s of the meeting (step() also extends a way that is selected).
bool RelayPath::completing() const {
    if (selected_ != Route::None) return false;
    return host_ ? startedTurn_ && !releasedTurn_ && !turn_.failed() : offer_.port != 0;
}

bool RelayPath::candidate(Endpoint from) const { return std::find(candidates_.begin(), candidates_.end(), from) != candidates_.end(); }

std::vector<std::uint8_t> RelayPath::packet(Kind kind) const {
    std::vector<std::uint8_t> p(raceMagic.begin(), raceMagic.end());
    p.push_back(static_cast<std::uint8_t>(kind));
    for (int shift = 56; shift >= 0; shift -= 8) p.push_back(static_cast<std::uint8_t>(number_ >> shift));
    return p;
}

void RelayPath::send(Route route, Endpoint to, Kind kind) {
    const auto p = packet(kind);
    if (route == Route::Relay && host_) {
        if (turn_.usable()) pending_.push_back(turn_.wrap(to, p));
    } else {
        pending_.push_back({to, p});
    }
}

void RelayPath::select(Route route, Endpoint from) {
    if (selected_ != Route::None) return;
    selected_ = route;
    target_ = from;
    // A direct way was chosen: an allocation that was made meanwhile is given back.
    if (host_ && selected_ == Route::Direct && startedTurn_ && !releasedTurn_) {
        turn_.close(pending_);
        releasedTurn_ = true;
    }
}

std::string RelayPath::turnFailure() const {
    switch (turn_.failure()) {
    case TurnClient::Failure::SignInRefused: return "sign_in_refused";
    case TurnClient::Failure::SignInExpired: return "sign_in_expired";
    case TurnClient::Failure::ConnectionRefused: return "connection_refused";
    case TurnClient::Failure::Other: return "other";
    case TurnClient::Failure::None: break;
    }
    return {};
}
void RelayPath::noteTurn(std::uint32_t now) {
    if (turnNoted_ || turn_.failure() == TurnClient::Failure::None) return;
    turnNoted_ = true;
    turnFailureMs_ = now - begin_;
}

void RelayPath::step(std::uint32_t now, std::vector<Datagram>& out) {
    noteTurn(now);
    // A way selected, or a relay being completed, before the 10 s end gets the extra 5 s to connect; it stays once earned.
    if ((completing() || selected_ != Route::None) && now - begin_ >= deadline - interval) extended_ = true;
    if (!failed_ && !connected_ && now - begin_ >= limit()) {
        failed_ = true;
        reason_ = accepted_ ? "The other player answered, but the connection could not be completed."
                            : meetingFailureText(symmetric_);
        if (startedTurn_ && !releasedTurn_) {
            turn_.close(pending_);
            releasedTurn_ = true;
        }
    }
    if (!failed_ && host_ && selected_ != Route::Direct && !releasedTurn_) {
        if (!startedTurn_ && assistanceWanted(now) && server_.port && haveCredentials_) {
            turn_.start(server_, advertised_, std::move(credentials_), now);
            credentials_ = {};
            startedTurn_ = true;
        }
        if (startedTurn_) { turn_.step(now, pending_); noteTurn(now); }
        if (selected_ == Route::Relay && turn_.failed()) {
            failed_ = true;
            reason_ = turn_.reason();
        }
    }
    if (!failed_ && !connected_ && (!sent_ || now - last_ >= interval)) {
        sent_ = true;
        last_ = now;
        if (selected_ == Route::None) {
            if (!forceRelay_)
                for (const auto& e : candidates_) send(Route::Direct, e, host_ ? Kind::Open : Kind::Probe);
            if (!host_ && offer_.port) send(Route::Relay, offer_, Kind::Probe);
        } else if (!host_ && !accepted_) {
            send(selected_, target_, Kind::Select);
        }
    }
    for (auto& d : pending_) out.push_back(std::move(d));
    pending_.clear();
}

bool RelayPath::receive(Endpoint& from, View& payload, std::uint32_t now) {
    noteTurn(now);
    if (failed_) return true;
    Route incoming = Route::Direct;
    if (host_ && startedTurn_ && !releasedTurn_ && from == turn_.server()) {
        const auto d = turn_.receive(payload, now);
        noteTurn(now);
        if (!d) return true;
        from = d->peer;
        payload = d->payload;
        incoming = Route::Relay;
    } else if (!host_ && offer_.port && from == offer_) {
        incoming = Route::Relay;
    } else if (forceRelay_ || !candidate(from)) {
        return true;
    }
    if (selected_ != Route::None && (incoming != selected_ || from != target_)) return true;
    if (isRacePacket(payload)) {
        if (connected_ || now - begin_ >= limit() || packetNumber(payload) != number_) return true;
        const auto kind = static_cast<Kind>(payload[4]);
        if (host_) {
            if (kind == Kind::Probe) {
                if (incoming == Route::Relay && !turn_.learn(from, now)) return true;
                send(incoming, from, Kind::Answer);
            } else if (kind == Kind::Select) {
                if (incoming == Route::Relay && turn_.peer() != from) return true;
                select(incoming, from);
                accepted_ = true;
                send(incoming, from, Kind::Accept);
            }
        } else if (kind == Kind::Answer) {
            select(incoming, from);
            send(selected_, target_, Kind::Select);
        } else if (kind == Kind::Accept && selected_ != Route::None) {
            accepted_ = true;
        }
        return true;   // Kind::Open only opens the host's router for the guest
    }
    // Old meeting packets and an ENet packet before the way is agreed do not reach ENet.
    if (Meeting::isPacket(payload)) return true;
    return !ready();
}

Datagram RelayPath::outgoing(Endpoint to, View payload) const {
    if (!ready() || to != target_) throw std::runtime_error("no agreed route");
    if (host_ && selected_ == Route::Relay) return turn_.wrap(to, payload);
    return {to, std::vector<std::uint8_t>(payload.begin(), payload.end())};
}

void RelayPath::connected() {
    if (ready()) connected_ = true;
}

void RelayPath::close(std::vector<Datagram>& out) {
    pending_.clear();
    if (startedTurn_ && !releasedTurn_) {
        turn_.close(out);
        releasedTurn_ = true;
    }
    credentials_ = {};
}
}

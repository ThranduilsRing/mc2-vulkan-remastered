#pragma once
#include "turn.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// The way two PCs of an internet match reach each other: direct first, through the relay when no direct way answers. Both sides agree on
// ONE way (SELECT / ACCEPT) and never change it in the match. No socket, no name lookup, no clock: the caller moves the packets.
namespace mc2::net {
class RelayPath {
public:
    using View = std::span<const std::uint8_t>;
    enum class Route { None, Direct, Relay };
    static constexpr std::uint32_t relayDelay = 3000, deadline = 10000, extension = 5000, interval = 100;
    RelayPath(bool host, std::uint64_t number, std::vector<Endpoint> candidates, Endpoint advertised, std::uint32_t now, bool forceRelay, bool localSymmetric = false);
    // The relay server (host only), the credentials from the list service (host only), the relayed address (guest only).
    void server(Endpoint endpoint);
    void credentials(TurnCredentials credentials);
    void offer(Endpoint relay);
    void step(std::uint32_t now, std::vector<Datagram>& out);
    // True: consumed. False: the (possibly changed) address and bytes are for ENet.
    bool receive(Endpoint& from, View& packet, std::uint32_t now);
    // What goes to the socket for an ENet datagram to the selected partner.
    Datagram outgoing(Endpoint to, View payload) const;
    // ENet has connected: the way is final, the 10 s end no longer applies.
    void connected();
    void close(std::vector<Datagram>& out);
    Route route() const { return selected_; }
    Endpoint target() const { return target_; }
    bool ready() const { return target_.port != 0 && accepted_ && !failed_; }
    bool failed() const { return failed_; }
    bool connectedAlready() const { return connected_; }
    // The direct way is silent after relayDelay: the list service is asked for the relay.
    bool assistanceWanted(std::uint32_t now) const;
    Endpoint publishable() const;   // the host's relayed address once it is allocated and no direct way was chosen
    bool hasCredentials() const { return haveCredentials_; }
    bool hasOffer() const { return offer_.port != 0; }
    const std::string& reason() const { return reason_; }
    // The relay server refused or lost the host, even when a direct way won: a fixed label for the log, empty when it did not.
    std::string turnFailure() const;
    std::uint32_t turnFailureMs() const { return turnFailureMs_; }
private:
    enum class Kind : std::uint8_t { Probe = 1, Answer = 2, Select = 3, Accept = 4, Open = 5 };
    std::vector<std::uint8_t> packet(Kind kind) const;
    void send(Route route, Endpoint to, Kind kind);
    bool candidate(Endpoint from) const;
    void select(Route route, Endpoint from);
    void noteTurn(std::uint32_t now);
    bool completing() const;
    std::uint32_t limit() const { return deadline + (extended_ || completing() ? extension : 0); }
    bool host_;
    std::uint64_t number_;
    std::vector<Endpoint> candidates_;
    Endpoint advertised_{};
    std::uint32_t begin_, last_ = 0;
    bool forceRelay_, symmetric_, sent_ = false, accepted_ = false, connected_ = false, failed_ = false, haveCredentials_ = false, startedTurn_ = false, releasedTurn_ = false, extended_ = false;   // extended_: the extra 5 s was earned (a way selected or a relay completing before the 10 s end) and stays
    Route selected_ = Route::None;
    Endpoint target_{}, offer_{}, server_{};
    TurnCredentials credentials_;
    TurnClient turn_;
    std::vector<Datagram> pending_;
    std::string reason_;
    std::uint32_t turnFailureMs_ = 0;
    bool turnNoted_ = false;
};
}

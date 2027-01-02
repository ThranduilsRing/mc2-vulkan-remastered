#pragma once
#include "lockstep.h"
#include <istream>
#include <string>

namespace mc2::net {
// The second seat of a co-op match played by one game: the transport is replaced by an in-process Lockstep for the other slot. What this
// game sends goes into it, what it sends comes back from pump(), and it answers every step with the hash this game computed, so the
// comparison is between two runs that differ only in the local seat.
class OfflinePeer final : public Session {
public:
    OfflinePeer(std::uint32_t localSeat, sim::Tick delay, Identity peer, const owner::Seats* seats = nullptr);
    sim::Tick delay() const { return delay_; }
    // An order of the other seat, entered like a click of its player; false when the batch is full or the seat is stopped.
    bool queueOther(sim::OrderEnvelope envelope) { return other_.queue(std::move(envelope)); }
    // After this game queued its own orders and sealed: the other seat seals its batch for the same step.
    void sealOther() { other_.seal(); }
    // This game finished a step with `hash`; the other seat finishes the same step with the same hash.
    void answer(const StateHash& hash);
    void end(Outcome outcome) { other_.finishMission(outcome); }
    void send(std::span<const std::uint8_t> packet) override { other_.receive(packet); }
    std::vector<save::Bytes> pump() override { return other_.takeOutgoing(); }
    bool connected() const override { return true; }
    void missionLoading(bool) override {}
    std::string error() const override { return other_.error(); }
    std::optional<Identity> peerIdentity() const override { return peer_; }
    Recovery recovery() const override { return {}; }
    void recovered(unsigned) override {}
    void closeWith(std::uint32_t) override {}
    std::uint32_t peerCloseCode() const override { return closeLost; }
private:
    Lockstep other_;
    sim::Tick delay_;
    Identity peer_;
};
// The H and T rows of two session.trace files: the line to print. Anything missing, malformed or cut short is never "equal".
std::string compareFixtureTraces(std::istream& first, std::istream& second);
}

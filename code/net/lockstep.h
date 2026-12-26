#pragma once
#include "session.h"
#include "match_end.h"
#include "../tactical_order_queue.h"
#include <map>

namespace mc2::net {
inline constexpr sim::Tick inputDelay = 3;
// A step may start while the other peer's checksum confirmation is at most this many steps behind it.
inline constexpr sim::Tick maxChecksumLag = 30;
inline constexpr std::uint32_t peerSourceBase = 100;
using StateHash = std::array<std::uint64_t, 5>;
struct Divergence {
    sim::Tick tick = 0;
    StateHash local{}, remote{};
};
// Pure protocol state. Transport scheduling and local frame timing cannot advance it.
class Lockstep {
public:
    explicit Lockstep(std::uint32_t slot, sim::Tick delay = inputDelay);
    bool queue(sim::OrderEnvelope envelope);
    void stop(std::string_view reason) { if (error_.empty()) error_ = reason; }
    // The local player asks to skip the running intro movie. Travels in the next sealed batch and takes effect on both
    // peers at the same agreed step (skipAgreed()); false when this peer already asked or the session is stopped.
    bool requestSkip();
    // True while an agreed step (between beginTick and finishTick) carries a skip from either peer.
    bool skipAgreed() const;
    void seal();
    void receive(std::span<const std::uint8_t> packet);
    std::vector<save::Bytes> takeOutgoing();
    bool ready() const;
    std::vector<sim::OrderEnvelope> beginTick();
    void finishTick(StateHash hash);
    // The match ended after the last completed step: the end (step, outcome) goes out after that step's hash, through the same
    // outgoing queue. No further step starts. A different step or outcome from the other game stops both.
    void finishMission(Outcome outcome);
    // Both games ended on the same step with the same outcome and every step's hashes matched.
    bool endAgreed() const;
    sim::Tick completed() const { return completed_; }
    // Highest step whose checksum both peers confirmed equal; unconfirmed steps are retained only up to maxChecksumLag.
    sim::Tick confirmed() const { return confirmed_; }
    std::size_t pendingChecksums() const { return hashes_.size(); }
    const std::string& error() const { return error_; }
    const std::optional<Divergence>& divergence() const { return divergence_; }
private:
    struct Frame { std::array<std::optional<std::vector<sim::OrderEnvelope>>, 2> orders; std::array<bool, 2> skip{}; };
    std::uint32_t slot_;
    sim::Tick delay_;
    sim::Tick completed_ = 0, confirmed_ = 0;
    std::uint64_t sequence_ = 0, remoteSequence_ = 0;
    sim::Tick nextRemoteTick_ = 1;
    bool executing_ = false;
    bool skipPending_ = false, skipRequested_ = false, remoteSkipSeen_ = false;
    std::map<sim::Tick, Frame> frames_;
    std::map<sim::Tick, std::array<std::optional<StateHash>, 2>> hashes_;
    std::vector<sim::OrderEnvelope> pending_;
    std::vector<save::Bytes> outgoing_;
    std::string error_;
    std::optional<Divergence> divergence_;
    struct End { sim::Tick tick; Outcome outcome; };
    std::optional<End> localEnd_, remoteEnd_;
    void compareEnd();
    void sendFrame(sim::Tick tick, std::vector<sim::OrderEnvelope> orders, bool skip = false);
    void compare(sim::Tick tick);
};
// Units a network match adds so both players have one: the larger of --mp-roster N and 2 (a mission with one authored unit gives
// the second player none). Nothing to copy adds nothing; solo play never calls it. Not rosterTarget(): that also splits lances.
constexpr std::uint32_t coopTopUp(bool network, std::uint32_t rosterOption, std::uint32_t units, bool canCopy) {
    const std::uint32_t target = rosterOption > 2 ? rosterOption : 2u;
    return network && canCopy && target > units ? target - units : 0u;
}
// Initial Team 0 roster (GAMEPLAY-05.3 co-op): the host (slot 0) commands the first half, the client (slot 1) the second
// half, so a two-lance drop gives each player a lance (8 -> 4 + 4; an odd count gives the client the extra unit). Up to
// three units this is the 05.1 rule (host unit 0, client the rest: stock mc2_01 and its MP fixtures are unchanged).
// Runtime additions (initial false) belong to slot 0. Command admission only (which peer may order a unit); solo never calls it.
constexpr std::uint32_t moverOwner(std::uint32_t index, std::uint32_t count, bool initial = true) {
    return initial && count > 1 && index >= count / 2 ? 1u : 0u;
}
// An order point from the other PC that no map reaches (the archive passes any finite value); refused on both PCs alike,
// because a path search toward it never ends.
constexpr bool absurdPoint(const save::Vec3& p) {
    constexpr float limit = 1.0e6f;
    return p.x > limit || p.x < -limit || p.y > limit || p.y < -limit || p.z > limit || p.z < -limit;
}
}

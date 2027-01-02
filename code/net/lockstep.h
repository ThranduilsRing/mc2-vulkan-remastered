#pragma once
#include "session.h"
#include "match_end.h"
#include "../tactical_order_queue.h"
#include "../unit_owner.h"
#include <deque>
#include <map>

// Both games run the same step and compare a checksum. Nothing that can differ between two PCs may be read inside the step: wall clock,
// frame rate, a graphics or UI option, pointer values or the order of a pointer-keyed container, rand(). A setting the step reads must be in
// SIM_GATES (cmake/gen_build_fingerprint.py), or two builds that differ in it can meet.
namespace mc2::net {
inline constexpr sim::Tick inputDelay = 3;
// A step may start while the other game's checksum of the last completed step is at most this many steps behind; a difference is
// still found at its own step, and the end of the match waits until every step is confirmed.
inline constexpr sim::Tick hashWindow = 30;
// Records kept for a replaced link, and the bytes of them sent again before the other game answers (its receive queue is 512 KiB).
inline constexpr std::size_t historyBatches = 64, replayWindow = 128 * 1024;
inline constexpr std::uint32_t peerSourceBase = 100;
using StateHash = std::array<std::uint64_t, 5>;
// Every record this class sends is written field by field with these widths (save::Archive), never as a struct. A `long` or a size_t put into
// one would give another byte size on another system, so each type that reaches the wire is pinned here and the build stops on the first change.
static_assert(sizeof(sim::Tick) == 8 && sizeof(StateHash) == 40 && sizeof(StateHash::value_type) == 8, "net record: tick and state hash widths");
static_assert(sizeof(Outcome) == 4 && sizeof(sim::QueueMode) == 4, "net record: enum widths");
static_assert(sizeof(sim::OrderEnvelope::applyTick) == 8 && sizeof(sim::OrderEnvelope::sourceId) == 4 && sizeof(sim::OrderEnvelope::sequence) == 8,
    "net record: order envelope field widths");
struct Divergence {
    sim::Tick tick = 0;
    StateHash local{}, remote{};
};
// Pure protocol state. Transport scheduling and local frame timing cannot advance it.
class Lockstep {
public:
    // `seats`: the match's commanders (must outlive this). Once the second seat has one, an order is issued by the commander of its
    // sending seat and any other issuer is refused; without it both players share commander 0 as before.
    explicit Lockstep(std::uint32_t slot, sim::Tick delay = inputDelay, const owner::Seats* seats = nullptr);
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
    // Both games ended on the same step with the same outcome and the same hashes for it.
    bool endAgreed() const;
    sim::Tick completed() const { return completed_; }
    sim::Tick confirmed() const { return confirmed_; }
    // The last 64 sealed batches (exact bytes, empty ones and movie skips included) and the last 64 hashes of this game, kept for a
    // replaced link; null for a step that was never sealed or is older.
    const save::Bytes* batch(sim::Tick tick) const;
    const StateHash* digest(sim::Tick tick) const;
    // A replaced link: nothing sent before it is known to have arrived. The next takeOutgoing() starts with our state (steps, records
    // received, the last hashes); the other game's state says what to send again, once each, ahead of anything new, with at most
    // replayWindow bytes unanswered. Its hashes are compared with ours at once: a difference stops with the desync text.
    void beginResume();
    bool resuming() const { return resume_; }
    // The other game's state is known and all it had sent is here; steps may run until both are at the higher one.
    bool catchingUp() const;
    // Both at the higher step, every hash through it agrees, everything sent again: normal play may go on (endResume()).
    bool resumed() const;
    void endResume() { resume_ = false; }
    // The other game holds our end record.
    bool peerHasEnd() const { return peerEnd_; }
    const std::string& error() const { return error_; }
    const std::optional<Divergence>& divergence() const { return divergence_; }
private:
    struct Frame { std::array<std::optional<std::vector<sim::OrderEnvelope>>, 2> orders; std::array<bool, 2> skip{}; };
    std::uint32_t slot_;
    const owner::Seats* seats_;
    std::uint32_t issuerOf(std::uint32_t seat) const { return seats_ && seats_->commander[1] != owner::none ? static_cast<std::uint32_t>(seats_->commander[seat]) : 0u; }
    sim::Tick delay_;
    sim::Tick completed_ = 0;
    std::uint64_t sequence_ = 0, remoteSequence_ = 0;
    sim::Tick nextRemoteTick_ = 1;
    sim::Tick remoteHashed_ = 0, confirmed_ = 0;   // last step with the other checksum / last step both checksums agree on, none open below
    bool executing_ = false;
    bool skipPending_ = false, skipRequested_ = false, remoteSkipSeen_ = false;
    std::map<sim::Tick, Frame> frames_;
    std::map<sim::Tick, std::array<std::optional<StateHash>, 2>> hashes_;
    std::vector<sim::OrderEnvelope> pending_;
    struct Record { std::uint64_t number; std::uint32_t kind; sim::Tick tick; save::Bytes bytes; };
    std::deque<Record> journal_;   // every record sent, numbered from 1; the last 64 batches and 64 hashes stay
    std::map<sim::Tick, StateHash> history_;
    std::uint64_t sent_ = 0, received_ = 0, nextSend_ = 1, peerAcked_ = 0, peerSent_ = 0, ackedReceived_ = 0;
    sim::Tick target_ = 0;
    bool resume_ = false, stateOut_ = false, peerKnown_ = false, peerEnd_ = false;
    std::array<std::size_t, 2> kept_{};
    void emit(std::uint32_t kind, sim::Tick tick, save::Bytes bytes);
    const Record* at(std::uint64_t number);
    void control(std::uint32_t kind, save::Archive& a);
    void record(std::span<const std::uint8_t> packet);
    std::string error_;
    std::optional<Divergence> divergence_;
    struct End { sim::Tick tick; Outcome outcome; };
    std::optional<End> localEnd_, remoteEnd_;
    void compareEnd();
    void sendFrame(sim::Tick tick, std::vector<sim::OrderEnvelope> orders, bool skip = false);
    void compare(sim::Tick tick);
};
// Units a network match adds so both players have one (not with seats, see below): the larger of --mp-roster N and 2 (a mission with one authored unit gives
// the second player none). Nothing to copy adds nothing; solo play never calls it. Not rosterTarget(): that also splits lances.
constexpr std::uint32_t coopTopUp(bool network, std::uint32_t rosterOption, std::uint32_t units, bool canCopy, bool seats = false) {
    const std::uint32_t target = seats ? rosterOption : rosterOption > 2 ? rosterOption : 2u;   // with seats a copy is made only on purpose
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

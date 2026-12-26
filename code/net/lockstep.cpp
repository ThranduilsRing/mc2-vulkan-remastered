#include "lockstep.h"
#include <stdexcept>

namespace mc2::net {
namespace {
constexpr std::uint32_t inputMessage = 1, hashMessage = 2, endMessage = 3, maxOrders = 128;
void encodeFrame(save::Archive& a, std::uint32_t& kind, sim::Tick& tick,
    std::vector<sim::OrderEnvelope>& orders, std::uint32_t& skip) {
    a(kind, tick); a.sequence(orders, maxOrders); a(skip);
}
}
Lockstep::Lockstep(std::uint32_t slot, sim::Tick delay) : slot_(slot), delay_(delay) {
    if (slot > 1) throw std::invalid_argument("MP supports exactly two peers");
    if (delay < 3 || delay > 12) throw std::invalid_argument("MP delay must be 3..12 ticks");
    // Bootstrap only local empty markers. The other peer must send its own.
    for (sim::Tick tick = 1; tick <= delay_; ++tick) sendFrame(tick, {});
}
bool Lockstep::queue(sim::OrderEnvelope envelope) {
    // UI is also serviced during a running step; those inputs belong to the next batch.
    auto target = completed_ + delay_ + 1 + (executing_ ? 1 : 0);
    if (!error_.empty() || pending_.size() >= maxOrders) return false;
    // A click while waiting for the peer belongs to the next unsealed batch.
    if (frames_[target].orders[slot_]) ++target;
    envelope.applyTick = target;
    envelope.sourceId = peerSourceBase + slot_;
    envelope.sequence = sequence_;
    envelope.issuer = sim::CommanderId{0};
    if (envelope.payload.origin != sim::OrderOrigin::Player) return false;
    save::Archive check;
    check(envelope);
    if (!check.good()) return false;
    pending_.push_back(std::move(envelope));
    ++sequence_;
    return true;
}
bool Lockstep::requestSkip() {
    if (!error_.empty() || skipRequested_) return false;
    skipRequested_ = skipPending_ = true;
    return true;
}
bool Lockstep::skipAgreed() const {
    if (!executing_) return false;
    if (!frames_.contains(completed_ + 1)) return false;
    const auto& frame = frames_.at(completed_ + 1);
    return frame.skip[0] || frame.skip[1];
}
void Lockstep::sendFrame(sim::Tick tick, std::vector<sim::OrderEnvelope> orders, bool skip) {
    save::Archive a;
    auto kind = inputMessage;
    std::uint32_t skipWire = skip ? 1 : 0;
    encodeFrame(a, kind, tick, orders, skipWire);
    if (!a.good() || a.bytes().size() > maxPacketBytes) { error_ = "MP input batch exceeds limit"; return; }
    frames_[tick].orders[slot_] = std::move(orders);
    frames_[tick].skip[slot_] = skip;
    outgoing_.push_back(a.bytes());
}
void Lockstep::seal() {
    if (!error_.empty() || executing_) return;
    // The other game ended on a step this one finished without ending: they no longer agree.
    if (remoteEnd_ && !localEnd_ && completed_ >= remoteEnd_->tick) { stop("MP terminal step or outcome mismatch"); return; }
    const auto tick = completed_ + delay_ + 1;
    if (frames_[tick].orders[slot_]) return;
    sendFrame(tick, std::move(pending_), skipPending_);
    pending_.clear();
    skipPending_ = false;
}
void Lockstep::receive(std::span<const std::uint8_t> packet) {
    if (!error_.empty()) return;
    if (packet.size() > maxPacketBytes) { error_ = "MP packet exceeds limit"; return; }
    save::Archive a(packet);
    std::uint32_t kind = 0;
    sim::Tick tick = 0;
    a(kind, tick);
    // With late checksums the other game may run up to delay_ steps ahead of this one: its sealed frame can be at
    // completed_ + 2 * delay_ + 2, its hash at completed_ + delay_ + 1 and its end at completed_ + delay_ + 1.
    if (!a.good() || tick == 0 || tick > completed_ + 2 * delay_ + 2) { error_ = "MP invalid tick marker"; return; }
    const auto remote = 1u - slot_;
    if (kind == inputMessage) {
        std::vector<sim::OrderEnvelope> orders;
        a.sequence(orders, maxOrders);
        std::uint32_t skip = 0;
        a(skip);
        if (a.good() && skip > 1) { error_ = "MP forged skip flag"; return; }
        if (!a.finish() || tick != nextRemoteTick_ || tick <= completed_ || frames_[tick].orders[remote]) {
            error_ = "MP invalid or duplicate input batch"; return;
        }
        auto sequence = remoteSequence_;
        for (const auto& order : orders) {
            if (order.applyTick != tick || order.sourceId != peerSourceBase + remote ||
                order.sequence != sequence++ || order.issuer != sim::OrderIssuer{sim::CommanderId{0}} ||
                order.payload.origin != sim::OrderOrigin::Player) {
                error_ = "MP forged order source, tick or sequence"; return;
            }
        }
        if (skip && remoteSkipSeen_) { error_ = "MP duplicate skip"; return; } // a peer asks once (requestSkip)
        remoteSkipSeen_ |= skip != 0;
        remoteSequence_ = sequence;
        ++nextRemoteTick_;
        frames_[tick].orders[remote] = std::move(orders);
        frames_[tick].skip[remote] = skip != 0;
    } else if (kind == hashMessage) {
        StateHash hash{};
        a(hash);
        if (!a.finish() || tick <= confirmed_ || tick > completed_ + delay_ + 2 || hashes_[tick][remote]) {
            error_ = "MP invalid or duplicate state hash"; return;
        }
        hashes_[tick][remote] = hash;
        compare(tick);
    } else if (kind == endMessage) {
        std::uint32_t outcome = 0;
        a(outcome);
        if (!a.finish() || remoteEnd_ || !validOutcome(outcome) || tick > completed_ + delay_ + 1) {
            error_ = "MP invalid match end"; return;
        }
        remoteEnd_ = End{tick, static_cast<Outcome>(outcome)};
        if (tick < completed_) { stop("MP terminal step or outcome mismatch"); return; }
        compareEnd();
    } else error_ = "MP unknown packet type";
}
void Lockstep::compareEnd() {
    if (localEnd_ && remoteEnd_ && (localEnd_->tick != remoteEnd_->tick || localEnd_->outcome != remoteEnd_->outcome))
        stop("MP terminal step or outcome mismatch");
}
void Lockstep::finishMission(Outcome outcome) {
    if (localEnd_) return;
    if (executing_ || !completed_) { stop("MP match end without a completed step"); return; }
    localEnd_ = End{completed_, outcome};
    save::Archive a;
    auto kind = endMessage;
    auto value = static_cast<std::uint32_t>(outcome);
    a(kind, completed_, value);
    outgoing_.push_back(a.bytes());   // after the hash finishTick queued for this step
    compareEnd();
}
bool Lockstep::endAgreed() const {
    if (!error_.empty() || !localEnd_ || !remoteEnd_) return false;
    if (localEnd_->tick != remoteEnd_->tick || localEnd_->outcome != remoteEnd_->outcome) return false;
    // Every step must be confirmed, not only the last one: open late checksums still have to arrive before "match over".
    return localEnd_->tick == completed_ && confirmed_ == completed_;
}
std::vector<save::Bytes> Lockstep::takeOutgoing() { return std::exchange(outgoing_, {}); }
bool Lockstep::ready() const {
    if (!error_.empty() || executing_ || localEnd_) return false;
    if (remoteEnd_ && completed_ >= remoteEnd_->tick) return false;   // the other game has no further step
    // The other side's checksum confirmation may lag by at most maxChecksumLag steps behind the step that would start.
    if (completed_ + 1 - confirmed_ > maxChecksumLag) return false;
    const auto next = frames_.find(completed_ + 1);
    if (next == frames_.end()) return false;
    const auto& [tick, frame] = *next;
    return frame.orders[0] && frame.orders[1];
}
std::vector<sim::OrderEnvelope> Lockstep::beginTick() {
    if (!ready()) throw std::logic_error("MP tick is not agreed");
    executing_ = true;
    std::vector<sim::OrderEnvelope> result;
    for (auto& orders : frames_.at(completed_ + 1).orders)
        result.insert(result.end(), orders->begin(), orders->end());
    return result;
}
void Lockstep::compare(sim::Tick tick) {
    const auto found = hashes_.find(tick);
    if (found == hashes_.end() || !found->second[0] || !found->second[1]) return;
    if (found->second[0] != found->second[1]) {
        divergence_ = Divergence{tick, *found->second[slot_], *found->second[1u - slot_]};
        error_ = "MP_DESYNC tick=" + std::to_string(tick);
        return;
    }
    // Confirm every contiguous equal pair and erase it, so remembered checksums stay bounded to unconfirmed steps.
    while (true) {
        const auto next = hashes_.find(confirmed_ + 1);
        if (next == hashes_.end() || !next->second[0] || !next->second[1]) return;
        if (next->second[0] != next->second[1]) {
            divergence_ = Divergence{confirmed_ + 1, *next->second[slot_], *next->second[1u - slot_]};
            error_ = "MP_DESYNC tick=" + std::to_string(confirmed_ + 1);
            return;
        }
        const auto step = confirmed_ + 1;
        hashes_.erase(next);
        confirmed_ = step;
    }
}
void Lockstep::finishTick(StateHash hash) {
    if (!executing_ || !error_.empty()) throw std::logic_error("MP tick completion without agreed step");
    executing_ = false;
    ++completed_;
    frames_.erase(completed_);
    hashes_[completed_][slot_] = hash;
    save::Archive a;
    auto kind = hashMessage;
    a(kind, completed_, hash);
    outgoing_.push_back(a.bytes());
    compare(completed_);
}
}

#include "lockstep.h"
#include <stdexcept>

namespace mc2::net {
namespace {
constexpr std::uint32_t inputMessage = 1, hashMessage = 2, endMessage = 3, resumeMessage = 4, ackMessage = 5, maxOrders = 128;
void encodeFrame(save::Archive& a, std::uint32_t& kind, sim::Tick& tick,
    std::vector<sim::OrderEnvelope>& orders, std::uint32_t& skip) {
    a(kind, tick); a.sequence(orders, maxOrders); a(skip);
}
}
Lockstep::Lockstep(std::uint32_t slot, sim::Tick delay, const owner::Seats* seats) : slot_(slot), seats_(seats), delay_(delay) {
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
    envelope.issuer = sim::CommanderId{issuerOf(slot_)};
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
    emit(inputMessage, tick, a.bytes());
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
    save::Archive head(packet);
    std::uint32_t first = 0;
    head(first);
    if (head.good() && (first == resumeMessage || first == ackMessage)) return control(first, head);
    record(packet);
    if (error_.empty()) ++received_;
}
void Lockstep::record(std::span<const std::uint8_t> packet) {
    save::Archive a(packet);
    std::uint32_t kind = 0;
    sim::Tick tick = 0;
    a(kind, tick);
    // A peer can seal its next batch after receiving our last hash, before we service its hash.
    // The other game may run up to hashWindow + 1 steps ahead of this one's checksums.
    if (!a.good() || tick == 0 || tick > completed_ + hashWindow + delay_ + 3) { error_ = "MP invalid tick marker"; return; }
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
                order.sequence != sequence++ || order.issuer != sim::OrderIssuer{sim::CommanderId{issuerOf(remote)}} ||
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
        // Checksums come one per step, in order; a missing, repeated or far-ahead one is a fault.
        if (!a.finish() || tick != remoteHashed_ + 1 || tick > completed_ + hashWindow + 1) {
            error_ = "MP invalid, missing or duplicate state hash"; return;
        }
        if ((localEnd_ && tick > localEnd_->tick) || remoteEnd_) {
            stop("MP terminal step or outcome mismatch"); return;
        }
        remoteHashed_ = tick;
        hashes_[tick][remote] = hash;
        compare(tick);
    } else if (kind == endMessage) {
        std::uint32_t outcome = 0;
        a(outcome);
        if (!a.finish() || remoteEnd_ || !validOutcome(outcome) || tick > completed_ + hashWindow + 1 || tick != remoteHashed_) {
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
    // The next remote hash can arrive before we announce our own last step.
    if (remoteHashed_ > completed_) { stop("MP terminal step or outcome mismatch"); return; }
    localEnd_ = End{completed_, outcome};
    save::Archive a;
    auto kind = endMessage;
    auto value = static_cast<std::uint32_t>(outcome);
    a(kind, completed_, value);
    emit(endMessage, completed_, a.bytes());   // after the hash finishTick queued for this step
    compareEnd();
}
bool Lockstep::endAgreed() const {
    // Every step, not only the last, is confirmed by both games.
    return error_.empty() && localEnd_ && remoteEnd_ && confirmed_ == completed_;
}
void Lockstep::emit(std::uint32_t kind, sim::Tick tick, save::Bytes bytes) {
    journal_.push_back({++sent_, kind, tick, std::move(bytes)});
    if (kind != endMessage) ++kept_[kind == inputMessage ? 0 : 1];
    while (kept_[0] > historyBatches || kept_[1] > historyBatches) {
        if (journal_.front().kind != endMessage) --kept_[journal_.front().kind == inputMessage ? 0 : 1];
        journal_.pop_front();
    }
}
const Lockstep::Record* Lockstep::at(std::uint64_t number) {
    if (journal_.empty() || number < journal_.front().number || number > sent_) { stop("MP_DESYNC resume history missing"); return nullptr; }
    return &journal_[number - journal_.front().number];
}
const save::Bytes* Lockstep::batch(sim::Tick tick) const {
    for (const auto& r : journal_) if (r.kind == inputMessage && r.tick == tick) return &r.bytes;
    return nullptr;
}
const StateHash* Lockstep::digest(sim::Tick tick) const {
    const auto it = history_.find(tick);
    return it == history_.end() ? nullptr : &it->second;
}
void Lockstep::beginResume() {
    resume_ = stateOut_ = true;
    peerKnown_ = false;
    nextSend_ = sent_ + 1;
}
bool Lockstep::catchingUp() const {
    return error_.empty() && resume_ && peerKnown_ && received_ >= peerSent_ && completed_ < target_;
}
bool Lockstep::resumed() const {
    return error_.empty() && resume_ && peerKnown_ && !executing_ && !stateOut_ && nextSend_ > sent_ && received_ >= peerSent_ &&
        completed_ >= target_ && confirmed_ >= target_;
}
// The state of this game (4: steps done, records received and sent, the other end seen, the last hashes) and the receipt count (5).
void Lockstep::control(std::uint32_t kind, save::Archive& a) {
    if (kind == ackMessage) {
        std::uint64_t count{};
        a(count);
        if (!a.finish() || count > sent_) return stop("MP_DESYNC invalid acknowledgement");
        if (resume_ && peerKnown_ && count >= peerAcked_ && count < nextSend_) peerAcked_ = count;
        return;
    }
    sim::Tick step{};
    std::uint64_t got{}, sent{};
    std::uint32_t end{};
    std::vector<StateHash> hashes;
    a(step, got, sent, end);
    a.sequence(hashes, historyBatches);
    if (!a.finish() || !resume_ || peerKnown_ || end > 1 || hashes.size() > step || got > sent_ || sent < received_ ||
        step > completed_ + hashWindow + 1 || completed_ > step + hashWindow + 1 ||
        (got < sent_ && (journal_.empty() || journal_.front().number > got + 1)))
        return stop("MP_DESYNC invalid resume state");
    // Every step both games hold is compared before anything is replayed: a difference ends the match at its own step.
    for (std::size_t i = 0; i < hashes.size(); ++i) {
        const auto tick = step - hashes.size() + 1 + i;
        const auto* mine = digest(tick);
        if (mine && *mine != hashes[i]) {
            divergence_ = Divergence{tick, *mine, hashes[i]};
            error_ = "MP_DESYNC tick=" + std::to_string(tick);
            return;
        }
    }
    peerKnown_ = true;
    peerAcked_ = got;
    nextSend_ = got + 1;
    peerSent_ = sent;
    peerEnd_ = end != 0;
    target_ = (std::max)(step, completed_);
}
std::vector<save::Bytes> Lockstep::takeOutgoing() {
    std::vector<save::Bytes> out;
    if (!resume_) {
        for (; nextSend_ <= sent_; ++nextSend_) if (const auto* r = at(nextSend_)) out.push_back(r->bytes);
        return out;
    }
    if (stateOut_) {
        stateOut_ = false;
        save::Archive a;
        auto kind = resumeMessage;
        std::vector<StateHash> hashes;
        for (const auto& [tick, hash] : history_) hashes.push_back(hash);
        std::uint32_t end = remoteEnd_ ? 1 : 0;
        a(kind, completed_, received_, sent_, end);
        a.sequence(hashes, historyBatches);
        ackedReceived_ = received_;   // the state carries the receipt count
        out.push_back(a.bytes());
    }
    if (!peerKnown_) return out;
    std::size_t unanswered = 0;
    for (auto n = peerAcked_ + 1; n < nextSend_; ++n) if (const auto* r = at(n)) unanswered += r->bytes.size();
    while (nextSend_ <= sent_ && error_.empty() && (!unanswered || unanswered < replayWindow)) {
        const auto* r = at(nextSend_);
        if (!r) break;
        unanswered += r->bytes.size();
        out.push_back(r->bytes);
        ++nextSend_;
    }
    if (received_ != ackedReceived_) {
        save::Archive a;
        auto kind = ackMessage;
        a(kind, received_);
        ackedReceived_ = received_;
        out.push_back(a.bytes());
    }
    return out;
}
bool Lockstep::ready() const {
    if (!error_.empty() || executing_ || localEnd_) return false;
    if (remoteEnd_ && completed_ >= remoteEnd_->tick) return false;   // the other game has no further step
    if (completed_ > remoteHashed_ + hashWindow) return false;   // the other checksums are too far behind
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
    const auto& hashes = hashes_.at(tick);
    if (!hashes[0] || !hashes[1]) return;
    if (hashes[0] != hashes[1]) {
        divergence_ = Divergence{tick, *hashes[slot_], *hashes[1u - slot_]};
        error_ = "MP_DESYNC tick=" + std::to_string(tick);
        return;
    }
    // Both agree: forget every confirmed step, so only the open window is kept.
    for (auto open = hashes_.find(confirmed_ + 1); open != hashes_.end() && open->first == confirmed_ + 1 &&
         open->second[0] && open->second[1] && open->second[0] == open->second[1]; open = hashes_.find(confirmed_ + 1)) {
        hashes_.erase(open);
        ++confirmed_;
    }
}
void Lockstep::finishTick(StateHash hash) {
    if (!executing_ || !error_.empty()) throw std::logic_error("MP tick completion without agreed step");
    executing_ = false;
    ++completed_;
    frames_.erase(completed_);
    hashes_[completed_][slot_] = hash;
    history_[completed_] = hash;
    if (history_.size() > historyBatches) history_.erase(history_.begin());
    save::Archive a;
    auto kind = hashMessage;
    a(kind, completed_, hash);
    emit(hashMessage, completed_, a.bytes());
    compare(completed_);
}
}

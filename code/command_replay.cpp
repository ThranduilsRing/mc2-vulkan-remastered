#include "command_replay.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "appearance_rng.h"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <cstdio>
#include <charconv>
#include <unordered_map>
#include <utility>
#include "sim_rng_state.h"
#include "sim_code_identity.h"

namespace mc2::replay {
namespace {
struct Command {
    sim::Tick admitted = 0;
    sim::OrderEnvelope envelope;
    std::optional<sim::OrderReceipt> receipt;
};
struct Checkpoint { std::uint64_t tick; std::array<std::uint64_t, 5> values; };
struct Session {
    std::ofstream record;
    bool playback = false, failed = false, complete = false;
    std::vector<Command> commands;
    std::vector<Checkpoint> checkpoints;
    std::unordered_map<std::uint64_t, std::string> pilotRows;
    std::size_t nextHash = 0;
    std::size_t recordedCommands = 0, recordedHashes = 0;
    // Version 3 is the every-step, fixed-length file; version 4 is anything else.
    unsigned version = 3;
    std::uint64_t hashEvery = 1, lastTick = 0;
    std::size_t bytes = 0;
    bool truncated = false;
    std::vector<std::pair<std::string, std::string>> meta;
    // The step the order queue was last seen in: unrecorded() has no queue of its own.
    std::uint64_t lastStep = 0;
    std::vector<std::pair<std::string, std::size_t>> unrecordedCounts;
    struct Mark { std::uint64_t step; std::string what; };
    std::optional<Mark> firstMark;
    bool inexact = false;
};
Session session;
// A battle has no known length, so a version 4 file and its parse are bounded.
constexpr std::size_t maxV4Bytes = 8u << 20, maxV4Line = 1u << 20, footerReserve = 64;
void put(const std::string& text, bool flush, bool footer = false) {
    if (session.failed || !session.record.is_open()) return;
    if (session.version >= 4 && session.bytes + text.size() + (footer ? 0 : footerReserve) > maxV4Bytes) {
        failRecording("size cap");
        return;
    }
    session.record << text;
    if (flush || session.version < 4) session.record << std::flush;
    session.bytes += text.size();
    if (!session.record) failRecording("write failed");
}
}
std::string unrecordedSummary() {
    std::string text;
    for (const auto& [what, count] : session.unrecordedCounts)
        text += (text.empty() ? "" : ",") + what + ':' + std::to_string(count);
    return text.empty() ? "none" : text;
}
namespace {
void finishRecording() {
    put("E " + std::to_string(session.recordedCommands) + ' ' + std::to_string(session.recordedHashes) + '\n', true, true);
    const bool ok = !session.failed;
    session.record.close();
    if (!ok) return;
    session.complete = true;
    std::fprintf(stderr, "[REPLAY_RECORDED v1] tick=%llu commands=%zu checkpoints=%zu unrecorded=%s\n",
        static_cast<unsigned long long>(session.lastTick), session.recordedCommands, session.recordedHashes,
        unrecordedSummary().c_str());
    std::fflush(stderr);
}
void reportClock(std::uint64_t expected, std::uint64_t actual) {
    session.failed = true;
    std::fprintf(stderr, "[REPLAY_DIVERGED v1] tick=%llu subsystem=clock expected=%llu actual=%llu\n",
        static_cast<unsigned long long>(expected), static_cast<unsigned long long>(expected),
        static_cast<unsigned long long>(actual));
    std::fflush(stderr);
}
constexpr std::array names{"movers", "objects", "abl", "animation", "rng"};
std::string encode(sim::OrderEnvelope envelope) {
    save::Archive archive;
    archive(envelope);
    if (!archive.good()) throw std::runtime_error("replay command serialization failed");
    std::ostringstream text;
    for (auto byte : archive.bytes()) text << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
    return text.str();
}
sim::OrderEnvelope decode(std::string_view text) {
    if (text.size() % 2 || text.size() > save::maxFileBytes * 2) throw std::runtime_error("invalid replay command size");
    save::Bytes bytes;
    for (std::size_t i = 0; i < text.size(); i += 2) {
        unsigned byte = 0;
        const auto pair = std::from_chars(text.data() + i, text.data() + i + 2, byte, 16);
        if (pair.ec != std::errc{} || pair.ptr != text.data() + i + 2 || byte > 255)
            throw std::runtime_error("invalid replay command encoding");
        bytes.push_back(static_cast<std::uint8_t>(byte));
    }
    sim::OrderEnvelope envelope;
    save::Archive archive(bytes);
    archive(envelope);
    if (!archive.finish()) throw std::runtime_error("invalid replay command payload");
    return envelope;
}
std::expected<sim::OrderReceipt, sim::OrderError> install(sim::TacticalOrderQueue& queue,
    Command& command, const sim::OrderAdmissionValidator& validator) {
    if (command.receipt) return *command.receipt;
    const auto registered = queue.useReplaySource(command.envelope.sourceId);
    if (!registered) return std::unexpected(registered.error());
    auto result = queue.submit(command.envelope, validator);
    if (result) command.receipt = *result;
    return result;
}
}

void begin(std::string_view mission, std::uint32_t seed) {
    session = Session{};
    const auto record = gate::str<"MC2_COMMAND_REPLAY_RECORD">();
    const auto play = gate::str<"MC2_COMMAND_REPLAY_PLAY">();
    if (record.empty() && play.empty()) return;
    if (!record.empty() && !play.empty()) throw std::runtime_error("choose replay record or play");
    const auto content = gate::str<"MC2_REPLAY_CONTENT">();
    if (content.empty()) throw std::runtime_error("replay requires mission/mod fingerprint (tools/command_replay.py)");
    if (!record.empty()) {
        session.record.open(record, std::ios::trunc);
        if (!session.record) throw std::runtime_error("cannot open replay recorder");
        session.hashEvery = static_cast<std::uint64_t>(gate::get<"MC2_COMMAND_REPLAY_HASH_EVERY">());
        session.version = gate::get<"MC2_COMMAND_REPLAY_TICKS">() > 0 && session.hashEvery == 1 ? 3 : 4;
        std::ostringstream header;
        header << "MC2REPLAY " << session.version << ' ' << std::quoted(std::string(mission)) << ' ' << seed << ' '
               << mc2GetSimRngState() << ' ' << mc2_anim_rng::state() << ' ' << std::quoted(content)
               << ' ' << MC2_SIM_CODE_HASH << '\n';
        put(header.str(), true);
        return;
    }
    std::ifstream file(play); // path-audit: loose-only (explicit replay artifact, outside the content VFS)
    std::string magic, recordedMission, recordedContent, recordedSimCode;
    unsigned version = 0;
    std::uint32_t recordedSeed = 0, initialSim = 0, initialAnim = 0;
    std::string line;
    std::getline(file, line);
    std::istringstream header(line);
    header >> magic >> version;
    if (magic == "MC2REPLAY" && version != 3 && version != 4)
        throw std::runtime_error("unsupported replay format version " + std::to_string(version) + "; expected 3 or 4");
    const bool v4 = version == 4;
    session.version = version;
    header >> std::quoted(recordedMission) >> recordedSeed >> initialSim >> initialAnim
           >> std::quoted(recordedContent) >> recordedSimCode;
    if (header && recordedSimCode != MC2_SIM_CODE_HASH)
        throw std::runtime_error("replay simulation-code fingerprint mismatch");
    if (!header || magic != "MC2REPLAY" || recordedMission != mission || recordedSeed != seed ||
        initialSim != mc2GetSimRngState() || initialAnim != mc2_anim_rng::state() || recordedContent != content)
        throw std::runtime_error("replay mission, RNG or content fingerprint mismatch");
    bool ended = false, sawBody = false;
    std::size_t total = line.size() + 1, commandsAtCheckpoint = 0;
    std::vector<std::uint64_t> pilotSinceCheckpoint;
    while (std::getline(file, line)) {
        if (v4) {
            // A last line without its line end is a write the crash cut off.
            if (file.eof()) break;
            total += line.size() + 1;
            if (line.size() > maxV4Line || total > maxV4Bytes) throw std::runtime_error("replay recording too large");
        }
        if (ended) throw std::runtime_error("data after replay footer");
        std::istringstream row(line);
        char kind = 0;
        row >> kind;
        if (kind != 'M') sawBody = true;
        if (kind == 'M' && v4) {
            std::string key, text;
            row >> key;
            if (!row || sawBody) throw std::runtime_error("invalid replay metadata row");
            std::getline(row >> std::ws, text);
            session.meta.emplace_back(std::move(key), std::move(text));
        } else if (kind == 'C') {
            Command command;
            std::string bytes;
            row >> command.admitted >> bytes;
            if (!row) throw std::runtime_error("truncated replay command");
            command.envelope = decode(bytes);
            session.commands.push_back(std::move(command));
        } else if (kind == 'P') {
            std::uint64_t tick = 0;
            std::string payload;
            row >> tick;
            std::getline(row >> std::ws, payload);
            if (!row && payload.empty()) throw std::runtime_error("truncated pilot journal row");
            session.pilotRows[tick] = payload;
            pilotSinceCheckpoint.push_back(tick);
        } else if (kind == 'H') {
            Checkpoint checkpoint{};
            row >> checkpoint.tick >> std::hex;
            for (auto& value : checkpoint.values) row >> value;
            const bool order = session.checkpoints.empty() ||
                (v4 ? checkpoint.tick > session.checkpoints.back().tick : checkpoint.tick == session.checkpoints.back().tick + 1);
            if (!row || !order) throw std::runtime_error("missing replay checkpoint");
            session.checkpoints.push_back(checkpoint);
            commandsAtCheckpoint = session.commands.size();
            pilotSinceCheckpoint.clear();
        } else if (kind == 'U' && v4) {
            Session::Mark mark;
            row >> mark.step >> mark.what;
            if (!row) throw std::runtime_error("truncated replay unrecorded row");
            if (!session.firstMark) session.firstMark = std::move(mark);
        } else if (kind == 'E') {
            std::size_t commands = 0, checkpoints = 0;
            row >> commands >> checkpoints;
            if (!row || commands != session.commands.size() || checkpoints != session.checkpoints.size())
                throw std::runtime_error("replay footer count mismatch");
            ended = true;
        } else throw std::runtime_error("invalid replay record");
    }
    if (file.bad()) throw std::runtime_error("replay read error");
    if (v4 && !ended && !session.checkpoints.empty()) {
        // Stop at the last whole checkpoint: nothing after it is applied.
        session.commands.resize(commandsAtCheckpoint);
        for (auto tick : pilotSinceCheckpoint) session.pilotRows.erase(tick);
        session.truncated = true;
        ended = true;
    }
    if (!ended || session.checkpoints.empty()) throw std::runtime_error("incomplete replay recording");
    session.playback = true;
}
bool active() { return !session.complete && (session.playback || session.record.is_open()); }
bool playing() { return session.playback && !session.complete; }
bool complete() { return session.complete; }
bool failed() { return session.failed; }
bool inexact() { return session.inexact; }
void failRecording(std::string_view reason) {
    if (!session.record.is_open() || session.failed) return;
    session.failed = true;
    std::fprintf(stderr, "[COMMAND_REPLAY] record_failed reason=%.*s\n",
        static_cast<int>(reason.size()), reason.data());
    std::fflush(stderr);
}

std::expected<sim::OrderReceipt, sim::OrderError> submit(sim::TacticalOrderQueue& queue,
    sim::OrderEnvelope envelope, const sim::OrderAdmissionValidator& validator) {
    if (playing()) {
        for (auto& command : session.commands)
            if (command.envelope.sourceId == envelope.sourceId && command.envelope.sequence == envelope.sequence)
                return install(queue, command, validator);
        return std::unexpected(sim::OrderError::Permission);
    }
    session.lastStep = queue.executingTick().value_or(queue.completedTick());
    const auto result = queue.submitNext(envelope, validator);
    if (result && session.record.is_open()) {
        envelope.applyTick = result->applyTick;
        put("C " + std::to_string(queue.executingTick().value_or(queue.completedTick())) + ' ' + encode(envelope) + '\n', false);
        ++session.recordedCommands;
    }
    return result;
}
void journalPilot(std::uint64_t tick, std::string_view payload) {
    if (!session.record.is_open() || session.failed) return;
    put("P " + std::to_string(tick) + ' ' + std::string(payload) + '\n', false);
}
std::optional<std::string> pilotPlayback(std::uint64_t tick) {
    const auto row = session.pilotRows.find(tick);
    if (row == session.pilotRows.end()) return std::nullopt;
    const auto& [recordedTick, payload] = *row;
    return payload;
}
void unrecorded(std::string_view what) {
    if (!session.record.is_open() || session.failed || session.complete) return;
    auto found = std::ranges::find(session.unrecordedCounts, what, &std::pair<std::string, std::size_t>::first);
    if (found != session.unrecordedCounts.end()) { ++found->second; return; }
    session.unrecordedCounts.emplace_back(std::string(what), 1);
    // A version 3 file has no row kind for it; the end line still counts it.
    if (session.version >= 4)
        put("U " + std::to_string(session.lastStep) + ' ' + std::string(what) + '\n', false);
}
void pump(sim::TacticalOrderQueue& queue, const sim::OrderAdmissionValidator& validator) {
    session.lastStep = queue.executingTick().value_or(queue.completedTick());
    if (!playing()) return;
    for (auto& command : session.commands) {
        if (command.receipt || command.admitted > queue.completedTick()) continue;
        if (!install(queue, command, validator)) throw std::runtime_error("replay command admission failed");
    }
}
void hashes(std::uint64_t tick, const std::array<std::uint64_t, 5>& values) {
    if (session.failed) return;
    session.lastTick = tick;
    session.lastStep = tick;
    if (session.record.is_open()) {
        std::ostringstream row;
        row << "H " << std::dec << tick << std::hex;
        for (auto value : values) row << ' ' << value;
        row << '\n';
        put(row.str(), true);
        ++session.recordedHashes;
        if (session.failed) return;
        // Zero means until the mission ends; a sparse file counts steps, not rows.
        const auto limit = static_cast<std::uint64_t>(gate::get<"MC2_COMMAND_REPLAY_TICKS">());
        if (limit > 0 && (session.version < 4 ? session.recordedHashes >= limit : tick >= limit)) finishRecording();
    }
    if (!playing() || session.failed || session.complete) return;
    const auto& expected = session.checkpoints[session.nextHash];
    if (tick != expected.tick) {
        reportClock(expected.tick, tick);
        return;
    }
    for (std::size_t i = 0; i < values.size(); ++i) if (values[i] != expected.values[i]) {
        if (session.firstMark && tick > session.firstMark->step) {
            // An action the file cannot repeat came first: the difference proves nothing about the code.
            session.inexact = true;
            session.complete = true;
            std::fprintf(stderr, "[REPLAY_INEXACT v1] tick=%llu after=%s at=%llu\n", static_cast<unsigned long long>(tick),
                session.firstMark->what.c_str(), static_cast<unsigned long long>(session.firstMark->step));
            std::fflush(stderr);
            return;
        }
        session.failed = true;
        std::fprintf(stderr, "[REPLAY_DIVERGED v1] tick=%llu subsystem=%s expected=%016llx actual=%016llx\n",
            static_cast<unsigned long long>(tick), names[i], static_cast<unsigned long long>(expected.values[i]),
            static_cast<unsigned long long>(values[i]));
        std::fflush(stderr);
        return;
    }
    if (++session.nextHash == session.checkpoints.size()) {
        session.complete = true;
        const auto exactUntil = session.firstMark ? std::to_string(session.firstMark->step) : std::string("end");
        std::fprintf(stderr, "[REPLAY_COMPLETE v1] tick=%llu commands=%zu checkpoints=%zu end=%s exact_until=%s\n",
            static_cast<unsigned long long>(tick), session.commands.size(), session.checkpoints.size(),
            session.truncated ? "truncated" : "footer", exactUntil.c_str());
        std::fflush(stderr);
    }
}
bool wantsHashes(std::uint64_t tick) {
    if (!active()) return false;
    if (session.version < 4) return true;
    if (session.record.is_open()) return session.hashEvery <= 1 || tick % session.hashEvery == 0;
    if (session.failed) return false;
    const auto expected = session.checkpoints[session.nextHash].tick;
    if (tick > expected) {   // the step went by with no hash: the clock is off, whatever the movers do
        reportClock(expected, tick);
        return false;
    }
    return tick == expected;
}
void end() {
    if (!session.record.is_open()) return;
    if (session.failed) session.record.close();
    else finishRecording();
}
bool endedTruncated() { return session.truncated; }
}

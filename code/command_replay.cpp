#include "command_replay.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "Gates/own/MC2_REPLAY_KEEP.h"
#include "appearance_rng.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iterator>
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
    std::filesystem::path path;   // the battle recorder's file
    bool automatic = false;   // the battle recorder: no tick limit, the file is kept by count
    std::string start;        // the playing file's start row
};
Session session;
Identity identity;
// The crash module keeps the name until it is cleared, so every way a recording ends (footer, failure, a new mission) clears it.
bool battleNoted = false;
void noteBattle(std::string_view name) {
    if (!identity.note) return;
    battleNoted = !name.empty();
    identity.note("battle_file", name);
}
void clearBattleNote() {
    if (battleNoted) noteBattle({});
}
// A path, a drive or a line break in a header value would carry the player's folders into a file that is shared.
void checkMetaText(std::string_view key, std::string_view text) {
    bool bad = text.find_first_of("/\\\r\n") != std::string_view::npos;
    for (std::size_t colon = text.find(':'); !bad && colon != std::string_view::npos; colon = text.find(':', colon + 1))
        bad = colon + 1 < text.size() && (text[colon + 1] == '\\' || text[colon + 1] == '/');
    if (bad) throw std::logic_error("replay header value for " + std::string(key) + " holds a path or a line break");
}
std::string head12(std::string_view text) { return std::string(text.substr(0, 12)); }
[[noreturn]] void notComparable(std::string_view key, std::string_view recorded, std::string_view here) {
    throw std::runtime_error("replay not comparable: " + std::string(key) + " recorded=" + std::string(recorded) +
        " here=" + std::string(here));
}
constexpr std::array metaKeys{"release", "commit", "rules", "family", "settings", "match", "start"};
bool numbered(const std::filesystem::path& file, unsigned& number) {
    const auto name = file.filename().string();
    constexpr std::string_view head = "battle-", tail = ".mc2replay";
    if (!name.starts_with(head) || !name.ends_with(tail) || name.size() <= head.size() + tail.size()) return false;
    const auto digits = std::string_view(name).substr(head.size(), name.size() - head.size() - tail.size());
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    return ec == std::errc{} && end == digits.data() + digits.size();
}
// Opens battle-<k>.mc2replay for the lowest free k; the open itself refuses a name another game took a moment ago.
// A name that did not exist and still cannot be opened is a folder problem: that is the error, not a reason to try 100000 more.
std::filesystem::path reserveBattleFile(const std::filesystem::path& directory, std::ofstream& out) {
    for (unsigned k = 1; k < 1000; ++k) {   // the keep gate is at most 20: a folder with a thousand battles is not ours
        const auto file = directory / ("battle-" + std::to_string(k) + ".mc2replay");
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) continue;
#ifdef __cpp_lib_ios_noreplace
        out.open(file, std::ios::out | std::ios::noreplace);
#else
        out.open(file, std::ios::trunc);
#endif
        if (out) return file;
        out.clear();
        if (!std::filesystem::exists(file, ec)) throw std::runtime_error("cannot create " + file.string());
    }
    throw std::runtime_error("no free battle file number");
}
// This game's own list of the battle files it wrote: "<name> <hash of the file's first line>". A file a player copied in, even
// one the same recorder wrote on another PC, is not on the list (its header differs), so it is never rotated away.
std::string firstLine(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);   // path-audit: loose-only (the player's own replay folder)
    std::string line;
    std::getline(in, line);
    return line;
}
std::string lineHash(std::string_view line) {
    std::uint64_t hash = 14695981039346656037ull;   // FNV-1a: the same value in every build, unlike std::hash
    for (unsigned char c : line) hash = (hash ^ c) * 1099511628211ull;
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(hash));
    return text;
}
// The list lives beside the replays folder, not in it: whoever copies battle files in (or a whole replays folder, list and all)
// brings nothing that this game would take for its own record.
std::filesystem::path ownershipList(const std::filesystem::path& directory) {
    return directory.parent_path() / "battle-recorder.own";
}
// A line is written when a recording is closed: "<name> <first-line hash> <last write time>". The header alone says "this
// mission on this build", which every PC writes alike, so the time ties the entry to the one file this game closed: a copy
// has another time. The name's entries go when the name is taken again or its file is deleted.
std::string readList(const std::filesystem::path& directory) {
    std::ifstream in(ownershipList(directory), std::ios::binary);   // path-audit: loose-only (the player's own replay folder)
    return std::string(std::istreambuf_iterator<char>(in), {});
}
void writeList(const std::filesystem::path& directory, const std::string& text) {
    std::ofstream out(ownershipList(directory), std::ios::trunc | std::ios::binary);   // binary: a line ends in \n alone
    out << text;
    out.flush();
    if (!out) throw std::runtime_error("cannot write the battle list");
}
std::string withoutName(const std::string& list, std::string_view name) {
    std::string kept;
    for (std::size_t at = 0; at < list.size();) {
        const auto end = list.find('\n', at);
        if (end == std::string::npos) break;   // a part-written line is dropped
        const auto line = std::string_view(list).substr(at, end - at + 1);
        if (!line.starts_with(std::string(name) + ' ')) kept += line;
        at = end + 1;
    }
    return kept;
}
std::string closedEntry(const std::filesystem::path& file) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(file, ec).time_since_epoch().count();
    if (ec) return {};
    return file.filename().string() + ' ' + lineHash(firstLine(file)) + ' ' + std::to_string(static_cast<long long>(time)) + '\n';
}
// Taking a name: what the list says about an earlier file of that name is no longer true.
void forgetOwnership(const std::filesystem::path& directory, const std::filesystem::path& file) {
    const auto list = readList(directory);
    writeList(directory, withoutName(list, file.filename().string()));   // also proves the list can be written
}
void recordClosed(const std::filesystem::path& file) {
    const auto entry = closedEntry(file);
    if (entry.empty()) return;
    std::ofstream list(ownershipList(file.parent_path()), std::ios::app | std::ios::binary);
    list << entry;
}
// Only what this recorder wrote and closed: on the list with this first line and write time, and ending in the footer. A file
// with no footer may be a game still running (a paused mission writes nothing), so it stays however old it is.
bool ownedAndClosed(const std::filesystem::path& file, const std::string& list) {
    const auto entry = closedEntry(file);
    if (entry.empty() || (list.find('\n' + entry) == std::string::npos && !list.starts_with(entry))) return false;
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) return false;
    std::ifstream in(file, std::ios::binary);   // path-audit: loose-only (the player's own replay folder)
    std::string tail(64, '\0');
    in.seekg(size > tail.size() ? static_cast<std::streamoff>(size - tail.size()) : 0);
    in.read(tail.data(), static_cast<std::streamsize>(tail.size()));
    tail.resize(static_cast<std::size_t>(in.gcount()));
    return tail.rfind("\nE ") != std::string::npos && tail.back() == '\n';
}
// After the new header is on disk: the oldest closed battle files beyond `keep` (the new one counts) go. Other files stay.
void rotateBattleFiles(const std::filesystem::path& directory, const std::filesystem::path& current, unsigned keep) {
    std::vector<std::pair<std::size_t, std::filesystem::path>> old;   // the place in the list: the order they were closed in
    std::error_code ec;
    const auto list = readList(directory);
    for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
        unsigned number = 0;
        if (it->path() == current || !it->is_regular_file(ec) || !numbered(it->path(), number)) continue;
        if (!ownedAndClosed(it->path(), list)) continue;
        const auto at = list.find(it->path().filename().string() + ' ');
        old.emplace_back(at, it->path());
    }
    std::ranges::sort(old);
    std::string kept = list;
    for (std::size_t i = 0; i + (keep - 1) < old.size(); ++i)
        if (std::filesystem::remove(old[i].second, ec)) kept = withoutName(kept, old[i].second.filename().string());
    try {
        if (kept != list) writeList(directory, kept);
    } catch (const std::exception&) {}   // stale lines are harmless: a name taken again forgets them
}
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
    if (session.automatic) recordClosed(session.path);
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

void setIdentity(Identity value) { identity = std::move(value); }

bool blocksFixtureMutation(std::string_view command, bool recording) {
    const VerbRow* row = findVerb(command);
    const bool mutates = recording && !(row && row->recordable);
    if (mutates && session.automatic) {
        unrecorded("fixture");
        return false;
    }
    return mutates;
}

namespace {
// One line, the content digest of the files this game would play with (the tool's value wins when given).
std::string contentText(bool& fromEngine) {
    auto given = std::string(gate::str<"MC2_REPLAY_CONTENT">());
    fromEngine = given.empty();
    if (!fromEngine) return given;
    if (!identity.content) throw std::runtime_error("replay requires mission/mod fingerprint (tools/command_replay.py)");
    return identity.content();
}
std::vector<std::pair<std::string, std::string>> hereRows() {
    return identity.rows ? identity.rows() : std::vector<std::pair<std::string, std::string>>{};
}
void openRecording(const std::filesystem::path& file, bool explicitFile, std::string_view mission, std::uint32_t seed,
                   std::string_view start, unsigned keep) {
    bool engineContent = false;
    const auto content = contentText(engineContent);
    std::filesystem::path opened = file;
    // A setup that fails after the file was reserved must not leave an empty battle file behind at every mission start.
    struct Drop {
        std::filesystem::path path;
        bool armed = false;
        ~Drop() {
            if (!armed) return;
            session.record.close();
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    } drop;
    if (explicitFile) {
        session.record.open(file, std::ios::trunc);
        if (!session.record) throw std::runtime_error("cannot open replay recorder");
        session.hashEvery = static_cast<std::uint64_t>(gate::get<"MC2_COMMAND_REPLAY_HASH_EVERY">());
        // The engine's own digest has no version 3 reader: that file is the tool's.
        session.version = !engineContent && gate::get<"MC2_COMMAND_REPLAY_TICKS">() > 0 && session.hashEvery == 1 ? 3 : 4;
    } else {
        std::error_code ec;
        std::filesystem::create_directories(file, ec);
        opened = reserveBattleFile(file, session.record);
        drop.path = opened;   // not a brace assignment: its temporary would run the destructor and delete the file
        drop.armed = true;
        // No list, no automatic recording: the file could never be told from a player's own.
        forgetOwnership(file, opened);
        session.path = opened;
        session.hashEvery = 30;   // one hash row per second of the 30 Hz step: a battle is long, the file stays small
        session.version = 4;
        session.automatic = true;
    }
    std::ostringstream header;
    header << "MC2REPLAY " << session.version << ' ' << std::quoted(std::string(mission)) << ' ' << seed << ' '
           << mc2GetSimRngState() << ' ' << mc2_anim_rng::state() << ' ' << std::quoted(content)
           << ' ' << MC2_SIM_CODE_HASH << '\n';
    std::string rows;
    if (session.version >= 4 && identity.rows) {
        auto here = hereRows();
        here.emplace_back("start", std::string(start));
        for (const auto& [key, text] : here) {
            checkMetaText(key, text);
            rows += "M " + key + ' ' + text + '\n';
        }
    }
    put(header.str() + rows, true);
    if (session.failed || !session.record) throw std::runtime_error("cannot write replay header");
    drop.armed = false;
    if (!explicitFile) rotateBattleFiles(file, opened, keep);
}
}

void begin(std::string_view mission, std::uint32_t seed, std::string_view start, bool automatic) {
    clearBattleNote();
    session = Session{};
    const auto record = gate::str<"MC2_COMMAND_REPLAY_RECORD">();
    const auto play = gate::str<"MC2_COMMAND_REPLAY_PLAY">();
    const auto keep = static_cast<unsigned>(gate::get<"MC2_REPLAY_KEEP">());
    if (record.empty() && play.empty()) {
        if (!automatic || keep == 0) return;
        // A battle nobody asked to record: no failure here may stop the mission.
        try {
            if (!identity.directory) throw std::runtime_error("no user folder");
            openRecording(identity.directory(), false, mission, seed, start, keep);
            noteBattle("replays/" + session.path.filename().string());
        } catch (const std::exception& error) {
            session = Session{};
            std::fprintf(stderr, "[REPLAY_KEEP v1] not recording: %s\n", error.what());
            std::fflush(stderr);
        }
        return;
    }
    if (!record.empty() && !play.empty()) throw std::runtime_error("choose replay record or play");
    if (!record.empty()) {
        openRecording(std::filesystem::path(std::string(record)), true, mission, seed, start, keep);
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
    if (header && recordedSimCode != MC2_SIM_CODE_HASH) {
        if (v4) notComparable("source", head12(recordedSimCode), head12(MC2_SIM_CODE_HASH));
        throw std::runtime_error("replay simulation-code fingerprint mismatch");
    }
    // The engine's digest reads every simulation file: only a well-formed file of this game gets that far.
    [[maybe_unused]] bool engineContent = false;
    std::string content;
    if (header && magic == "MC2REPLAY") content = contentText(engineContent);
    if (v4 && header && recordedContent != content) notComparable("content", head12(recordedContent), head12(content));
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
    if (v4 && identity.rows) {
        // Before any order is admitted: what the file says it was made with against what this game is. release and commit
        // are shown, never compared; the first difference of the rest is the one named.
        const auto find = [](std::string_view key) {
            std::optional<std::string> value;
            for (const auto& [name, text] : session.meta) if (name == key) {
                if (value) throw std::runtime_error("replay metadata repeated: " + std::string(key));
                value = text;
            }
            if (!value) throw std::runtime_error("replay metadata missing: " + std::string(key));
            return *value;
        };
        std::array<std::string, metaKeys.size()> recorded;
        for (std::size_t i = 0; i < metaKeys.size(); ++i) recorded[i] = find(metaKeys[i]);
        const auto here = hereRows();
        for (std::size_t i = 2; i < 6; ++i) {   // rules, family, settings, match
            const auto mine = std::ranges::find(here, metaKeys[i], &std::pair<std::string, std::string>::first);
            const std::string text = mine == here.end() ? std::string() : mine->second;
            if (recorded[i] != text) notComparable(metaKeys[i], recorded[i], text);
        }
        session.start = recorded[6];
    }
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
    clearBattleNote();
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
        const auto limit = session.automatic ? 0 : static_cast<std::uint64_t>(gate::get<"MC2_COMMAND_REPLAY_TICKS">());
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
        std::fprintf(stderr, "[REPLAY_COMPLETE v1] tick=%llu commands=%zu checkpoints=%zu end=%s exact_until=%s%s\n",
            static_cast<unsigned long long>(tick), session.commands.size(), session.checkpoints.size(),
            session.truncated ? "truncated" : "footer", exactUntil.c_str(),
            session.start == "unknown-company" ? " start=unknown-company" : "");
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
    clearBattleNote();
}
bool endedTruncated() { return session.truncated; }
}

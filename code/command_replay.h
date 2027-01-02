#pragma once
#include "control_verbs.h"
#include "tactical_order_queue.h"
#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>
#include <string>
#include <string_view>

namespace mc2::replay {
// Fail closed: a verb without a row, or a row not marked recordable, must be audited before recording can use it. A battle
// nobody asked to record never refuses a verb: the recording notes it as unrecorded and the game goes on.
bool blocksFixtureMutation(std::string_view command, bool recording);
// What the recorder asks of the game; the engine sets it once before a mission starts, so this file needs no engine code.
struct Identity {
    std::function<std::string()> content;   // hex digest of the simulation files; throws std::runtime_error
    // Header rows in the order written: release, commit, rules, family, settings, match. `start` is the caller's.
    std::function<std::vector<std::pair<std::string, std::string>>()> rows;
    std::function<std::filesystem::path()> directory;   // the folder of the automatic recordings
    // Where the crash module hears which battle file is open: ("battle_file", "replays/battle-<k>.mc2replay"), cleared with "".
    std::function<void(std::string_view, std::string_view)> note;
};
void setIdentity(Identity identity);
// start: "mission" when the mission was started by a driver that repeats it, else "unknown-company".
// automatic: false while a match runs; the battle recorder (MC2_REPLAY_KEEP) only starts when it is true.
void begin(std::string_view mission, std::uint32_t seed, std::string_view start = "unknown-company", bool automatic = true);
bool active();
bool playing();
bool complete();
bool failed();
void failRecording(std::string_view reason);
// A playback that differs after the first unrecorded action is inexact, not diverged.
bool inexact();
// An action the recording cannot repeat (one word, see the callers): while recording, the first call of each word writes
// "U <step> <what>" and every call is counted; while playing or idle nothing happens.
void unrecorded(std::string_view what);
// "word:count,..." of the calls so far, "none" when there was none (the end line of a recording).
std::string unrecordedSummary();
std::expected<sim::OrderReceipt, sim::OrderError> submit(sim::TacticalOrderQueue&,
    sim::OrderEnvelope, const sim::OrderAdmissionValidator&);
void pump(sim::TacticalOrderQueue&, const sim::OrderAdmissionValidator&);
// Pilot-mode input journal ("P <tick> <payload>" rows): the per-tick input the sim consumed, written while recording and
// read back while playing. A tick with no row had idle input.
void journalPilot(std::uint64_t tick, std::string_view payload);
std::optional<std::string> pilotPlayback(std::uint64_t tick);
void hashes(std::uint64_t tick, const std::array<std::uint64_t, 5>& values);
// Whether this step carries a hash row; a step without one costs the caller nothing. While playing a sparse file it also
// reports a checkpoint step that went by unhashed as a clock divergence, so call it on every step.
bool wantsHashes(std::uint64_t tick);
// Writes the footer and closes an open recording (the mission ended); nothing when none is open or it failed.
void end();
// True when the playing file had no footer and stops at its last whole checkpoint.
bool endedTruncated();
}

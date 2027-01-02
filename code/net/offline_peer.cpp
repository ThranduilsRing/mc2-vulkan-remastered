#include "offline_peer.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <sstream>

namespace mc2::net {
OfflinePeer::OfflinePeer(std::uint32_t localSeat, sim::Tick delay, Identity peer, const owner::Seats* seats)
    : other_(1u - localSeat, delay, seats), delay_(delay), peer_(std::move(peer)) {}
void OfflinePeer::answer(const StateHash& hash) {
    if (!other_.ready()) { other_.stop("offline seat is not in step"); return; }
    other_.beginTick();
    other_.finishTick(hash);
}
namespace {
constexpr std::array partNames{"movers", "objects", "abl", "animation", "rng"};   // the order of StateHash, as REPLAY_DIVERGED names them
struct Rows {
    std::vector<std::array<std::string, 5>> hashes;
    std::string end;          // "<step> <outcome>"
    std::string fault;
};
bool hexToken(const std::string& text) {
    return !text.empty() && text.size() <= 16 && std::ranges::all_of(text, [](unsigned char c) { return std::isxdigit(c) != 0; });
}
Rows readRows(std::istream& in) {
    Rows rows;
    std::string line;
    bool agreed = false;
    while (std::getline(in, line)) {
        const bool terminated = !in.eof();   // the last line of a cut file has no newline
        std::istringstream row(line);
        std::string kind;
        row >> kind;
        // A stop, a desync or a refused order means the run did not play what the orders said: its hashes prove nothing.
        if (kind == "STOP" || kind == "R" || kind == "FORCE_DESYNC" || kind.starts_with("[MP_DESYNC")) { rows.fault = "the run recorded " + kind; return rows; }
        if (kind == "H") {
            unsigned long long tick = 0;
            std::array<std::string, 5> values;
            bool good = static_cast<bool>(row >> tick);
            for (auto& value : values) good = good && static_cast<bool>(row >> value) && hexToken(value);
            std::string rest;
            if (!good || (row >> rest) || tick != rows.hashes.size() + 1 || !rows.end.empty()) { rows.fault = "malformed, non-contiguous or late H row"; return rows; }
            rows.hashes.push_back(values);
        } else if (kind == "T") {
            unsigned long long tick = 0;
            std::string outcome, rest;
            if (!(row >> tick >> outcome) || (row >> rest) || !rows.end.empty() || tick != rows.hashes.size() ||
                (outcome != "Won" && outcome != "Lost" && outcome != "Draw")) { rows.fault = "malformed T row"; return rows; }
            rows.end = std::to_string(tick) + ' ' + outcome;
        } else if (kind == "END") {
            std::string agreedText, linkText, waitText, rest;
            row >> agreedText >> linkText >> waitText;
            // Every field whole and the row ended: a row cut inside its last number is still digits, only the newline is missing.
            agreed = terminated && !rows.end.empty() && agreedText == "agreed=1" && linkText == "link=open" && waitText.starts_with("wait_ms=") &&
                waitText.size() > 8 && std::ranges::all_of(waitText.substr(8), [](unsigned char c) { return std::isdigit(c) != 0; }) && !(row >> rest);
            if (!agreed) { rows.fault = "the end was not agreed by both seats"; return rows; }
        }
    }
    if (rows.hashes.empty()) rows.fault = "no H rows";
    else if (rows.end.empty()) rows.fault = "no T row (the run did not end)";
    else if (!agreed) rows.fault = "no agreed END row (the trace is cut)";
    return rows;
}
}
std::string compareFixtureTraces(std::istream& first, std::istream& second) {
    const auto a = readRows(first), b = readRows(second);
    for (const auto* rows : {&a, &b})
        if (!rows->fault.empty()) return std::string("[COOP_FIXTURE v1] unusable trace=") + (rows == &a ? "first" : "second") + " reason=" + rows->fault;
    const auto common = std::min(a.hashes.size(), b.hashes.size());
    for (std::size_t step = 0; step < common; ++step)
        for (std::size_t part = 0; part < partNames.size(); ++part)
            if (a.hashes[step][part] != b.hashes[step][part])
                return "[COOP_FIXTURE v1] first_difference step=" + std::to_string(step + 1) + " part=" + partNames[part];
    if (a.hashes.size() != b.hashes.size())
        return "[COOP_FIXTURE v1] first_difference step=" + std::to_string(common + 1) + " part=clock";
    if (a.end != b.end)
        return "[COOP_FIXTURE v1] first_difference step=" + std::to_string(common) + " part=outcome";
    const auto space = a.end.find(' ');
    return "[COOP_FIXTURE v1] equal steps=" + std::to_string(common) + " end_step=" + a.end.substr(0, space) + " outcome=" + a.end.substr(space + 1);
}
}

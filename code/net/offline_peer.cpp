#include "offline_peer.h"
#include <algorithm>
#include <array>
#include <sstream>

namespace mc2::net {
OfflinePeer::OfflinePeer(std::uint32_t localSeat, sim::Tick delay, Identity peer)
    : other_(1u - localSeat, delay), delay_(delay), peer_(std::move(peer)) {}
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
Rows readRows(std::istream& in) {
    Rows rows;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        std::string kind;
        row >> kind;
        if (kind == "H") {
            unsigned long long tick = 0;
            std::array<std::string, 5> values;
            bool good = static_cast<bool>(row >> tick);
            for (auto& value : values) good = good && static_cast<bool>(row >> value);
            std::string rest;
            if (!good || (row >> rest) || tick != rows.hashes.size() + 1) { rows.fault = "malformed or non-contiguous H row"; return rows; }
            rows.hashes.push_back(values);
        } else if (kind == "T") {
            std::string tick, outcome, rest;
            if (!(row >> tick >> outcome) || (row >> rest) || !rows.end.empty()) { rows.fault = "malformed T row"; return rows; }
            rows.end = tick + ' ' + outcome;
        }
    }
    if (rows.hashes.empty()) rows.fault = "no H rows";
    else if (rows.end.empty()) rows.fault = "no T row (the run did not end)";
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

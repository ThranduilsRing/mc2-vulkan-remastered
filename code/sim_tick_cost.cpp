#include "sim_tick_cost.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>
#include "mc2fmt.h"

void mc2::diagnostic::TickCost::begin() {
    if (enabled_ && !running_) {
        started_ = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        running_ = true;
    }
}
void mc2::diagnostic::TickCost::end() {
    if (!running_) return;
    const auto now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
    milliseconds_ += static_cast<double>(now - started_) / 1000000.0;
    running_ = false;
}
mc2::diagnostic::TickCost::~TickCost() {
    if (!enabled_) return;
    end();
    static std::vector<double> samples;
    samples.push_back(milliseconds_);
    if (samples.size() < 180) return;
    double total = 0;
    for (auto value : samples) total += value;
    std::sort(samples.begin(), samples.end());
    mc2::fmt::print_out("[SIM_TICK_COST v1] ticks={:d} avg_ms={:.4f} p95_ms={:.4f} p99_ms={:.4f} max_ms={:.4f}\n",
        mc2::fmt::as_size(samples.size()), total / samples.size(), samples[samples.size() * 95 / 100],
        samples[samples.size() * 99 / 100], samples.back());
    std::fflush(stdout);
    samples.clear();
}

namespace mc2::diagnostic {
namespace {
constexpr int kSimPhases = static_cast<int>(SimPhase::Count);
const char* const kSimPhaseNames[kSimPhases] = {
    "timers", "pathmgr", "tickprep", "terrain_objs", "mech_walk", "mech_pose_flush", "vehicle_walk", "brain_commit",
    "other_fx", "vtol", "sensors", "collisions", "mission_brain", "render_snapshots", "trailer"};
std::uint64_t g_phaseNs[kSimPhases], g_phaseMax[kSimPhases], g_tickNs[kSimPhases];
int g_phaseTicks = 0;
}
bool g_simPhasesOn = false;
std::uint64_t simPhaseNowNs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
void simPhaseAdd(SimPhase phase, std::uint64_t ns) { g_tickNs[static_cast<int>(phase)] += ns; }
void simPhaseTickEnd() {
    if (!g_simPhasesOn) return;
    for (int i = 0; i < kSimPhases; ++i) {
        g_phaseNs[i] += g_tickNs[i];
        if (g_tickNs[i] > g_phaseMax[i]) g_phaseMax[i] = g_tickNs[i];
        g_tickNs[i] = 0;
    }
    if (++g_phaseTicks < 120) return;
    char line[1024]; int off = 0;
    off += mc2::fmt::to_buf_n(line + off, sizeof(line) - off, "[SIM_PHASES v1] ticks={:d}", mc2::fmt::as_i32(g_phaseTicks));
    for (int i = 0; i < kSimPhases; ++i)
        off += mc2::fmt::to_buf_n(line + off, sizeof(line) - off, " {}={:.3f}/{:.3f}", mc2::fmt::safe(kSimPhaseNames[i]),
            static_cast<double>(g_phaseNs[i]) / 1.0e6 / g_phaseTicks, static_cast<double>(g_phaseMax[i]) / 1.0e6);
    mc2::fmt::print_err("{}\n", mc2::fmt::safe(line));
    std::fflush(stderr);
    for (int i = 0; i < kSimPhases; ++i) g_phaseNs[i] = g_phaseMax[i] = 0;
    g_phaseTicks = 0;
}
}

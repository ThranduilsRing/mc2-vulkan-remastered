#pragma once
#include <cstdint>

namespace mc2::diagnostic {
// Output-only instrumentation: timings never return to gameplay callers.
class TickCost {
    bool enabled_, running_ = false;
    std::uint64_t started_ = 0;
    double milliseconds_ = 0;
public:
    explicit TickCost(bool enabled) : enabled_(enabled) {}
    void begin();
    void end();
    ~TickCost();
};
}

namespace mc2::diagnostic {
// Per-phase wall time of one simulation tick (MC2_MISSION_SPLIT). Spans run on the sim worker; output only.
enum class SimPhase : int {
    Timers, PathMgr, TickPrep, TerrainObjs, MechWalk, MechPoseFlush, VehicleWalk, BrainCommit, OtherFx,
    Vtol, Sensors, Collisions, MissionBrain, RenderSnapshots, Trailer, Count
};
extern bool g_simPhasesOn;
void simPhaseAdd(SimPhase phase, std::uint64_t ns);
void simPhaseTickEnd();   // call once per tick; prints [SIM_PHASES v1] every 120 ticks
std::uint64_t simPhaseNowNs();
struct SimPhaseSpan {
    SimPhase phase; std::uint64_t t0;
    explicit SimPhaseSpan(SimPhase p) : phase(p), t0(g_simPhasesOn ? simPhaseNowNs() : 0) {}
    ~SimPhaseSpan() { if (g_simPhasesOn) simPhaseAdd(phase, simPhaseNowNs() - t0); }
};
}

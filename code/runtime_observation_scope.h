#pragma once
#include <cstdint>
#include <string_view>

// Host diagnostics only; simulation sees no GameOS or clock implementation.
namespace mc2::observation {
void observeFrame(bool active);
// Runtime-bridge sim control (pause/resume/step/set_speed). Inert unless a bridge client sent a command.
bool bridgePaused();
// The one place that decides whether a bridge pause holds the tick clock: never in a multiplayer game,
// where the lockstep clock must keep its banked time or this peer falls behind.
inline bool bridgeHoldsClock(bool paused, bool netActive) { return paused && !netActive; }
int bridgeTakeSteps(int most);
bool bridgeTakeSpeed(float& speed);
void bridgeNoteTicks(int count);
class PhaseScope {
public:
    PhaseScope(unsigned index, std::string_view name);
    ~PhaseScope();
private:
    unsigned index_;
    std::string_view name_;
    uint64_t startNs_ = 0;
};
}

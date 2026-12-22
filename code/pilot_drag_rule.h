#pragma once

namespace mc2 {
// A null pilot is normal after the first frame of a drag. The automatic vehicle
// pilot is unavailable and shared by vehicles; it must never enter the roster.
template<class Pilot>
bool pilotMayLeaveMech(Pilot* pilot) {
    return !pilot || pilot->isAvailable();
}
template<class Pilot>
Pilot* pilotAfterRemoval(bool vehicle, Pilot* automatic) {
    return vehicle ? automatic : nullptr;
}
}

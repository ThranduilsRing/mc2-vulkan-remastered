#pragma once

namespace mc2 {
// A null pilot is normal after the first frame of a drag. The automatic vehicle pilot is one object shared by all vehicles; it must never
// enter the roster. Asked by identity, not by isAvailable(): that is also false for a roster pilot whom the current purchase file does not
// name, and he must still go back to the list when another pilot takes his mech.
template<class Pilot>
bool pilotMayLeaveMech(const Pilot* pilot, const Pilot* automatic) {
    return !pilot || pilot != automatic;
}
template<class Pilot>
Pilot* pilotAfterRemoval(bool vehicle, Pilot* automatic) {
    return vehicle ? automatic : nullptr;
}
}

#pragma once

namespace mc2 {
// A null pilot is normal after the first frame of a drag. The automatic vehicle pilot is one object shared by all vehicles; it must never
// enter the roster. Asked by identity, not by isAvailable(): that is also false for a roster pilot whom the current purchase file does not
// name, and he must still go back to the list when another pilot takes his mech.
template<class Pilot>
bool pilotMayLeaveMech(const Pilot* pilot, const Pilot* automatic) {
    return !pilot || pilot != automatic;
}
// The pointer is on the open HIRE PILOTS panel (screen pixels): press, drag anchor and right click there belong to the panel, not to the screen below it.
inline bool onOpenPanel(bool open, float x, float y, float px, float py, float pw, float ph) {
    return open && x >= px && x < px + pw && y >= py && y < py + ph;
}
// Without a click the panel keeps only a right click or a drag that began on it; a pilot drag already running goes on to the screen (its ghost follows the pointer).
inline bool panelKeepsPointer(bool dragRunning, bool rightClick, bool leftDrag, bool onPanel) {
    return !dragRunning && (rightClick || leftDrag) && onPanel;
}
template<class Pilot>
Pilot* pilotAfterRemoval(bool vehicle, Pilot* automatic) {
    return vehicle ? automatic : nullptr;
}
}

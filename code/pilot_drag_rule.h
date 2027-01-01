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
// Who owns the running left press. The second press of a double click arrives as leftDoubleClick WITHOUT leftClick, anywhere on the screen: it is a new press too.
inline bool pressOwner(bool leftClick, bool leftDoubleClick, bool pointerOnPanel, bool before) {
    return leftClick || leftDoubleClick ? pointerOnPanel : before;
}
// Without a click the panel keeps only a right click on it or a drag that BEGAN on it; a drag that began elsewhere (a pilot drag, the list's scroll thumb) goes on to the screen.
inline bool panelKeepsPointer(bool rightClick, bool pointerOnPanel, bool leftDrag, bool anchorOnPanel) {
    return (rightClick && pointerOnPanel) || (leftDrag && anchorOnPanel);
}
template<class Pilot>
Pilot* pilotAfterRemoval(bool vehicle, Pilot* automatic) {
    return vehicle ? automatic : nullptr;
}
}

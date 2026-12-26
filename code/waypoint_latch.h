#pragma once

// ACCESS-04 slice 1: hold-to-toggle for the waypoint key (options.cfg WaypointToggle, default FALSE).
//
// Stock: waypoint mode is on while the waypoint key (Ctrl unless rebound) is held, and letting go of it sends the
// queued waypoints. With WaypointToggle on, a clean tap (key down and up with no click and no other key in between)
// turns waypoint mode on and leaves it on; the next clean tap turns it off and sends the waypoints exactly as the stock
// release does. Holding the key while clicking still works the stock way, so a player who holds is unaffected, and a
// Ctrl+key shortcut is never a clean tap. Pure state, no input reads: the mission interface feeds it once per frame
// (MissionInterfaceManager::update) and reads held()/released() through waypointDown()/waypointReleased().
namespace mc2::input {

// Keys that never spoil a clean tap: Shift/Ctrl/Alt and their left/right codes (Windows VK numbering, as gosEnum_KeyIndex).
constexpr bool isModifierKey(int key) {
    return (key >= 0x10 && key <= 0x12) || (key >= 0xA0 && key <= 0xA5);
}

class WaypointLatch {
public:
    // keyDown: the waypoint key is down this frame. otherInput: a click or a non-modifier key went down this frame.
    // toggleMode: the WaypointToggle option.
    void update(bool keyDown, bool otherInput, bool toggleMode) {
        released_ = false;
        if (!toggleMode) {
            // Turning the option off while latched ends waypoint mode the way a stock release would.
            released_ = latched_;
            latched_ = false;
            toggle_ = false;
            wasDown_ = keyDown;
            spoiled_ = false;
            if (released_) pending_ = true;
            return;
        }
        toggle_ = true;
        if (keyDown && !wasDown_) spoiled_ = false;   // a new press starts a candidate tap
        if (keyDown && otherInput) spoiled_ = true;   // used as a held modifier: not a tap
        if (!keyDown && wasDown_) {
            if (!spoiled_) {
                if (latched_) { latched_ = false; released_ = true; }   // second tap: off, send the waypoints
                else latched_ = true;                                   // first tap: on, nothing sent
            } else if (!latched_) {
                released_ = true;                                       // a stock hold-and-click: release sends
            }
        }
        wasDown_ = keyDown;
        if (released_) pending_ = true;
    }
    // New mission / mission reset: waypoint state is mission-scoped, so nothing latched or pending carries over.
    void reset() { *this = WaypointLatch(); }
    bool latched() const { return latched_; }     // waypoint mode stays on without the key
    bool released() const { return released_; }   // waypoint mode ended this frame (toggle mode only)
    // A release nobody took yet: survives frames where GUI input is suspended (movie, freeze) until the code that sends the
    // waypoints calls consumeRelease().
    bool pendingRelease() const { return pending_; }
    void consumeRelease() { pending_ = false; }
    bool toggleMode() const { return toggle_; }
    bool held(bool keyDown) const { return keyDown || latched_; }

private:
    bool wasDown_ = false;
    bool spoiled_ = false;
    bool latched_ = false;
    bool released_ = false;
    bool toggle_ = false;
    bool pending_ = false;
};

// The one latch the mission interface uses (main thread).
inline WaypointLatch& waypointLatch() {
    static WaypointLatch latch;
    return latch;
}

}  // namespace mc2::input

// What the keyboard may do to a running two-player match: the options key and the Leave question.
// Device-free on purpose, so tests/unit/test_net_session.cpp can walk the whole table.
#pragma once

namespace mc2::net {

// Ctrl+O (or the pause menu's Options button). An open page skips Mission::update, which stops the other player's game too.
// closeAsked: the result pages ask about a window close; the question and Options share one dialog.
struct OptionsRequest { bool requested, requestedBefore, pageOpen, matchActive, lobbyVisible, closeAsked; };
struct OptionsDecision { bool open, runMission, notice; };
constexpr OptionsDecision optionsDecision(const OptionsRequest& r) {
    // The match test is part of the decision to open and not a branch behind it: a held, refused key must not cost a step.
    const bool open = r.requested && !r.matchActive && !r.lobbyVisible && !r.closeAsked;
    return {open, !open && !r.pageOpen, r.requested && !r.requestedBefore && r.matchActive};
}

// "Leave the match?" The match keeps running behind the question. One press of Esc does one thing.
class LeaveQuestion {
public:
    bool open() const { return open_; }
    // Once a frame, before the mission UI reads its keys. During an intro film, while a tutorial holds the UI and while the question is up the
    // mission's key table does not run, so this reads Esc itself: in a film the first press skips (the film code sends the request), the next asks.
    void frame(bool lobbyMatch, bool film, bool uiHeld, bool escDown, bool enterDown) {
        const bool esc = escDown && !escWas_, enter = enterDown && !enterWas_;
        escWas_ = escDown; enterWas_ = enterDown;
        lobbyMatch_ = lobbyMatch;
        if (!lobbyMatch) { open_ = leave_ = pressUsed_ = skipAsked_ = false; return; }
        if (!film) skipAsked_ = false;
        if (enter && open_) choose(true);
        if (!esc) return;
        pressUsed_ = false;
        if (film && !open_ && !skipAsked_) { skipAsked_ = pressUsed_ = true; return; }
        if (film || uiHeld || open_) escape();
    }
    // Esc out of the mission's key table (the order menu has had its own Esc by then).
    void escape() {
        if (!lobbyMatch_ || pressUsed_) return;   // --host/--join has no menu to go back to
        pressUsed_ = true;
        open_ = !open_;
    }
    void choose(bool leave) { open_ = false; leave_ = leave_ || leave; }
    bool takeLeave() { const bool leave = leave_; leave_ = false; return leave; }
private:
    bool lobbyMatch_ = false, open_ = false, leave_ = false, escWas_ = false, enterWas_ = false, pressUsed_ = false, skipAsked_ = false;
};
inline LeaveQuestion leaveQuestion;   // main thread only

}

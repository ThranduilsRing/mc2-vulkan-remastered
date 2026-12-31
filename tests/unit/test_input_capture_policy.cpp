// I3: the pure input capture policy (GameOS/gameos/input_capture_policy.h).
//
// The acquisition adapters (SDL_GetMouseState, GetAsyncKeyState,
// SDL_GetKeyboardState) stay in gos_input.cpp; this tier locks the decisions
// they feed -- the ImGui capture gates, the game-modal exception, and the
// press/release edge kernel -- against a recorded event-sequence matrix.

#include "doctest.h"

#include "input_capture_policy.h"

TEST_CASE("input edges preserve a full tap and the order of queued presses") {
    input::capture::PendingEdges<5> latch;
    latch.events = {{3, true}, {3, false}, {1, true}, {1, false}};
    const auto press = latch.take(true);
    CHECK(press.firstPress == 3);
    CHECK(press.down(3, false, false));
    CHECK_FALSE(press.down(1, true, false));
    const auto next = latch.take(true);
    CHECK_FALSE(next.down(3, false, true));
    CHECK(next.firstPress == 1);
    CHECK(next.down(1, false, false));
    CHECK_FALSE(latch.take(true).down(1, false, true));
    latch.events = {{1, true}, {4, false}};
    CHECK(latch.take(true).down(4, false, true));
    CHECK_FALSE(latch.take(true).down(4, false, true));
}

TEST_CASE("input edges combine right-only modifiers and overlapping holds") {
    using input::capture::combinedModifierEdge;
    using input::capture::Edge;
    CHECK(combinedModifierEdge(Edge::Free, Edge::Pressed) == Edge::Pressed);
    CHECK(combinedModifierEdge(Edge::Free, Edge::Released) == Edge::Released);
    CHECK(combinedModifierEdge(Edge::Released, Edge::Pressed) == Edge::Held);
    CHECK(combinedModifierEdge(Edge::Released, Edge::Held) == Edge::Held);
}
#include "../../GuiRuntime/GuiWindowPolicy.h"

// Trigger paths: GuiRuntime.cpp, GuiWindowPolicy.h, gos_input.cpp, input_capture_policy.h.
TEST_CASE("input_capture_policy: keyboard capture swallows holds and resumes on a fresh press") {
    using input::capture::Edge;
    bool blocked = false;
    using input::capture::keyboardEdge;
    CHECK(keyboardEdge(Edge::Free, true, true, blocked) == Edge::Free);
    CHECK(keyboardEdge(Edge::Free, true, false, blocked) == Edge::Free);
    CHECK(keyboardEdge(Edge::Free, false, false, blocked) == Edge::Free);
    CHECK(keyboardEdge(Edge::Free, true, false, blocked) == Edge::Pressed);
    CHECK(keyboardEdge(Edge::Held, true, true, blocked) == Edge::Free);
    CHECK(keyboardEdge(Edge::Free, false, true, blocked) == Edge::Free);
    CHECK(keyboardEdge(Edge::Free, true, false, blocked) == Edge::Pressed);
    CHECK(keyboardEdge(Edge::Pressed, false, false, blocked) == Edge::Released);
}

TEST_CASE("input_capture_policy: saved windows fit the work area after resolution changes") {
    using gui_window_policy::clampPosition;
    CHECK(clampPosition(3600, 500, 0, 1920) == 1420);
    CHECK(clampPosition(-300, 500, 0, 1920) == -300);
    CHECK(clampPosition(200, 500, 0, 1920) == 200);
    CHECK(clampPosition(2100, 500, 100, 1920) == 1520);
    CHECK(clampPosition(-100, 2500, 100, 1920) == -100);
    CHECK(clampPosition(NAN, 500, 100, 1920) == 100);
    CHECK(clampPosition(200, 500, 100, 0) == 200);
    CHECK(gui_window_policy::scaleForHeight(1080) == 1);
    CHECK(gui_window_policy::scaleForHeight(2160) == 2);
    CHECK(gui_window_policy::scaleForHeight(0) == 1);
}

using input::capture::Edge;
using input::capture::PolicyState;
using input::capture::mouseButtonsReachGame;
using input::capture::nextEdge;
using input::capture::wheelReachesGame;
using input::capture::PointerCapture;
using input::capture::startsWidgetDrag;

// Trigger paths: gos_input.cpp, gameosmain.cpp, userinput.cpp,
// componentlistbox.cpp, mechlabscreen.cpp and input_capture_policy.h.
TEST_CASE("input_capture_policy: logistics down move outside source up delivers drag") {
    PointerCapture pointer;
    Edge edge = pointer.edge(Edge::Free, 1, pointer.sample(1, true));
    REQUIRE(edge == Edge::Pressed);
    // The next sample has moved past the inventory item (or mech diagram).
    // ImGui capture changing during the gesture must not steal the hold.
    edge = pointer.edge(edge, 1, pointer.sample(1, false));
    pointer.claim(); // ImGui's current-frame capture cannot steal an older press.
    CHECK(pointer.edge(edge, 1, 1) == Edge::Held);
    REQUIRE(edge == Edge::Held);
    CHECK(startsWidgetDrag(edge == Edge::Held, true));
    CHECK_FALSE(startsWidgetDrag(edge == Edge::Held, false));
    edge = pointer.edge(edge, 1, pointer.sample(0, false));
    CHECK(edge == Edge::Released); // the logistics endDrag delivery
    CHECK_FALSE(startsWidgetDrag(false, true));
}

TEST_CASE("input_capture_policy: captured press cannot turn into a game drag") {
    PointerCapture pointer;
    CHECK(pointer.sample(1, false) == 0);
    CHECK(pointer.edge(Edge::Free, 1, 0) == Edge::Free);
    CHECK(pointer.sample(0, false) == 0);
    // Previous-frame capture can be false at the press; NewFrame claims it.
    CHECK(pointer.sample(1, true) == 1);
    pointer.claim();
    CHECK(pointer.edge(Edge::Free, 1, 1) == Edge::Free);
    CHECK(pointer.sample(1, true) == 0); // left the ImGui surface while held
    CHECK(pointer.sample(0, true) == 0);
    CHECK(pointer.sample(1, true) == 1); // a fresh game press
    pointer.claim(); // ImGui opens while a game button is held.
    CHECK(pointer.edge(Edge::Held, 1, pointer.sample(1, true)) == Edge::Free);
    CHECK(pointer.edge(Edge::Free, 1, pointer.sample(0, true)) == Edge::Free);
    CHECK(pointer.edge(Edge::Free, 1, pointer.sample(1, true)) == Edge::Pressed);
}

TEST_CASE("input_capture_policy: focus cycle preserves selection and swallows activation") {
    PointerCapture pointer;
    Edge edge = Edge::Free;
    // No Pressed or Released means neither single-select nor mouse-up order.
    // Also cover alt-tab interrupting a held game button.
    for (bool wasHeld : {false, true}) {
        edge = wasHeld ? Edge::Held : Edge::Free;
        pointer.setFocus(false);
        edge = pointer.edge(edge, 1, pointer.sample(1, true));
        CHECK(edge == Edge::Free);
        pointer.setFocus(true);
        edge = pointer.edge(edge, 1, pointer.sample(1, true));
        CHECK(edge == Edge::Free);
        edge = pointer.edge(edge, 1, pointer.sample(0, true));
        CHECK(edge == Edge::Free);
        edge = pointer.edge(edge, 1, pointer.sample(1, true));
        CHECK(edge == Edge::Pressed); // next deliberate click still works
    }
    // Both focus events can arrive in one SDL pump, with no intervening frame.
    pointer.setFocus(false);
    pointer.setFocus(true);
    CHECK(pointer.sample(1, true) == 0);
}

TEST_CASE("input_capture_policy: mouse buttons reach the game unless ImGui captured them") {
    // imguiWantsMouse x gameModalActive, recorded matrix.
    struct Row { bool wants; bool modal; bool expected; };
    const Row rows[] = {
        { false, false, true  },  // nothing captured: game gets the click
        { false, true,  true  },  // modal, no ImGui capture: game
        { true,  false, false },  // ImGui captured: gated out
        { true,  true,  true  },  // legacy pause buttons must remain clickable
    };
    for (const Row& r : rows) {
        CAPTURE(r.wants);
        CAPTURE(r.modal);
        CHECK(mouseButtonsReachGame(PolicyState{ r.wants, false, r.modal }) == r.expected);
    }
}

TEST_CASE("input_capture_policy: wheel reaches the game unless the cursor hovers ImGui") {
    struct Row { bool hovers; bool modal; bool expected; };
    const Row rows[] = {
        { false, false, true  },
        { false, true,  true  },
        { true,  false, false },  // hover is spatial: ImGui owns the wheel
        { true,  true,  false },  // ImGui still owns the wheel over a modal
    };
    for (const Row& r : rows) {
        CAPTURE(r.hovers);
        CAPTURE(r.modal);
        CHECK(wheelReachesGame(PolicyState{ false, r.hovers, r.modal }) == r.expected);
        CHECK_FALSE(wheelReachesGame(PolicyState{ true, r.hovers, r.modal }));
    }
}

TEST_CASE("input_capture_policy: Tune Escape closes the panel and consumes the gesture") {
    bool active = true, held = false;
    CHECK(input::capture::consumePanelEscape(active, true, held));
    CHECK_FALSE(active);
    CHECK(input::capture::consumePanelEscape(active, true, held));
    CHECK(input::capture::consumePanelEscape(active, false, held));
    CHECK_FALSE(input::capture::consumePanelEscape(active, true, held));
}

TEST_CASE("input_capture_policy: press/release edges") {
    // A recorded sample sequence: down, down, up, up, down, up.
    const bool samples[]  = { true,  true,  false, false, true,  false };
    const Edge expected[] = { Edge::Pressed, Edge::Held, Edge::Released, Edge::Free,
                              Edge::Pressed, Edge::Released };

    Edge prev = Edge::Free;
    for (int i = 0; i < 6; ++i) {
        CAPTURE(i);
        prev = nextEdge(prev, samples[i]);
        CHECK(prev == expected[i]);
    }
}

TEST_CASE("input_capture_policy: a release while free stays free") {
    CHECK(nextEdge(Edge::Free,     false) == Edge::Free);
    CHECK(nextEdge(Edge::Released, false) == Edge::Free);
    CHECK(nextEdge(Edge::Held,     true)  == Edge::Held);
    CHECK(nextEdge(Edge::Pressed,  true)  == Edge::Held);
}

TEST_CASE("input_capture_visibility") {
    // Legacy pause buttons win; the wheel remains owned by ImGui.
    struct Frame { bool wants; bool hovers; bool modal; bool buttons; bool wheel; };
    const Frame frames[] = {
        // ImGui window open over the viewport, no modal: ImGui owns both.
        { true,  true,  false, false, false },
        // Pause menu up over the same window: legacy buttons win.
        { true,  true,  true,  true,  false },
        // Menu closed, window still open: back to ImGui.
        { true,  true,  false, false, false },
        // Window closed: the game owns both.
        { false, false, false, true,  true  },
    };
    for (const Frame& f : frames) {
        const PolicyState s{ f.wants, f.hovers, f.modal };
        CAPTURE(f.wants);
        CAPTURE(f.hovers);
        CAPTURE(f.modal);
        CHECK(mouseButtonsReachGame(s) == f.buttons);
        CHECK(wheelReachesGame(s) == f.wheel);
    }
}

TEST_CASE("input_capture_policy: ImGui mouse drag, navigation focus and text field") {
    // GuiRuntime publishes WantTextInput; general WantCaptureKeyboard is true in all three rows.
    struct IO { bool WantCaptureKeyboard; bool WantTextInput; };
    struct Row { const char* action; IO io; bool expected; };
    const Row rows[] = {{"mouse-held window drag", {true, false}, false}, {"focused non-text window", {true, false}, false}, {"active text field", {true, true}, true}};
    for (const auto& row : rows) {
        CAPTURE(row.action);
        bool blocked = false;
        const bool capture = gui_window_policy::capturesKeyboard(row.io);
        CHECK(capture == row.expected);
        CHECK(input::capture::keyboardEdge(input::capture::Edge::Held, true, capture, blocked)
              == (row.expected ? input::capture::Edge::Free : input::capture::Edge::Held));
        CHECK(blocked == row.expected);
    }
}

TEST_CASE("input_capture_policy: dialog keys retain their release during text capture") {
    bool blocked = true;
    auto edge = input::capture::keyboardEdge(Edge::Free, true, true, blocked, true);
    CHECK(edge == Edge::Pressed);
    CHECK_FALSE(blocked);
    edge = input::capture::keyboardEdge(edge, true, true, blocked, true);
    CHECK(edge == Edge::Held);
    edge = input::capture::keyboardEdge(edge, false, true, blocked, true);
    CHECK(edge == Edge::Released);
}

TEST_CASE("input_capture_policy: held game gesture survives a menu opening") {
    PointerCapture pointer;
    CHECK(pointer.sample(1, true) == 1);
    CHECK(pointer.sample(1, true) == 1);
    pointer.claim(); // the menu opens mid-gesture: nothing new was pressed
    CHECK(pointer.sample(1, false) == 1);
    Edge edge = pointer.edge(Edge::Held, 1, pointer.sample(0, false));
    CHECK(edge == Edge::Released);
}

TEST_CASE("input_capture_policy: press while captured is Free through release") {
    PointerCapture pointer;
    CHECK(pointer.sample(1, false) == 0);
    pointer.claim();
    CHECK(pointer.edge(Edge::Free, 1, pointer.sample(1, false)) == Edge::Free);
    CHECK(pointer.edge(Edge::Free, 1, pointer.sample(0, false)) == Edge::Free);
}

TEST_CASE("input_capture_policy: a press from a panel onto the game in one frame is not lost to the old capture") {
    PointerCapture pointer;
    pointer.sample(0, false);                                    // the pointer rests in an ImGui panel: capture was true
    CHECK(pointer.sample(1, false) == 0);                        // it moves onto a legacy control and presses A in the same frame
    pointer.yield();                                             // NewFrame: ImGui does not want the pointer now
    CHECK(pointer.sample(1, true) == 1);                         // the held press reaches the game
    CHECK(pointer.edge(Edge::Free, 1, 1) == Edge::Pressed);
    PointerCapture inside;
    inside.sample(1, false);                                     // a press that ImGui does want stays blocked through release
    inside.claim();                                              // the current frame still wants the pointer: no yield
    CHECK(inside.sample(1, true) == 0);
    PointerCapture away;                                         // focus regain still quarantines
    away.setFocus(false); away.setFocus(true);
    away.sample(1, false);
    away.yield();
    CHECK(away.sample(1, true) == 0);
}

// Table: owner before | NewFrame yield | button now | button next sample | published now | published next
//  ImGui (stale)            | hands over  | down | down | Pressed | Held
//  ImGui (stale)            | hands over  | down | up   | Pressed | Released
//  ImGui (still wants)      | no yield    | down | up   | Free    | Free
//  ImGui (focus quarantine) | hands over  | down | up   | Free    | Free
//  game                     | nothing stale | down | up | Pressed by the ordinary edge | Released
TEST_CASE("input_capture_policy: a handed-over press is Pressed this frame and released one sample later") {
    for (const bool nextDown : {true, false}) {
        PointerCapture pointer;
        pointer.sample(0, false);
        CHECK(pointer.sample(1, false) == 0);
        CHECK(pointer.yield() == 1);
        const Edge now = Edge::Pressed;                          // what setImguiWantsMouse publishes
        CHECK(pointer.edge(now, 1, pointer.sample(nextDown ? 1 : 0, true)) == (nextDown ? Edge::Held : Edge::Released));
    }
    PointerCapture inside;
    inside.sample(0, false); inside.sample(1, false); inside.claim();
    CHECK(inside.edge(Edge::Free, 1, inside.sample(0, true)) == Edge::Free);   // no yield: the frame still wants the pointer
    PointerCapture away;
    away.setFocus(false); away.setFocus(true);
    away.sample(1, false);
    CHECK(away.yield() == 0);
    CHECK(away.edge(Edge::Free, 1, away.sample(0, true)) == Edge::Free);
    PointerCapture game;
    game.sample(0, true);
    CHECK(game.sample(1, true) == 1);
    CHECK(game.yield() == 0);
    CHECK(game.edge(Edge::Pressed, 1, game.sample(0, true)) == Edge::Released);
}

TEST_CASE("input_capture_policy: resize delays a pad tap without interrupting a drag") {
    input::capture::PadPress press;
    CHECK_FALSE(press.sample(true, true));
    CHECK(press.sample(false, false));
    CHECK_FALSE(press.sample(false, false));
    CHECK(press.sample(true, false));
    CHECK(press.sample(true, true));
    CHECK_FALSE(press.sample(false, true));
}

TEST_CASE("input_capture_policy: the pad keeps the menu pointer through an idle stick until the mouse moves") {
    input::capture::PadPointerKeep keep;
    CHECK_FALSE(keep.active(false, false));   // nothing done yet: the mouse owns the pointer
    CHECK(keep.active(true, false));
    keep.padActed();
    CHECK(keep.active(false, false));         // stick idle, A not yet pressed: the pad pointer still stands
    CHECK(keep.active(false, true));          // so the press lands on the retained position
    keep.mouseMoved();
    CHECK_FALSE(keep.active(false, false));
}

TEST_CASE("gui_window_policy: the pad cursor keeps its place through the release of A") {
    gui_window_policy::PadPointer pad;
    auto s = pad.step(true, 0.25f, 0.5f, true);   // the cursor enters the panel and A goes down in the same frame
    CHECK((s.movePos && s.buttonDown));           // the press is submitted with the new position, never refused by the old place's capture
    CHECK((s.x == 0.25f && s.y == 0.5f));
    s = pad.step(false, 0.f, 0.f, false);          // stick idle, A released: the pointer is inactive
    CHECK(s.movePos);
    CHECK(s.x == 0.25f);
    CHECK(s.y == 0.5f);
    CHECK((s.sendButton && !s.buttonDown));
    s = pad.step(false, 0.f, 0.f, false);                // nothing more to send
    CHECK_FALSE((s.movePos || s.sendButton));
    s = pad.step(true, 0.7f, 0.7f, true);                // a later press elsewhere moves and presses again
    CHECK((s.movePos && s.buttonDown && s.x == 0.7f));
}

// ONE TABLE (1770): devices (mouse held, pad held) x owner of the press x keyboard (ring, open drop-down, text field).
TEST_CASE("gui_window_policy: devices x owner x keyboard table") {
    struct PadRow { bool mouseHeld, padHeld, releaseSent; };
    const PadRow padRows[] = {
        {false, true,  false},   // pad A held: no release
        {false, false, true},    // both let go: the made-up release goes out
        {true,  false, false},   // pad A let go while the mouse still holds: the mouse button stays down for ImGui
        {true,  true,  false},
    };
    for (const PadRow& r : padRows) {
        gui_window_policy::PadPointer pad;
        auto s = pad.step(true, 0.5f, 0.5f, true, r.mouseHeld);
        CHECK((s.sendButton && s.buttonDown));
        s = pad.step(r.padHeld, 0.5f, 0.5f, r.padHeld, r.mouseHeld);
        CHECK((s.sendButton && !s.buttonDown) == r.releaseSent);
        // the retained pad pointer (stick idle, A up) is still active: it must not end a held mouse button either
        gui_window_policy::PadPointer kept;
        kept.step(true, 0.5f, 0.5f, r.padHeld, r.mouseHeld);
        s = kept.step(true, 0.5f, 0.5f, false, r.mouseHeld);
        CHECK(s.buttonDown == r.mouseHeld);
    }
    struct KeyRow { bool claim, text, active, ringOwns; };
    const KeyRow keyRows[] = {
        {true,  false, false, true},    // Options ring: ImGui navigation off
        {true,  false, true,  false},   // open drop-down or held control: ImGui keeps its keys
        {true,  true,  false, false},   // text field
        {false, false, false, false},   // no Options screen: ImGui navigation stays on
        {false, false, true,  false},
    };
    for (const KeyRow& r : keyRows)
        CHECK(gui_window_policy::stripsNavigation(r.claim, r.text, r.active) == r.ringOwns);
}

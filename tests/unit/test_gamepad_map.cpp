// OPT-14: gamepad response curve, default bindings and the SDL device lifecycle (virtual pad, no hardware).
#include "doctest.h"

#include "gos_gamepad.h"
#include <ostream>

using namespace gos::gamepad;

TEST_CASE("radial deadzone and curve table") {
    const Tuning t;
    float x = 1, y = 1;
    radialDeadzone(0.1f, 0.1f, t, &x, &y);   // magnitude 0.141 < 0.18
    CHECK(x == 0.0f);
    CHECK(y == 0.0f);
    radialDeadzone(1.0f, 0.0f, t, &x, &y);   // full deflection stays full
    CHECK(x == doctest::Approx(1.0f));
    CHECK(y == doctest::Approx(0.0f));
    radialDeadzone(0.0f, -1.0f, t, &x, &y);
    CHECK(y == doctest::Approx(-1.0f));
    radialDeadzone(0.7071f, 0.7071f, t, &x, &y);   // the diagonal at full magnitude is not clipped to a square
    CHECK(x == doctest::Approx(y));
    CHECK(x * x + y * y == doctest::Approx(1.0f).epsilon(0.01));
    Tuning lin; lin.curve = 1.0f;
    radialDeadzone(0.59f, 0.0f, lin, &x, &y);   // (0.59-0.18)/0.82 = 0.5
    CHECK(x == doctest::Approx(0.5f).epsilon(0.01));
    radialDeadzone(0.59f, 0.0f, t, &x, &y);    // the curve pulls mid deflection below linear
    CHECK(x < 0.5f);
    CHECK(x > 0.0f);
    CHECK(triggerValue(0.05f, t) == 0.0f);
    CHECK(triggerValue(1.0f, t) == doctest::Approx(1.0f));
}

TEST_CASE("pilot bindings") {
    State s; s.connected = true;
    Synth o;
    synthesize(s, true, 1.0f, 0.016f, &o);
    CHECK_FALSE(o.any);
    s.ly = 1.0f; s.lx = -0.8f; s.rx = 1.0f; s.rt = 1.0f; s.lt = 0.2f; s.buttons = BTN_Y | BTN_RB;
    synthesize(s, true, 1.0f, 0.1f, &o);
    CHECK(o.any);
    CHECK(o.key[SDL_SCANCODE_W]);
    CHECK(o.key[SDL_SCANCODE_A]);
    CHECK_FALSE(o.key[SDL_SCANCODE_S]);
    CHECK_FALSE(o.key[SDL_SCANCODE_D]);
    CHECK(o.key[SDL_SCANCODE_F7]);
    CHECK_FALSE(o.key[SDL_SCANCODE_F8]);
    CHECK(o.mouse[0]);       // RT -> left mouse (fire group 1)
    CHECK_FALSE(o.mouse[2]); // LT below the press threshold
    CHECK(o.mouse[1]);       // RB -> middle mouse
    CHECK(o.aimDx > 0.0f);
    CHECK(o.cursorDx == 0.0f);
    s.ry = 0.5f;
    float x = 0.1f, y = 0.0f;
    synthesize(s, true, 2.0f, 0.05f, &o);
    o.addPilotAim(x, y);
    o.addPilotAim(x, y);
    CHECK(x == doctest::Approx(0.1f + 140.0f / 1920));
    CHECK(y == doctest::Approx(-70.0f / 1080));
    synthesize(s, false, 1.0f, 0.1f, &o);
    o.addPilotAim(x, y);
    CHECK(y == doctest::Approx(-70.0f / 1080));
}

TEST_CASE("tactical bindings scale the cursor with the UI scale") {
    State s; s.connected = true; s.rx = 1.0f; s.ry = 1.0f; s.lx = 1.0f; s.buttons = BTN_A | BTN_START | BTN_LB;
    Synth a, b;
    synthesize(s, false, 1.0f, 0.1f, &a);
    synthesize(s, false, 2.0f, 0.1f, &b);
    CHECK(b.cursorDx == doctest::Approx(a.cursorDx * 2.0f));
    CHECK(a.cursorDy < 0.0f);   // stick up moves the cursor up the screen
    CHECK(a.key[SDL_SCANCODE_RIGHT]);
    CHECK(a.key[SDL_SCANCODE_LSHIFT]);
    CHECK(a.key[SDL_SCANCODE_ESCAPE]);
    CHECK(a.mouse[0]);
    CHECK_FALSE(a.mouse[2]);
    State off;
    synthesize(off, false, 1.0f, 0.1f, &a);
    CHECK_FALSE(a.any);
}

TEST_CASE("virtual pad: hotplug, poll, detach") {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    REQUIRE(init());
    CHECK(openCount() == 0);
    poll();
    CHECK_FALSE(state().connected);

    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "mc2-test-pad";
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(id != 0);

    SDL_Event e;
    while (SDL_PollEvent(&e)) handleEvent(e);
    CHECK(openCount() == 1);

    SDL_Joystick* js = SDL_OpenJoystick(id);
    REQUIRE(js != nullptr);
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTY, -32767);   // SDL stick up is negative
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    SDL_SetJoystickVirtualButton(js, SDL_GAMEPAD_BUTTON_SOUTH, true);
    poll();
    CHECK(state().connected);
    CHECK(state().ly == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(state().rt == doctest::Approx(1.0f).epsilon(0.01));
    CHECK((state().buttons & BTN_A) != 0);

    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFTY, 3000);   // inside the deadzone
    poll();
    CHECK(state().ly == 0.0f);

    while (SDL_PollEvent(&e)) {}   // the presses made above are not taps of this test
    SDL_Event tap{};
    tap.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    tap.gbutton.which = id;
    tap.gbutton.button = SDL_GAMEPAD_BUTTON_WEST;
    handleEvent(tap);
    poll();
    CHECK((state().buttons & BTN_X) != 0);
    poll();
    CHECK((state().buttons & BTN_X) == 0);
    handleEvent(tap);
    poll();
    CHECK((state().buttons & BTN_X) != 0);
    handleEvent(tap);   // a second complete tap in the next frame: release first, the press one poll later
    poll();
    CHECK((state().buttons & BTN_X) == 0);
    poll();
    CHECK((state().buttons & BTN_X) != 0);
    poll();
    CHECK((state().buttons & BTN_X) == 0);
    int downs = 0;   // three complete taps in three consecutive intervals: three presses, none merged
    for (int i = 0; i < 7; ++i) {
        if (i < 3) handleEvent(tap);
        poll();
        downs += (state().buttons & BTN_X) != 0;
    }
    CHECK(downs == 3);
    downs = 0;   // a long queue is not capped: 511 taps, 511 presses
    for (int i = 0; i < 511; ++i) handleEvent(tap);
    for (int i = 0; i < 1100; ++i) {
        poll();
        downs += (state().buttons & BTN_X) != 0;
    }
    CHECK(downs == 511);
    handleEvent(tap);
    tap.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    handleEvent(tap);
    poll();
    CHECK((state().buttons & BTN_X) == 0);

    // A second pad (a PlayStation one) with a stuck button never takes over by it.
    SDL_SetJoystickVirtualButton(js, SDL_GAMEPAD_BUTTON_SOUTH, false);
    desc.vendor_id = 0x054c; desc.product_id = 0x0ce6; desc.name = "mc2-test-ps5";
    const SDL_JoystickID second = SDL_AttachVirtualJoystick(&desc);
    while (SDL_PollEvent(&e)) handleEvent(e);
    SDL_Joystick* ps = SDL_OpenJoystick(second);
    REQUIRE(ps != nullptr);
    SDL_SetJoystickVirtualAxis(ps, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    SDL_SetJoystickVirtualButton(ps, SDL_GAMEPAD_BUTTON_EAST, true);
    for (int i = 0; i < 2; ++i) { poll(); CHECK(state().buttons == 0); }
    // It does when something on it is pressed, and names its own buttons. The first pad gets back the same way, also by a trigger.
    SDL_SetJoystickVirtualButton(ps, SDL_GAMEPAD_BUTTON_NORTH, true);
    poll();
    CHECK(state().buttons == BTN_Y);
    CHECK(std::string_view(sourceLabel(kSrcB)) == "Circle");
    CHECK(std::string_view(sourceLabel(kSrcLB)) == "LB");
    SDL_SetJoystickVirtualAxis(js, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
    poll();
    CHECK(state().buttons == 0);
    CHECK(state().lt > 0.9f);
    CHECK(std::string_view(sourceLabel(kSrcB)) != "Circle");
    SDL_SetJoystickVirtualAxis(ps, SDL_GAMEPAD_AXIS_RIGHTX, 16384);
    poll();
    CHECK(state().id == second);
    CHECK(state().rx > 0.0f);
    CHECK(state().buttons == 0);
    CHECK_FALSE(sourceDown(state(), kSrcRT));
    SDL_CloseJoystick(js);
    SDL_DetachVirtualJoystick(id);
    while (SDL_PollEvent(&e)) if (e.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN) handleEvent(e);   // removal only; the presses above were set up, not tapped
    poll();
    REQUIRE(state().id == second);
    CHECK(firstSourceDown(state()) == -1);
    poll();
    CHECK(firstSourceDown(state()) == -1);
    SDL_SetJoystickVirtualButton(ps, SDL_GAMEPAD_BUTTON_EAST, false);
    SDL_SetJoystickVirtualAxis(ps, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    poll();
    SDL_SetJoystickVirtualButton(ps, SDL_GAMEPAD_BUTTON_EAST, true);
    SDL_SetJoystickVirtualAxis(ps, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    poll();
    CHECK(state().buttons == BTN_B);
    CHECK(sourceDown(state(), kSrcRT));
    SDL_CloseJoystick(ps);
    SDL_DetachVirtualJoystick(second);
    while (SDL_PollEvent(&e)) if (e.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN) handleEvent(e);
    poll();
    CHECK(openCount() == 0);
    CHECK_FALSE(state().connected);
    shutdown();
}

#include "Gates/gamepad_bindings.h"

TEST_CASE("gamepad bindings: string round-trip, unknown tokens ignored, empty means the defaults") {
    using namespace gos::gamepad;
    CHECK(parseBindings("") == kDefaultBindings);
    CHECK(formatBindings(kDefaultBindings).empty());
    Bindings b = parseBindings("FIRE1=X;VIEW=B;BOGUS=A;SELECT=NOPE;junk;=;ROTL=LT");
    CHECK(b.src[kFire1] == kSrcX);
    CHECK(b.src[kChangeView] == kSrcB);
    CHECK(b.src[kRotateLeft] == kSrcLT);
    CHECK(b.src[kSelect] == kDefaultBindings.src[kSelect]);   // the bad button left it alone
    CHECK(b.src[kFire2] == kDefaultBindings.src[kFire2]);
    const std::string text = formatBindings(b);
    CHECK(text == "FIRE1=X;VIEW=B;ROTL=LT");
    CHECK(parseBindings(text) == b);
    for (int s = 0; s < kSourceCount; ++s) CHECK(sourceFromToken(kSourceTokens[s]) == s);
    for (int a = 0; a < kActionCount; ++a) CHECK(actionFromToken(kActionTokens[a]) == a);
}

TEST_CASE("gamepad bindings: a saved action on Back keeps the new take default off it") {
    using namespace gos::gamepad;
    const Bindings b = parseBindings("VIEW=BACK");
    State s; s.connected = true; s.buttons = BTN_BACK;
    Synth o;
    synthesize(s, true, 1.0f, 0.016f, &o, b);
    CHECK(o.key[SDL_SCANCODE_F7]);
    CHECK_FALSE(o.key[SDL_SCANCODE_F8]);
}

TEST_CASE("gamepad bindings: a rebound fire button fires and the old one does not") {
    using namespace gos::gamepad;
    State s; s.connected = true;
    Bindings b = kDefaultBindings;
    b.src[kFire1] = kSrcX;
    Synth o;
    s.buttons = BTN_X;
    synthesize(s, true, 1.0f, 0.016f, &o, b);
    CHECK(o.mouse[0]);
    s.buttons = 0; s.rt = 1.0f;   // the default trigger no longer fires
    synthesize(s, true, 1.0f, 0.016f, &o, b);
    CHECK_FALSE(o.mouse[0]);
    synthesize(s, true, 1.0f, 0.016f, &o);   // with the defaults it does
    CHECK(o.mouse[0]);
    CHECK(sourceDown(s, kSrcRT));
    CHECK(firstSourceDown(s) == kSrcRT);
    s.rt = 0.0f; s.buttons = BTN_DLEFT;
    CHECK(firstSourceDown(s) == kSrcDLeft);
}

TEST_CASE("gamepad tactical actions parse old saves and press the player's current hotkeys") {
    using namespace gos::gamepad;
    const Bindings old = parseBindings("FIRE1=X;VIEW=B");   // saved before the tactical actions existed
    CHECK(old.src[kFire1] == kSrcX); CHECK(old.src[kChangeView] == kSrcB);
    for (int a = kTactSelectAll; a < kActionCount; ++a) CHECK(old.src[a] == kDefaultBindings.src[a]);
    State s; s.connected = true; s.buttons = BTN_X; Synth o;
    g_commandHotkey = [](int) { return Hotkey{SDL_SCANCODE_K, true, false, false}; };
    synthesize(s, false, 1.0f, 0.016f, &o); g_commandHotkey = nullptr;
    CHECK(o.key[SDL_SCANCODE_K]); CHECK(o.key[SDL_SCANCODE_LSHIFT]); CHECK_FALSE(o.key[SDL_SCANCODE_E]);
}

TEST_CASE("a saved TACTSEL=A never costs the primary menu click") {
    using namespace gos::gamepad;
    const Bindings b = parseBindings("TACTSEL=A");
    CHECK(b.src[kSelect] == kSrcA);
    CHECK(b.src[kTactSelectAll] == -1);
    const auto both = parseBindings("COMMAND=RSTICK;SELECT=RSTICK");
    CHECK(both.src[kSelect] == kSrcRStick);
    CHECK(both.src[kCommand] == -1);
    CHECK(tacticalConflict(parseBindings("COMMAND=RSTICK"), kSelect, kSrcRStick));
    CHECK(tacticalConflict(kDefaultBindings, kTactStop, kSrcBack));
    CHECK_FALSE(tacticalConflict(kDefaultBindings, kChangeView, kSrcY));
}

TEST_CASE("gamepad tactical commands stop for a saved TAKE and outside a live mission") {
    using namespace gos::gamepad;
    const Bindings b = parseBindings("TAKE=X");
    State s; s.connected = true; s.buttons = BTN_X; Synth o;
    synthesize(s, false, 1.0f, 0.016f, &o, b);
    CHECK(o.key[SDL_SCANCODE_F8]); CHECK_FALSE(o.key[SDL_SCANCODE_E]);
    for (int a = kTactSelectAll; a < kActionCount; ++a) {
        Bindings m; m.src[kTakeMech] = m.src[a];
        State held; held.connected = true; held.buttons = 1u << m.src[a];
        synthesize(held, false, 1.0f, 0.016f, &o, m);
        CHECK_FALSE(o.key[SDL_SCANCODE_F8]);
    }
    g_tacticalLive = [] { return false; };
    synthesize(s, false, 1.0f, 0.016f, &o);
    g_tacticalLive = nullptr;
    CHECK_FALSE(o.any);
}

TEST_CASE("gamepad saved TAKE and saved old tactical actions keep sharing a button as on main") {
    using namespace gos::gamepad;
    Bindings b = parseBindings("TAKE=A");
    CHECK(b.src[kSelect] == kSrcA);
    State s; s.connected = true; s.buttons = BTN_A; Synth o;
    synthesize(s, false, 1.0f, 0.016f, &o, b);
    CHECK(o.mouse[0]); CHECK_FALSE(o.key[SDL_SCANCODE_F8]);
    b = parseBindings("SELECT=BACK");
    CHECK(b.src[kTakeMech] == kSrcBack);
    s.buttons = BTN_BACK;
    synthesize(s, true, 1.0f, 0.016f, &o, b);
    CHECK(o.key[SDL_SCANCODE_F8]);
}

TEST_CASE("gamepad a rebind the page accepts loads back as shown and never takes the menu button") {
    using namespace gos::gamepad;
    for (int a = 0; a < kActionCount; ++a)
        for (int s = 0; s < kSourceCount; ++s) {
            Bindings b = kDefaultBindings;
            if (rebindConflict(b, a, s) || tacticalConflict(b, a, s) || (a == kTakeMech && !takeMechTacticalEligible(b, s))) continue;
            b.src[static_cast<size_t>(a)] = s;
            INFO(kActionTokens[a] << "=" << kSourceTokens[s]);
            CHECK(parseBindings(formatBindings(b)) == b);
            CHECK(b.src[kMenu] >= 0);
        }
    CHECK(rebindConflict(kDefaultBindings, kFire3, kSrcStart));
    CHECK(parseBindings("FIRE3=START").src[kMenu] == kSrcStart);
}

TEST_CASE("gamepad camera pan and rotate press the player's rebound camera keys") {
    using namespace gos::gamepad;
    State s; s.connected = true; s.buttons = BTN_LB; s.ly = 1.f; Synth o;
    g_commandHotkey = [](int cmd) { return cmd == kCmdRotateLeft ? Hotkey{SDL_SCANCODE_B, false, true, false} : Hotkey{SDL_SCANCODE_I, false, false, false}; };
    synthesize(s, false, 1.0f, 0.016f, &o); g_commandHotkey = nullptr;
    CHECK(o.key[SDL_SCANCODE_B]); CHECK(o.key[SDL_SCANCODE_LCTRL]); CHECK(o.key[SDL_SCANCODE_I]);
    CHECK_FALSE(o.key[SDL_SCANCODE_UP]); CHECK_FALSE(o.key[SDL_SCANCODE_LEFT]);
    // Not live (menus, a confirmation question): the shipped arrows, never the rebound key.
    g_commandHotkey = [](int) { return Hotkey{SDL_SCANCODE_RETURN, false, false, false}; };
    g_tacticalLive = [] { return false; };
    synthesize(s, false, 1.0f, 0.016f, &o); g_commandHotkey = nullptr; g_tacticalLive = nullptr;
    CHECK_FALSE(o.key[SDL_SCANCODE_RETURN]); CHECK(o.key[SDL_SCANCODE_UP]); CHECK(o.key[SDL_SCANCODE_LEFT]); CHECK(o.key[SDL_SCANCODE_LSHIFT]);
}

namespace {
struct PadRumble { int calls = 0; Uint16 low = 0, high = 0; };
bool onRumble(void* u, Uint16 low, Uint16 high) { auto* r = static_cast<PadRumble*>(u); ++r->calls; r->low = low; r->high = high; return true; }
}

TEST_CASE("pilot rumble cancellation states") {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    REQUIRE(init());
    PadRumble a;
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD; desc.naxes = SDL_GAMEPAD_AXIS_COUNT; desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.Rumble = onRumble; desc.name = "mc2-rumble-c"; desc.userdata = &a;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(id != 0);
    SDL_Event e;
    while (SDL_PollEvent(&e)) handleEvent(e);
    poll();
    // The pilot glue turns eligibility off for the menu, a pause, a tactical view and the mission end (termination or results): each drops a pending request and stops a running pulse.
    // The input step does the same for focus loss and a view the game does not own. Neither needs another poll, and nothing starts again until both are on.
    for (int which = 0; which < 2; ++which) {
        setRumbleAllowedByGame(true); setRumbleAllowedByInput(true);
        requestRumble(0.8f, 0.8f, 5000);
        poll();
        CHECK(a.low > 0);
        requestRumble(0.9f, 0.9f, 5000);   // pending, not yet at the pad
        if (which == 0) setRumbleAllowedByGame(false); else setRumbleAllowedByInput(false);
        CHECK(a.low == 0);
        poll();
        CHECK(a.low == 0);   // the pending one was dropped with it
        requestRumble(0.9f, 0.9f, 5000);
        poll();
        CHECK(a.low == 0);   // refused while not eligible
        if (which == 0) setRumbleAllowedByGame(true); else setRumbleAllowedByInput(true);
        poll();
        CHECK(a.low == 0);
    }
    setRumbleAllowedByInput(false);
    SDL_DetachVirtualJoystick(id);
    while (SDL_PollEvent(&e)) if (e.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN) handleEvent(e);
    shutdown();
}

TEST_CASE("pilot rumble follows the active device") {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    REQUIRE(init());
    PadRumble a, b;
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD; desc.naxes = SDL_GAMEPAD_AXIS_COUNT; desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.Rumble = onRumble; desc.name = "mc2-rumble-a"; desc.userdata = &a;
    const SDL_JoystickID ida = SDL_AttachVirtualJoystick(&desc);
    desc.name = "mc2-rumble-b"; desc.userdata = &b;
    const SDL_JoystickID idb = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(ida != 0); REQUIRE(idb != 0);
    SDL_Event e;
    while (SDL_PollEvent(&e)) handleEvent(e);
    SDL_Joystick* ja = SDL_OpenJoystick(ida); SDL_Joystick* jb = SDL_OpenJoystick(idb);
    REQUIRE(ja != nullptr); REQUIRE(jb != nullptr);
    poll(); poll();
    setRumbleAllowedByGame(true); setRumbleAllowedByInput(true);
    requestRumble(0.9f, 0.9f, 5000);
    poll();
    CHECK(a.calls + b.calls == 1);
    const bool aGot = a.calls == 1;
    PadRumble& got = aGot ? a : b; PadRumble& other = aGot ? b : a; SDL_Joystick* jOther = aGot ? jb : ja;
    CHECK(got.low > 0);
    setRumbleAllowedByInput(false);   // focus lost: the running pulse stops at once, without another poll
    CHECK(got.low == 0); CHECK(got.high == 0);
    requestRumble(0.9f, 0.9f, 5000);   // refused while not eligible
    setRumbleAllowedByInput(true);
    poll();
    CHECK(got.low == 0);
    requestRumble(0.9f, 0.9f, 5000);
    poll();
    CHECK(got.low > 0);
    SDL_SetJoystickVirtualButton(jOther, SDL_GAMEPAD_BUTTON_SOUTH, true);   // the player moves to the other pad
    poll();
    CHECK(got.low == 0);   // the handoff alone stops the old pad, with no new request
    requestRumble(0.2f, 0.2f, 100);   // weaker than the pulse still running on the first pad: that one is stopped, not compared against
    poll();
    CHECK(got.low == 0);
    CHECK(other.low > 0);
    setRumbleAllowedByGame(false);
    CHECK(other.low == 0);
    setRumbleAllowedByGame(true);
    requestRumble(0.9f, 0.9f, 5000);
    poll();
    CHECK(other.low > 0);
    SDL_CloseJoystick(ja); SDL_CloseJoystick(jb);
    shutdown();   // before the pulse expires: the motors stop and the running state is forgotten
    CHECK(other.low == 0);
    setRumbleAllowedByInput(false);
}

TEST_CASE("pilot rumble: strength rule, off switch, strongest pending, stop") {
    using namespace gos::gamepad;
    setRumbleAllowedByGame(true); setRumbleAllowedByInput(true);
    using namespace gos::gamepad;
    const Rumble small = rumbleForDamage(2.0f, false, 2), big = rumbleForDamage(20.0f, false, 2), huge = rumbleForDamage(500.0f, false, 2);
    CHECK(rumbleStrength(big) > rumbleStrength(small));
    CHECK(big.ms > small.ms);
    CHECK(big.ms <= 250);
    CHECK(small.ms >= 80);
    CHECK(huge.low <= 1.0f);
    CHECK(huge.high <= 1.0f);
    CHECK(rumbleForDamage(500.0f, true, 2).ms <= 350);
    CHECK(rumbleForDamage(10.0f, true, 2).ms >= 100);
    CHECK(rumbleForDamage(20.0f, false, 0).ms == 0);   // Off gives nothing
    CHECK(rumbleStrength(rumbleForDamage(20.0f, false, 1)) < rumbleStrength(big));
    CHECK_FALSE(rumbleTakesOver(0.2f, 0.9f, 100, 200));   // a weak request never shortens a strong one still running
    CHECK(rumbleTakesOver(0.2f, 0.9f, 250, 200));
    CHECK(rumbleTakesOver(0.9f, 0.2f, 100, 200));
    stopRumble(); takePendingRumble();
    requestRumble(0.9f, 0.9f, 200);
    requestRumble(0.1f, 0.1f, 400);   // a weaker request changes nothing
    const Rumble r = takePendingRumble();
    CHECK(r.low == doctest::Approx(0.9f).epsilon(0.001));
    CHECK(r.ms == 200);
    requestRumble(0.5f, 0.5f, 100);
    stopRumble();
    CHECK(takePendingRumble().ms == 0);   // stop clears a pending one
}

// OPT-14: gamepad response curve, default bindings and the SDL device lifecycle (virtual pad, no hardware).
#include "doctest.h"

#include "gos_gamepad.h"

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

    SDL_CloseJoystick(js);
    SDL_DetachVirtualJoystick(id);
    while (SDL_PollEvent(&e)) handleEvent(e);
    poll();
    CHECK(openCount() == 0);
    CHECK_FALSE(state().connected);
    shutdown();
}

// Joystick / HOTAS (experimental): dead zone, reversal, lever -> throttle, binding text. Pure part only (no SDL device).
#include "doctest.h"

#include "gos_joystick.h"

using namespace gos::joystick;

TEST_CASE("dead zone is linear and keeps the sign") {
    CHECK(deadzone(0.05f) == 0.0f);
    CHECK(deadzone(-0.08f) == 0.0f);
    CHECK(deadzone(1.0f) == doctest::Approx(1.0f));
    CHECK(deadzone(-1.0f) == doctest::Approx(-1.0f));
    CHECK(deadzone(0.54f) == doctest::Approx(0.5f));
    CHECK(reverse(0.3f, true) == doctest::Approx(-0.3f));
}

TEST_CASE("lever: stop end, full end, reversed, and a lever that never moved gives nothing") {
    CHECK(leverLevel(-1.0f, false) == 0.0f);
    CHECK(leverLevel(-0.95f, false) == 0.0f);   // inside the stop zone
    CHECK(leverLevel(1.0f, false) == doctest::Approx(1.0f));
    CHECK(leverLevel(0.0f, false) == doctest::Approx(0.5f / 0.96f - 0.04f / 0.96f).epsilon(0.01));
    CHECK(leverLevel(1.0f, true) == 0.0f);      // reversed: forward on the axis is the back of the lever
    CHECK(leverLevel(-1.0f, true) == doctest::Approx(1.0f));
    Lever l;
    CHECK(l.step(0.8f) < 0.0f);                 // first read: remembered, no throttle
    CHECK(l.step(0.8f) < 0.0f);
    CHECK(l.step(0.805f) < 0.0f);               // under 1 %
    CHECK(l.step(0.5f) == doctest::Approx(0.5f));
    CHECK(l.step(0.5f) < 0.0f);
    l.rearm();                                  // the mech was taken again: the lever must move again
    CHECK(l.step(0.5f) < 0.0f);
    CHECK(l.step(0.0f) == 0.0f);                // moved back to the stop end: a stop
}

TEST_CASE("bindings round trip and a broken string") {
    Bindings b;
    CHECK(formatBindings(b).empty());
    b.axis[kThrottle] = Bind{"030000004c05000009cc000000000000", 5, true};
    b.button[kFire1] = Bind{"", 7, false};
    b.button[kTake] = Bind{"abc", 9, false};
    const std::string text = formatBindings(b);
    CHECK(parseBindings(text) == b);
    CHECK(parseBindings("") == Bindings{});
    const Bindings d = parseBindings("garbage;TURN=;THROTTLE=x:y;AIM=:999;FIRE1;;=:3;TWIST=:-1;JUMP=g:2");   // only the readable item takes effect
    CHECK(d.axis[kTurn] == Bindings{}.axis[kTurn]);
    CHECK(d.axis[kAim] == Bindings{}.axis[kAim]);
    CHECK(d.axis[kTwist] == Bindings{}.axis[kTwist]);
    CHECK(d.axis[kThrottle] == Bindings{}.axis[kThrottle]);
    CHECK(d.button[kJump] == Bind{"g", 2, false});
}

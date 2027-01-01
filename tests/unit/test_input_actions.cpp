// Gates/input_actions.h: key presses as named actions, resolved against the snapshot of the frame before (offline).

#include "doctest.h"

#include <initializer_list>

#include "Gates/input_actions.h"

using namespace input::actions;
using input::layers::Layer;

namespace {
int g_id[8];
Layer mk(int i, Kind k) { return {&g_id[i], k, 0, 0, 1, 1, true, false, true}; }
Layer dlg() { return mk(0, Kind::Dialog); }
constexpr int P = kStatusPressed, H = 2, R = kStatusReleased;

// One frame: beginFrame, the keys (one status change per key), what the screens take, then their pushes.
struct Sim {
    Resolver r;
    bool shift = false;
    void keys(int key = 0, int status = 0, bool lost = false) {
        r.beginFrame();
        if (lost) r.focusLost();
        r.poll([&](int k) { return k == key ? status : 0; }, shift);
    }
    void push(std::initializer_list<Layer> layers) { for (const Layer& l : layers) r.push(l); }
    bool took(Action a, int i = 0) { return r.take(a, &g_id[i]); }
    bool anyone(Action a) {
        for (int i = 0; i < 8; ++i)
            if (took(a, i)) return true;
        return false;
    }
    // Frame 1 pushes the layers; the press is frame 2; the release is frame 3.
    void pressed(int key, std::initializer_list<Layer> first, std::initializer_list<Layer> second) {
        keys(); push(first);
        keys(key, P); push(second);
    }
};
}

TEST_CASE("actions: a press and its release go to the layer that owned the press, once") {
    Sim s;
    s.pressed(kKeyReturn, {dlg()}, {dlg()});
    CHECK_FALSE(s.anyone(Action::Confirm));
    s.keys(kKeyReturn, R);
    CHECK(s.took(Action::Confirm));
    CHECK_FALSE(s.took(Action::Confirm));
}

TEST_CASE("actions: the press was another layer's, or nobody's") {
    Sim s;   // b was published a frame before the press; d never saw it
    s.pressed(kKeyReturn, {mk(1, Kind::Battle)}, {mk(1, Kind::Battle), dlg()});
    s.keys(); s.push({mk(1, Kind::Battle), dlg()});
    s.keys(kKeyReturn, R);
    CHECK_FALSE(s.anyone(Action::Confirm));

    Sim gone;
    gone.pressed(kKeyReturn, {dlg()}, {});
    gone.keys(); gone.push({});
    gone.keys(kKeyReturn, R);
    CHECK_FALSE(gone.anyone(Action::Confirm));
}

TEST_CASE("actions: the same pointer shown again is a new appearance, also when it never left") {
    Sim s;
    s.pressed(kKeyReturn, {dlg()}, {});
    s.keys(); s.push({dlg()});
    s.keys(kKeyReturn, R);
    CHECK_FALSE(s.anyone(Action::Confirm));

    Sim again;
    Layer reopened = dlg();
    reopened.reopened = true;
    again.pressed(kKeyReturn, {dlg()}, {reopened});
    again.keys(kKeyReturn, R);
    CHECK_FALSE(again.anyone(Action::Confirm));
}

TEST_CASE("actions: a text field's press is the field's own") {
    Sim s;
    s.pressed(kKeyReturn, {dlg(), mk(1, Kind::TextField)}, {dlg()});   // the field dropped its focus on the press
    s.keys(kKeyReturn, R);
    CHECK_FALSE(s.anyone(Action::Confirm));
}

TEST_CASE("actions: a held key acts once, at its release") {
    Sim s;
    s.pressed(kKeyEscape, {dlg()}, {dlg()});
    for (int i = 0; i < 3; ++i) { s.keys(kKeyEscape, H); CHECK_FALSE(s.anyone(Action::Back)); s.push({dlg()}); }
    s.keys(kKeyEscape, R);
    CHECK(s.took(Action::Back));
    CHECK_FALSE(s.anyone(Action::Menu));

    Sim late;   // the key was already down when the layer appeared
    late.keys(); late.push({dlg()});
    late.keys(kKeyReturn, H); late.push({dlg()});
    late.keys(kKeyReturn, R);
    CHECK_FALSE(late.anyone(Action::Confirm));
}

TEST_CASE("actions: Escape is Menu on the battle, Back on a film over the pilot") {
    Sim s;
    s.pressed(kKeyEscape, {mk(1, Kind::Battle)}, {mk(1, Kind::Battle)});
    s.keys(kKeyEscape, R);
    CHECK(s.took(Action::Menu, 1));
    CHECK_FALSE(s.anyone(Action::Back));

    Sim film;
    film.pressed(kKeyEscape, {mk(2, Kind::Pilot), mk(3, Kind::Film)}, {mk(2, Kind::Pilot), mk(3, Kind::Film)});
    film.keys(kKeyEscape, R);
    CHECK(film.took(Action::Back, 3));
    CHECK_FALSE(film.anyone(Action::Menu));
}

TEST_CASE("actions: Tab with shift is Prev, without it Next") {
    Sim s;
    s.shift = true;
    s.pressed(kKeyTab, {dlg()}, {dlg()});
    s.shift = false;   // the shift was let go before the Tab
    s.keys(kKeyTab, R);
    CHECK(s.took(Action::Prev));
    CHECK_FALSE(s.anyone(Action::Next));
}

TEST_CASE("actions: a focus loss cancels the press and the regained key that is still down") {
    Sim s;
    s.pressed(kKeyReturn, {dlg()}, {dlg()});
    s.keys(0, 0, true); s.push({dlg()});
    s.keys(kKeyReturn, P); s.push({dlg()});   // regained, still down
    s.keys(kKeyReturn, H); s.push({dlg()});
    s.keys(kKeyReturn, R);
    CHECK_FALSE(s.anyone(Action::Confirm));
    s.push({dlg()});
    s.keys(kKeyReturn, P); s.push({dlg()});   // a press of its own acts again
    s.keys(kKeyReturn, R);
    CHECK(s.took(Action::Confirm));
}

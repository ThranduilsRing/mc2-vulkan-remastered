// Gates/input_actions.h: key presses as named actions, resolved against the snapshot of the frame before (offline).

#include "doctest.h"

#include <initializer_list>

#include "Gates/input_actions.h"

using namespace input::actions;
using input::layers::Layer;

namespace {
int g_id[8];
Layer mk(int i, Kind k) { return {&g_id[i], k, 0, 0, 1, 1, true, false, true}; }
Layer dlg(int i = 0) { return mk(i, Kind::Dialog); }

// One frame is: beginFrame, the keys (one status change per key), what the screens take, then their pushes.
struct Sim {
    Resolver r;
    bool shift = false;
    void keys(int key = 0, int status = 0, bool lost = false) {
        r.beginFrame();
        if (lost) r.focusLost();
        r.poll([&](int k) { return k == key ? status : 0; }, shift);
    }
    void push(std::initializer_list<Layer> layers) { for (const Layer& l : layers) r.push(l); }
    bool took(Action a, int i) { return r.take(a, &g_id[i]); }
    bool anyone(Action a) {
        for (int i = 0; i < 8; ++i)
            if (took(a, i)) return true;
        return false;
    }
};
constexpr int P = kStatusPressed, H = 2, R = kStatusReleased;
}

TEST_CASE("actions: a press and its release go to the layer that owned the press, once") {
    Sim s;
    s.keys(); s.push({dlg()});
    s.keys(kKeyReturn, P); s.push({dlg()});
    CHECK_FALSE(s.anyone(Action::Confirm));
    s.keys(kKeyReturn, R);
    CHECK(s.took(Action::Confirm, 0));
    CHECK_FALSE(s.took(Action::Confirm, 0));
    s.push({dlg()});
    s.keys();
    CHECK_FALSE(s.anyone(Action::Confirm));
}

TEST_CASE("actions: the press was another layer's, or nobody's, or the layer left") {
    Sim s;   // b (battle) published a frame before the press; d never saw it
    s.keys(); s.push({mk(1, Kind::Battle)});
    s.keys(kKeyReturn, P); s.push({mk(1, Kind::Battle), dlg()});
    s.keys(); s.push({mk(1, Kind::Battle), dlg()});
    s.keys(kKeyReturn, R);
    CHECK_FALSE(s.anyone(Action::Confirm));

    Sim gone;
    gone.keys(); gone.push({dlg()});
    gone.keys(kKeyReturn, P); gone.push({});
    gone.keys(); gone.push({});
    gone.keys(kKeyReturn, R);
    CHECK_FALSE(gone.anyone(Action::Confirm));
}

TEST_CASE("actions: the same pointer shown again is a new appearance, also when it never left") {
    Sim s;
    s.keys(); s.push({dlg()});
    s.keys(kKeyReturn, P); s.push({});
    s.keys(); s.push({dlg()});
    s.keys(kKeyReturn, R);
    CHECK_FALSE(s.anyone(Action::Confirm));

    Sim again;
    again.keys(); again.push({dlg()});
    again.keys(kKeyReturn, P);
    Layer reopened = dlg();
    reopened.reopened = true;
    again.push({reopened});
    again.keys(kKeyReturn, R);
    CHECK_FALSE(again.anyone(Action::Confirm));
}

TEST_CASE("actions: a text field's press is the field's own") {
    Sim s;
    s.keys(); s.push({dlg(), mk(1, Kind::TextField)});
    s.keys(kKeyReturn, P); s.push({dlg()});   // the field dropped its focus on the press
    s.keys(kKeyReturn, R);
    CHECK_FALSE(s.anyone(Action::Confirm));
}

TEST_CASE("actions: a held key acts once, at its release") {
    Sim s;
    s.keys(); s.push({dlg()});
    s.keys(kKeyEscape, P); s.push({dlg()});
    for (int i = 0; i < 3; ++i) { s.keys(kKeyEscape, H); CHECK_FALSE(s.anyone(Action::Back)); s.push({dlg()}); }
    s.keys(kKeyEscape, R);
    CHECK(s.took(Action::Back, 0));
    CHECK_FALSE(s.anyone(Action::Menu));

    Sim late;   // the key was already down when the layer appeared
    late.keys(); late.push({dlg()});
    late.keys(kKeyReturn, H); late.push({dlg()});
    late.keys(kKeyReturn, R);
    CHECK_FALSE(late.anyone(Action::Confirm));
}

TEST_CASE("actions: Escape is Menu on the battle, Back on a film over the pilot") {
    Sim s;
    s.keys(); s.push({mk(1, Kind::Battle)});
    s.keys(kKeyEscape, P); s.push({mk(1, Kind::Battle)});
    s.keys(kKeyEscape, R);
    CHECK(s.took(Action::Menu, 1));
    CHECK_FALSE(s.anyone(Action::Back));

    Sim film;
    film.keys(); film.push({mk(2, Kind::Pilot), mk(3, Kind::Film)});
    film.keys(kKeyEscape, P); film.push({mk(2, Kind::Pilot), mk(3, Kind::Film)});
    film.keys(kKeyEscape, R);
    CHECK(film.took(Action::Back, 3));
    CHECK_FALSE(film.anyone(Action::Menu));
}

TEST_CASE("actions: Tab with shift is Prev, without it Next") {
    Sim s;
    s.shift = true;
    s.keys(); s.push({dlg()});
    s.keys(kKeyTab, P); s.push({dlg()});
    s.shift = false;   // the shift was let go before the Tab
    s.keys(kKeyTab, R);
    CHECK(s.took(Action::Prev, 0));
    CHECK_FALSE(s.anyone(Action::Next));
}

TEST_CASE("actions: a focus loss cancels the press and the regained key that is still down") {
    Sim s;
    s.keys(); s.push({dlg()});
    s.keys(kKeyReturn, P); s.push({dlg()});
    s.keys(0, 0, true); s.push({dlg()});
    s.keys(kKeyReturn, P); s.push({dlg()});   // regained, still down
    s.keys(kKeyReturn, H); s.push({dlg()});
    s.keys(kKeyReturn, R);
    CHECK_FALSE(s.anyone(Action::Confirm));
    s.push({dlg()});
    s.keys(kKeyReturn, P); s.push({dlg()});   // a press of its own acts again
    s.keys(kKeyReturn, R);
    CHECK(s.took(Action::Confirm, 0));
}

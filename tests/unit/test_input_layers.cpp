// Gates/input_layers.h: who owns the pointer and the keys (pure, offline).

#include "doctest.h"

#include "Gates/input_layers.h"

using namespace input::layers;

namespace {
constexpr float kBig = 1e9f;
int g_tag[40];

Layer full(int i, Kind k, bool pointer, bool modal, bool keys) {
    return {&g_tag[i], k, -kBig, -kBig, kBig, kBig, pointer, modal, keys};
}
Layer hud(int i) { return {&g_tag[i], Kind::Hud, 0, 0.6f, 1, 1, true, false, false}; }
Kind kindOf(const Layer* l) { return l ? l->kind : Kind::Editor; }
}

TEST_CASE("layers: buttons, wheel and keys per stack") {
    Frame f;
    CHECK(f.buttonOwner(0.5f, 0.5f) == nullptr);
    CHECK(f.wheelOwner(0.5f, 0.5f) == nullptr);
    CHECK(f.keyOwner() == nullptr);

    f.push(full(0, Kind::Battle, true, false, true));
    CHECK(kindOf(f.buttonOwner(0.5f, 0.5f)) == Kind::Battle);
    CHECK(kindOf(f.keyOwner()) == Kind::Battle);

    f.push(hud(1));
    CHECK(kindOf(f.buttonOwner(0.5f, 0.8f)) == Kind::Hud);
    CHECK(kindOf(f.wheelOwner(0.5f, 0.8f)) == Kind::Hud);
    CHECK(kindOf(f.buttonOwner(0.5f, 0.3f)) == Kind::Battle);
    CHECK(kindOf(f.wheelOwner(0.5f, 0.3f)) == Kind::Battle);
    CHECK(kindOf(f.keyOwner()) == Kind::Battle);

    Frame w;
    w.push(full(0, Kind::Battle, true, false, true));
    w.push(full(1, Kind::Window, true, true, false));
    CHECK(kindOf(w.buttonOwner(0, 0)) == Kind::Window);
    CHECK(kindOf(w.wheelOwner(0, 0)) == Kind::Window);
    CHECK(kindOf(w.keyOwner()) == Kind::Battle);
    w.push(full(2, Kind::Dialog, true, true, true));
    CHECK(kindOf(w.buttonOwner(0, 0)) == Kind::Dialog);
    CHECK(kindOf(w.wheelOwner(0, 0)) == Kind::Window);
    CHECK(kindOf(w.keyOwner()) == Kind::Dialog);

    Frame h;
    h.push(full(0, Kind::Battle, true, false, true));
    h.push(full(1, Kind::Window, false, false, false));
    CHECK(kindOf(h.buttonOwner(0, 0)) == Kind::Battle);
    CHECK(kindOf(h.wheelOwner(0, 0)) == Kind::Window);
    CHECK(kindOf(h.keyOwner()) == Kind::Battle);

    Frame t;
    t.push(full(0, Kind::Battle, true, false, true));
    t.push(full(1, Kind::TextField, false, false, true));
    CHECK(kindOf(t.buttonOwner(0.5f, 0.5f)) == Kind::Battle);
    CHECK(kindOf(t.wheelOwner(0.5f, 0.5f)) == Kind::Battle);
    CHECK(kindOf(t.keyOwner()) == Kind::TextField);

    Frame p;
    p.push(full(0, Kind::Battle, true, false, true));
    p.push(full(1, Kind::Pilot, true, false, true));
    p.push(full(2, Kind::Film, true, false, true));
    CHECK(kindOf(p.buttonOwner(0, 0)) == Kind::Film);
    CHECK(kindOf(p.wheelOwner(0, 0)) == Kind::Film);
    CHECK(kindOf(p.keyOwner()) == Kind::Film);
}

TEST_CASE("layers: the later push of one kind is on top, and the stack is bounded") {
    Frame f;
    f.push(full(0, Kind::Dialog, true, true, true));
    f.push(full(1, Kind::Dialog, true, true, true));
    CHECK(f.buttonOwner(0, 0)->id == &g_tag[1]);
    CHECK(f.wheelOwner(0, 0)->id == &g_tag[1]);
    CHECK(f.keyOwner()->id == &g_tag[1]);

    Frame full32;
    for (std::size_t i = 0; i < kMaxLayers; ++i)
        CHECK(full32.push(full(static_cast<int>(i), Kind::Dialog, true, true, true)));
    const Frame before = full32;
    CHECK_FALSE(full32.push(full(kMaxLayers, Kind::Dialog, true, true, true)));
    CHECK(full32.count == before.count);
    CHECK(full32.buttonOwner(0, 0)->id == &g_tag[kMaxLayers - 1]);
    CHECK(full32.wheelOwner(0, 0)->id == &g_tag[kMaxLayers - 1]);
    CHECK(full32.keyOwner()->id == &g_tag[kMaxLayers - 1]);
}

TEST_CASE("held: the owner at the press stays to the release") {
    const void* a = &g_tag[0];
    const void* b = &g_tag[1];
    Held h;
    h.down(7, a);      // B opens: the owner is not asked again
    h.down(7, b);
    CHECK(h.up(7) == a);

    h.down(7, a);      // B opens and closes again
    h.down(7, b);
    h.down(7, a);
    CHECK(h.up(7) == a);

    h.down(8, b);      // the Dialog closed under the press
    CHECK(h.up(8) == b);
}

TEST_CASE("held: focus lost leaves the key owned by nobody until released") {
    const void* present = &g_tag[2];
    Held h;
    h.down(9, &g_tag[0]);
    h.focusLost();
    h.down(9, present);   // still down on return: not a new press
    CHECK(h.up(9) == nullptr);
    h.down(9, present);
    CHECK(h.up(9) == present);
}

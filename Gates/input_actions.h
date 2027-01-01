#pragma once
#include <array>
#include <cstddef>

#include "Gates/input_layers.h"

// Key presses as named actions that one owner takes once. Pure: keys are the game's key numbers (gameos.hpp KEY_*),
// not SDL scancodes; gos_input.cpp static_asserts the numbers. Devices are polled BEFORE the screens run, so the
// layers a screen pushes in frame N become the snapshot the keys of frame N+1 are read against.
namespace input::actions {

enum class Action { Confirm, Back, Next, Prev, Up, Down, Left, Right, Menu, Count };

using layers::Kind;
constexpr unsigned bit(Kind k) { return 1u << static_cast<unsigned>(k); }
constexpr unsigned kUi = bit(Kind::Window) | bit(Kind::Dialog) | bit(Kind::Film);

enum class Shift : unsigned char { No, Yes, Any };
struct Row { Action action; const char* name; int key; Shift shift; unsigned kinds; };

constexpr int kKeyTab = 0x09, kKeyReturn = 0x0D, kKeyEscape = 0x1B;
constexpr int kKeyLeft = 0x25, kKeyUp = 0x26, kKeyRight = 0x27, kKeyDown = 0x28;
// Values of input::KeyState, which gos_GetKeyStatus returns.
constexpr int kStatusPressed = 1, kStatusReleased = 3;

// Menu is the battle screen's Escape: a layer that is not Battle never sees it.
constexpr Row kRows[] = {
    {Action::Confirm, "confirm", kKeyReturn, Shift::Any, kUi},
    {Action::Back, "back", kKeyEscape, Shift::Any, kUi},
    {Action::Next, "next", kKeyTab, Shift::No, kUi},
    {Action::Prev, "prev", kKeyTab, Shift::Yes, kUi},
    {Action::Up, "up", kKeyUp, Shift::Any, kUi},
    {Action::Down, "down", kKeyDown, Shift::Any, kUi},
    {Action::Left, "left", kKeyLeft, Shift::Any, kUi},
    {Action::Right, "right", kKeyRight, Shift::Any, kUi},
    {Action::Menu, "menu", kKeyEscape, Shift::Any, bit(Kind::Battle)},
};
constexpr std::size_t kRowCount = sizeof(kRows) / sizeof(kRows[0]);

// Written when the key goes down. generation: the layer's appearance (it changes whenever the id left the snapshot
// or was reopened); field: the owner was a text field, whose own path handles the key.
struct Press {
    const void* owner = nullptr;
    unsigned generation = 0;
    bool shift = false;
    bool field = false;
};

class Resolver {
public:
    // A screen's layer for the next snapshot; Layer::reopened starts a new appearance of an id that never left.
    void push(const layers::Layer& l) { building_.push(l); }

    // Start of the frame, before the keys: what was pushed last frame becomes the snapshot.
    void beginFrame() {
        std::array<unsigned, layers::kMaxLayers> gen{};
        for (std::size_t i = 0; i < building_.count; ++i)
            gen[i] = building_.items[i].reopened ? ++counter_ : inherited(gen, i);
        snapshot_ = building_;
        gen_ = gen;
        building_ = {};
    }

    // status(key) is what gos_GetKeyStatus returns: one edge per key and frame.
    template <class Status>
    void poll(Status status, bool shift) {
        result_.fill(nullptr);
        taken_.fill(false);
        for (std::size_t r = 0; r < kRowCount; ++r) {
            const Row& row = kRows[r];
            const int s = status(row.key);
            if (s == kStatusPressed) {
                if (!quarantine_[r] && (row.shift == Shift::Any || (row.shift == Shift::Yes) == shift))
                    press_[r] = begin(row, shift);
            } else if (s == kStatusReleased) {
                if (!quarantine_[r]) finish(r);
                quarantine_[r] = false;
                press_[r] = {};
            } else if (s == 0) {
                quarantine_[r] = false;
                press_[r] = {};
            }
        }
    }

    // A key down across a focus loss is nobody's: its next release, and a press that is only the regained key
    // still being down, act on nothing. A quarantine ends at a release or a free key.
    void focusLost() {
        press_.fill({});
        quarantine_.fill(true);
        result_.fill(nullptr);
    }

    // True once per release, for the owner the press was made under.
    bool take(Action a, const void* id) {
        const std::size_t i = static_cast<std::size_t>(a);
        if (!id || result_[i] != id || taken_[i]) return false;
        return taken_[i] = true;
    }

private:
    using Gens = std::array<unsigned, layers::kMaxLayers>;

    unsigned inherited(const Gens& gen, std::size_t i) {
        const void* id = building_.items[i].id;
        for (std::size_t j = 0; j < i; ++j)
            if (building_.items[j].id == id) return gen[j];
        for (std::size_t j = 0; j < snapshot_.count; ++j)
            if (snapshot_.items[j].id == id) return gen_[j];
        return ++counter_;
    }

    Press begin(const Row& row, bool shift) const {
        const layers::Layer* o = snapshot_.keyOwner();
        if (!o) return {};
        const bool field = o->kind == Kind::TextField;
        if (!field && !(row.kinds & bit(o->kind))) return {};
        return {o->id, gen_[static_cast<std::size_t>(o - snapshot_.items.data())], shift, field};
    }

    void finish(std::size_t r) {
        const Press& p = press_[r];
        const layers::Layer* o = snapshot_.keyOwner();
        if (p.owner && !p.field && o && o->id == p.owner &&
            gen_[static_cast<std::size_t>(o - snapshot_.items.data())] == p.generation)
            result_[static_cast<std::size_t>(kRows[r].action)] = p.owner;
    }

    layers::Frame building_, snapshot_;
    Gens gen_{};
    unsigned counter_ = 0;
    std::array<Press, kRowCount> press_{};
    std::array<bool, kRowCount> quarantine_{};
    std::array<const void*, static_cast<std::size_t>(Action::Count)> result_{};
    std::array<bool, static_cast<std::size_t>(Action::Count)> taken_{};
};

} // namespace input::actions

#pragma once
#include <array>
#include <cstddef>

// One answer to "who owns the pointer, who owns the keys". Pure: no SDL, no
// ImGui, no globals. Layers are pushed bottom to top each frame.
namespace input::layers {

// Top first: a larger value is lower in the stack.
enum class Kind { TextField, Window, Dialog, Film, Pilot, Hud, Battle, Editor };

struct Layer {
    const void* id = nullptr;
    Kind kind = Kind::Battle;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool takesPointer = false;
    bool modal = false;
    bool takesKeys = false;
    bool reopened = false;   // closed and opened again within one frame: a new appearance of the same id
    bool holds(float x, float y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
};

constexpr std::size_t kMaxLayers = 32;

struct Frame {
    std::array<Layer, kMaxLayers> items{};
    std::size_t count = 0;

    bool push(const Layer& l) {
        if (count == kMaxLayers) return false;
        items[count++] = l;
        return true;
    }

    // The topmost modal pointer layer, else the topmost pointer layer holding the point.
    const Layer* buttonOwner(float x, float y) const {
        for (std::size_t i = count; i-- > 0;)
            if (items[i].takesPointer && items[i].modal) return &items[i];
        for (std::size_t i = count; i-- > 0;)
            if (items[i].takesPointer && items[i].holds(x, y)) return &items[i];
        return nullptr;
    }

    // Buttons' rule, except that a hovered Window wins over a modal Dialog, and
    // a Window counts when it is only hovered (takesPointer false).
    const Layer* wheelOwner(float x, float y) const {
        for (std::size_t i = count; i-- > 0;)
            if (items[i].kind == Kind::Window && items[i].holds(x, y)) return &items[i];
        return buttonOwner(x, y);
    }

    const Layer* keyOwner() const {
        for (std::size_t i = count; i-- > 0;)
            if (items[i].takesKeys) return &items[i];
        return nullptr;
    }
};

// Per button or key: the id that owned it when it went down, kept until the release.
struct Held {
    static constexpr std::size_t kSlots = 512;
    enum class State : unsigned char { Free, Held, Cancelled };
    std::array<const void*, kSlots> owner{};
    std::array<State, kSlots> state{};

    // Repeated calls while down change nothing; a cancelled slot stays unowned.
    void down(std::size_t slot, const void* id) {
        if (slot >= kSlots || state[slot] != State::Free) return;
        state[slot] = State::Held;
        owner[slot] = id;
    }

    // The owner the press went down under (null when cancelled); frees the slot.
    const void* up(std::size_t slot) {
        if (slot >= kSlots) return nullptr;
        const void* id = state[slot] == State::Held ? owner[slot] : nullptr;
        state[slot] = State::Free;
        owner[slot] = nullptr;
        return id;
    }

    // A key still down on return must not look new: it stays cancelled until released.
    void focusLost() {
        for (std::size_t i = 0; i < kSlots; ++i)
            if (state[i] == State::Held) { state[i] = State::Cancelled; owner[i] = nullptr; }
    }
};

} // namespace input::layers

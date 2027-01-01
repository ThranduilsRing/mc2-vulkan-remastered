#pragma once
// Painted plant amounts of one mission: data/missions/<stem>.plants, written by the mission editor.
// Pure (no engine headers): the game, the editor and the unit tests read the same code.
//
// The file is text, version 1:
//   MC2PLANTS 1
//   cells <cells per map side> <world units per cell>
//   seed <number>                  optional: the number behind the automatic layout, so a renamed copy keeps its meadow
//   layer <grass|bushes|stones> <count>x<amount> ...   runs, row by row from the map's north-west corner; they add up to side*side
//   end
// Amount: 0 = none, 128 = as automatic, 255 = double. A layer that is not named is automatic everywhere.
// A line with an unknown first word, or a layer with an unknown name, is skipped: a later version can add keys.
// A game that does not know the file never opens it. A file that is broken, cut off or of a newer version gives automatic plants.
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::plants {

enum class Layer : std::size_t { grass, bushes, stones };
inline constexpr std::array<std::string_view, 3> kLayerNames{"grass", "bushes", "stones"};
inline constexpr std::uint8_t kAutomatic = 128;
inline constexpr std::uint32_t kMaxSide = 1024;                     // cells per map side
inline constexpr std::size_t kMaxFileBytes = 2u * 1024u * 1024u;    // a fully painted 1024 map stays far below
inline constexpr std::uint32_t kCellWu = 64;                        // half a ground tile

struct Override {
    std::uint32_t side = 0, cellWu = kCellWu;
    std::optional<std::uint32_t> seed;
    std::array<std::vector<std::uint8_t>, 3> layers;   // empty = automatic everywhere, else side*side amounts

    [[nodiscard]] bool automatic(Layer layer) const {
        const auto& cells = layers[static_cast<std::size_t>(layer)];
        return std::ranges::all_of(cells, [](std::uint8_t amount) { return amount == kAutomatic; });
    }
    // Nothing to store: no file is written for such a map.
    [[nodiscard]] bool empty() const {
        return !seed && automatic(Layer::grass) && automatic(Layer::bushes) && automatic(Layer::stones);
    }
    // The amount as a factor: 0 = none, 1 = as automatic, 2 = double. x to the east and y to the south of the map's north-west
    // corner, in world units. Between cell centres the amounts blend, so a painted edge is a soft fringe and not a row of squares.
    [[nodiscard]] float factor(Layer layer, float x, float y) const {
        const auto& cells = layers[static_cast<std::size_t>(layer)];
        if (cells.empty() || side == 0) return 1.0f;
        const float gx = x / static_cast<float>(cellWu) - 0.5f, gy = y / static_cast<float>(cellWu) - 0.5f;
        const int last = static_cast<int>(side) - 1;
        const int x0 = std::clamp(static_cast<int>(std::floor(gx)), 0, last), y0 = std::clamp(static_cast<int>(std::floor(gy)), 0, last);
        const int x1 = std::min(x0 + 1, last), y1 = std::min(y0 + 1, last);
        const float u = std::clamp(gx - static_cast<float>(x0), 0.0f, 1.0f), v = std::clamp(gy - static_cast<float>(y0), 0.0f, 1.0f);
        const auto at = [&](int cx, int cy) {
            return static_cast<float>(cells[static_cast<std::size_t>(cy) * side + static_cast<std::size_t>(cx)]);
        };
        // a + (b - a) * t: equal neighbours give exactly their value, so unpainted ground stays exactly automatic.
        const float north = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * u, south = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * u;
        const float amount = north + (south - north) * v;
        return amount <= 128.0f ? amount / 128.0f : 1.0f + (amount - 128.0f) / 127.0f;
    }
    // Sets every cell whose centre lies within radius of (x, y); true when a cell changed.
    bool paint(Layer layer, float x, float y, float radius, std::uint8_t amount) {
        if (side == 0) return false;
        auto& cells = layers[static_cast<std::size_t>(layer)];
        const float cell = static_cast<float>(cellWu);
        const int last = static_cast<int>(side) - 1;
        const auto index = [&](float at) { return std::clamp(static_cast<int>(std::floor(at / cell)), 0, last); };
        bool changed = false;
        for (int cy = index(y - radius); cy <= index(y + radius); ++cy)
            for (int cx = index(x - radius); cx <= index(x + radius); ++cx) {
                const float dx = (static_cast<float>(cx) + 0.5f) * cell - x, dy = (static_cast<float>(cy) + 0.5f) * cell - y;
                if (dx * dx + dy * dy > radius * radius) continue;
                if (cells.empty()) {
                    if (amount == kAutomatic) continue;
                    cells.assign(static_cast<std::size_t>(side) * side, kAutomatic);
                }
                auto& value = cells[static_cast<std::size_t>(cy) * side + static_cast<std::size_t>(cx)];
                changed |= value != amount;
                value = amount;
            }
        return changed;
    }
};

// An unpainted grid that covers a square map of this span (world units).
[[nodiscard]] inline Override forMap(float mapSpanWu) {
    Override o;
    if (!(mapSpanWu > 0.0f)) return o;
    while (mapSpanWu / static_cast<float>(o.cellWu) > static_cast<float>(kMaxSide)) o.cellWu *= 2;
    o.side = static_cast<std::uint32_t>(std::ceil(mapSpanWu / static_cast<float>(o.cellWu)));
    return o;
}

// The file's bytes; empty when there is nothing to store. The same override gives the same bytes on every machine.
[[nodiscard]] inline std::string encode(const Override& o) {
    if (o.empty()) return {};
    std::string text = "MC2PLANTS 1\n";
    if (o.side) text += "cells " + std::to_string(o.side) + " " + std::to_string(o.cellWu) + "\n";
    if (o.seed) text += "seed " + std::to_string(*o.seed) + "\n";
    for (std::size_t i = 0; i < o.layers.size(); ++i) {
        const auto& cells = o.layers[i];
        if (o.automatic(static_cast<Layer>(i))) continue;
        text += "layer ";
        text += kLayerNames[i];
        for (std::size_t at = 0; at < cells.size();) {
            std::size_t run = 1;
            while (at + run < cells.size() && cells[at + run] == cells[at]) ++run;
            text += " " + std::to_string(run) + "x" + std::to_string(cells[at]);
            at += run;
        }
        text += "\n";
    }
    return text + "end\n";
}

// The file's text to an override. Nothing of a file that is not whole is used: reason names the first fault.
[[nodiscard]] inline std::optional<Override> parse(std::string_view text, std::string& reason) {
    const auto fail = [&reason](std::string_view why) -> std::optional<Override> { reason = why; return std::nullopt; };
    if (text.size() > kMaxFileBytes) return fail("too_large");
    const auto number = [](std::string_view word, std::uint32_t& out) {
        const auto result = std::from_chars(word.data(), word.data() + word.size(), out);
        return !word.empty() && result.ec == std::errc{} && result.ptr == word.data() + word.size();
    };
    Override o;
    bool header = false, cells = false, ended = false;
    while (!text.empty() && !ended) {
        const auto eol = text.find('\n');
        auto row = text.substr(0, eol);
        text.remove_prefix(eol == text.npos ? text.size() : eol + 1);
        if (!row.empty() && row.back() == '\r') row.remove_suffix(1);
        const auto word = [&row] {
            while (!row.empty() && row.front() == ' ') row.remove_prefix(1);
            const auto end = row.find(' ');
            const auto found = row.substr(0, end);
            row.remove_prefix(end == row.npos ? row.size() : end);
            return found;
        };
        const auto key = word();
        if (!header) {
            std::uint32_t version = 0;
            if (key != "MC2PLANTS" || !number(word(), version) || version == 0) return fail("not_a_plants_file");
            if (version > 1) return fail("newer_version");
            header = true;
        } else if (key == "cells") {
            if (cells || !number(word(), o.side) || !number(word(), o.cellWu) || o.side == 0 || o.side > kMaxSide ||
                o.cellWu < 16 || o.cellWu > 1024) return fail("bad_cells");
            cells = true;
        } else if (key == "seed") {
            std::uint32_t seed = 0;
            if (!number(word(), seed)) return fail("bad_seed");
            o.seed = seed;
        } else if (key == "layer") {
            if (!cells) return fail("layer_before_cells");
            const auto which = std::ranges::find(kLayerNames, word());
            if (which == kLayerNames.end()) continue;   // a layer of a later version
            auto& out = o.layers[static_cast<std::size_t>(which - kLayerNames.begin())];
            if (!out.empty()) return fail("layer_twice");
            const std::size_t total = static_cast<std::size_t>(o.side) * o.side;
            out.reserve(total);
            for (auto run = word(); !run.empty(); run = word()) {
                const auto x = run.find('x');
                std::uint32_t count = 0, amount = 0;
                if (x == run.npos || !number(run.substr(0, x), count) || !number(run.substr(x + 1), amount) || count == 0 ||
                    amount > 255 || count > total - out.size()) return fail("bad_run");
                out.insert(out.end(), count, static_cast<std::uint8_t>(amount));
            }
            if (out.size() != total) return fail("layer_size");
        } else if (key == "end") ended = true;
    }
    if (!header) return fail("not_a_plants_file");
    if (!ended) return fail("cut_off");
    return o;
}

// The override of the mission that is loaded; no value = automatic plants. Written on the main thread only, before plants are placed.
inline std::optional<Override>& active() { static std::optional<Override> value; return value; }
// True while the mission editor holds the override: a plant rebuild then keeps it and does not read the file again.
inline bool& heldByEditor() { static bool held = false; return held; }

} // namespace mc2::plants

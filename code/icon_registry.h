#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <format>
#include <functional>
#include "../mclib/fst_hash.h"
#include "unit_display_name.h"

namespace unit_icons {

struct HudSource { const char* sheet; int width, height; };
// The drawable selects source detail; the logical UI canvas only controls layout.
inline constexpr HudSource hudIconSource(int drawableWidth, int screenWidth, bool vehicle = false) {
    switch (drawableWidth > 0 ? drawableWidth : screenWidth) {
        case 640: return {vehicle ? "data/art/mcui_low5.tga" : "data/art/mcui_low4.tga", 25, 30};
        case 800: return {vehicle ? "data/art/mcui_med5.tga" : "data/art/mcui_med4.tga", 32, 38};
        default: return {vehicle ? "data/art/mcui_high8.tga" : "data/art/mcui_high7.tga", 40, 48};
    }
}
inline constexpr uint32_t logisticsIconColor(bool hudArt, uint32_t color) {
    return hudArt ? color | 0x00ffffffu : color;
}

inline std::string canonical(std::string key) {
    fst_normalize_loose_key_inplace(key.data());
    return key;
}
inline std::string legacyKey(std::string sheet, long index) {
    return canonical(sheet) + ":" + std::to_string(index);
}

struct Icon {
    int width = 0, height = 0, x = 0, y = 0;
    std::vector<uint32_t> pixels; // BGRA, matching gos texture locks
    std::vector<uint32_t> samplingBorder; // authored neighbors for legacy filtering
};

// Draw an icon into a w x h BGRA rect. Shrinking averages every source pixel under the destination
// pixel (premultiplied alpha); nearest sampling skipped rows/columns and mangled the single-source art
// when it is drawn below its authored size. Enlarging stays nearest.
inline void resampleIcon(const Icon& icon, uint32_t* dest, int stride, int w, int h) {
    for (int y = 0; y < h; ++y) {
        const int y0 = y * icon.height / h, y1 = std::max(y0 + 1, ((y + 1) * icon.height + h - 1) / h);
        for (int x = 0; x < w; ++x) {
            const int x0 = x * icon.width / w, x1 = std::max(x0 + 1, ((x + 1) * icon.width + w - 1) / w);
            uint64_t sum[4] = {}; // premultiplied b, g, r, a
            for (int sy = y0; sy < y1; ++sy)
                for (int sx = x0; sx < x1; ++sx) {
                    const uint32_t p = icon.pixels[static_cast<size_t>(sy) * icon.width + sx], a = p >> 24;
                    for (int c = 0; c < 3; ++c) sum[c] += ((p >> (8 * c)) & 0xff) * a;
                    sum[3] += a;
                }
            const uint64_t n = static_cast<uint64_t>(y1 - y0) * (x1 - x0);
            const uint64_t a = sum[3];
            uint32_t out = static_cast<uint32_t>((a + n / 2) / n) << 24;
            if (a) for (int c = 0; c < 3; ++c) out |= static_cast<uint32_t>((sum[c] + a / 2) / a) << (8 * c);
            dest[static_cast<size_t>(y) * stride + x] = out;
        }
    }
}

// Hand-pixeled art for one draw size (hud/front/<stem>@34x40) beats the single high-res source
// at that size; the box filter above only serves sizes with no authored art (mods, odd resolutions).
// A better (lower) VFS rank still wins, so a mod's single-source replacement is not shadowed.
struct HudPick { std::string key; int rank; };
inline HudPick pickHudSingle(std::string single, int singleRank, std::string exact, int exactRank) {
    if (exactRank <= singleRank) return {std::move(exact), exactRank};
    return {std::move(single), singleRank};
}
inline std::string hudSizedKey(std::string_view side, std::string_view stem, int w, int h) {
    return std::format("hud/{}/{}@{}x{}", side, stem, w, h);
}
// The front art a mech (or a mech-object vehicle, a helicopter) draws at one size: the single source or its authored size, whichever ranks better.
// The mission's blit and storage/purchase/deployment's apply both pick through this; rankOf gives a key's VFS rank (1000001: not served).
template <class RankOf>
inline std::string hudFrontKey(std::string_view side, std::string_view stem, int w, int h, RankOf&& rankOf) {
    std::string single = std::format("hud/{}/{}", side, stem), exact = hudSizedKey(side, stem, w, h);
    const int singleRank = rankOf(single), exactRank = rankOf(exact);
    return pickHudSingle(std::move(single), singleRank, std::move(exact), exactRank).key;
}

// A named icon is one cell, but sheets reach the named path too (a two-row HUD strip, a row of views).
// A sheet has a transparent gutter straight through it between cells that recurs at one pitch tiling the
// image; one icon has no such gutter. `opaque(i, j)` reports pixel i along the scanned axis, j across.
// Returns the cell pitch along that axis, 0 for one cell.
template <class F> inline int cellPitch(int length, int cross, F opaque) {
    std::vector<bool> any(static_cast<size_t>(length), false);
    for (int i = 0; i < length; ++i)
        for (int j = 0; j < cross; ++j)
            if (opaque(i, j)) { any[static_cast<size_t>(i)] = true; break; }
    const auto first = std::find(any.begin(), any.end(), true);
    if (first == any.end()) return 0;
    const int lead = static_cast<int>(first - any.begin());
    int i = lead;
    while (i < length && any[static_cast<size_t>(i)]) ++i;
    if (i == length) return 0;
    while (i < length && !any[static_cast<size_t>(i)]) ++i;
    if (i == length) return 0;
    const int pitch = i - lead;
    return length % pitch == 0 ? pitch : 0;
}

// The first cell of a named icon (top-left), the whole image when it is one icon. Pixels are BGRA.
inline std::pair<int, int> firstCell(int w, int h, std::span<const uint32_t> pixels) {
    const int pw = cellPitch(w, h, [&](int x, int y) { return pixels[static_cast<size_t>(y) * w + x] >> 24; });
    const int ph = cellPitch(h, w, [&](int y, int x) { return pixels[static_cast<size_t>(y) * w + x] >> 24; });
    return {pw ? pw : w, ph ? ph : h};
}

inline std::vector<uint32_t> topLeft(int w, std::span<const uint32_t> pixels, int cw, int ch) {
    std::vector<uint32_t> out;
    out.reserve(static_cast<size_t>(cw) * ch);
    for (int y = 0; y < ch; ++y)
        out.insert(out.end(), pixels.begin() + static_cast<size_t>(y) * w, pixels.begin() + static_cast<size_t>(y) * w + cw);
    return out;
}

// An icon of any source size fits the cell it is drawn in: uniform scale, centered, never spilling.
inline std::array<int, 4> fitCell(int cw, int ch, int iw, int ih) {
    if (iw <= 0 || ih <= 0) return {0, 0, cw, ch};
    const float scale = std::min(static_cast<float>(cw) / iw, static_cast<float>(ch) / ih);
    const int w = std::max(1, static_cast<int>(iw * scale + .5f));
    const int h = std::max(1, static_cast<int>(ih * scale + .5f));
    return {(cw - w) / 2, (ch - h) / 2, w, h};
}

// Restores the cell an earlier fit left, then fits an icon of iw x ih into it. The undo is fitCell's own
// integer offset: a float half of an odd padding moved the widget half a pixel on every reassignment.
// aObject's contract: move() is relative, resize() keeps the top-left.
template <class Widget>
inline void fitWidget(Widget& widget, int cw, int ch, int iw, int ih) {
    const std::array<int, 4> undo = fitCell(cw, ch, static_cast<int>(widget.width()), static_cast<int>(widget.height()));
    widget.move(-static_cast<float>(undo[0]), -static_cast<float>(undo[1]));
    widget.resize(cw, ch);
    const std::array<int, 4> fit = fitCell(cw, ch, iw, ih);
    widget.resize(fit[2], fit[3]);
    widget.move(static_cast<float>(fit[0]), static_cast<float>(fit[1]));
}

// A deployment card authored for a box of another size (MCO ships 90 x 80, the page's slots are 75 x 64) lands in
// the page's slot: the card keeps its origin and each child at card-local (x, y) scales by slot / box, art in size too.
inline std::array<float, 2> cardScale(int slotW, int slotH, int boxW, int boxH) {
    if (slotW <= 0 || slotH <= 0 || boxW <= 0 || boxH <= 0) return {1.f, 1.f};
    return {static_cast<float>(slotW) / boxW, static_cast<float>(slotH) / boxH};
}
template <class Widget>
inline void scaleCardChild(Widget& widget, float x, float y, const std::array<float, 2>& k, bool art) {
    const float w = widget.width(), h = widget.height();
    widget.move(x * (k[0] - 1.f), y * (k[1] - 1.f));
    if (art) widget.resize(std::clamp(std::lround(w * k[0]), 1l, 65535l), std::clamp(std::lround(h * k[1]), 1l, 65535l));
}

// LookupModPriority ranks: a mod's load-order slot (the active mod 0, its dependencies 1..), else one of the
// install's own (loose 999998, kit 999999, stock 1000000). Only a mod's rank names a source of its own.
inline constexpr int kBaseRank = 999998;
inline bool modOwned(int rank) { return rank >= 0 && rank < kBaseRank; }
inline bool sameSource(int a, int b) { return modOwned(a) ? a == b : !modOwned(b); }

// A legacy sheet cell serves a chassis only when the cell is known to be that chassis: the same source
// declares the index and lays out the sheet, and the install's own chassis keep the stock layout under any
// drop-in sheet. A mod that brings its own chassis CSV has no cell in another source's sheet.
inline bool sheetServes(int sheetRank, int dataRank) { return !modOwned(dataRank) || sameSource(sheetRank, dataRank); }

// The vehicle HUD strip as a unit's icon sheet: a vehicle's IconIndex counts its cells, the cells the salvage row and the force
// group draw (MechIcon hudSheet(true)). 0 is a cell (a tank).
inline constexpr std::string_view kVehicleStrip = "hud:vehicle";
// The registry key of the cell a unit names in its own sheet at this draw size; empty when it names no sheet.
// The sheet a unit's icon sheet names at this draw size (canonical); empty when it names none.
inline std::string unitSheet(std::string_view iconSheet, int drawableWidth, int screenWidth) {
    if (iconSheet.empty()) return {};
    return canonical(iconSheet == kVehicleStrip ? std::string(hudIconSource(drawableWidth, screenWidth, true).sheet) : std::string(iconSheet));
}
inline std::string unitCellKey(std::string_view iconSheet, long index, int drawableWidth, int screenWidth) {
    if (iconSheet.empty() || index < 0) return {};
    return legacyKey(unitSheet(iconSheet, drawableWidth, screenWidth), index);
}
inline bool isVehicleStrip(std::string sheet) {
    sheet = canonical(std::move(sheet));
    for (int width : {640, 800, 1024})
        if (sheet == canonical(hudIconSource(width, width, true).sheet)) return true;
    return false;
}
// A unit's sheet cell once no named art serves it, the one decision the salvage row and force group (blit) and storage, purchase
// and deployment (apply) share: the cell itself, the install's stock cell under a pack's replacement of a stock sheet, a bay picture
// its source ranks for the sheet (MC2X transports), its cell in mc2x_mechicons; empty: none (a class silhouette). has(key) asks the registry.
template <class Has>
std::string sheetCellPick(std::string_view sheet, long index, std::string_view stem, bool stockServes, bool bayServes, Has has) {
    if (sheet.empty() || index < 0) return {};
    const std::string keys[] = {legacyKey(std::string(sheet), index), stockServes ? legacyKey("stock/" + std::string(sheet), index) : std::string{},
        bayServes ? "mech/" + std::string(stem) : std::string{}, legacyKey("data/art/mc2x_mechicons.tga", index)};
    for (const auto& key : keys)
        if (!key.empty() && has(key)) return key;
    return {};
}
// A named HUD picture serves a vehicle only when a mod owns it: the install's own vehicle pictures (bulldog, rommel, schrek, ...) are
// helicopters cut from the mech sheet and sit in the never rewritten loose pak.
inline bool namedHudServesVehicle(bool vehicle, int rank) { return !vehicle || modOwned(rank); }
// sheetCellPick's bay picture past the sheet: one ranked at or above the sheet, for a vehicle only a mod's own (an MC2X transport). The
// install's loose mech/<stem> pictures for vehicles (bulldog, rommel, schrek, condor, pegasus) are helicopters, never a vehicle's cell.
inline bool bayPictureServes(bool vehicle, int bayRank, int sheetRank) { return namedHudServesVehicle(vehicle, bayRank) && bayRank <= sheetRank; }

// The named HUD keys a vehicle's art can sit under, best first: its stem, then the stem without or with the bt2018_ prefix, each as the
// single hud/front picture and as the strip the mod cooked (the mech HUD strip's and the vehicle HUD strip's own, e.g. mcui_high7 and
// mcui_high8: the cooker writes <stem>_hud_<W>x<H> for either). Storage (apply) and the salvage row (blit) ask this one list.
inline std::vector<std::string> vehicleHudKeys(std::string_view stem, std::string_view mechStrip, std::string_view vehicleStrip) {
    const std::string own(stem), base = own.starts_with("bt2018_") ? own.substr(7) : own;
    std::vector<std::string> keys;
    for (const std::string& name : {own, base, "bt2018_" + base})
        for (const std::string& key : {"hud/front/" + name, std::format("hud/{}/front/{}", mechStrip, name), std::format("hud/{}/front/{}", vehicleStrip, name)})
            if (std::find(keys.begin(), keys.end(), key) == keys.end()) keys.push_back(key);
    return keys;
}

// What the resolver knows about the unit it finds art for: the chassis CSV path (its stem is the first
// own-art name) and the name the author wrote in that file (the second; MCO ships "mechicons/Storm crow.tga").
// sheet: the sheet the index counts cells of (kVehicleStrip, a sheet path), empty for the template's sheet.
// mechObject: a vehicle built on a mech object (the helicopters). The mission draws it as a mech (MechIcon), so it takes a mech's lookup.
struct Subject { std::string file; std::string name; float tons = 0; bool vehicle = false; std::string sheet = {}; bool foot = false; bool mechObject = false; };
// The vehicle rules (a strip cell of its own, named art only from a mod) govern a ground vehicle, never a mech-object helicopter.
inline bool groundVehicleRules(const Subject& s) { return s.vehicle && !s.mechObject; }

// One chassis' art question, with everything apply() knows about where its files come from.
struct Query {
    std::string stem, name;        // the chassis CSV stem; the author's MechName
    std::string sheet;             // the template's sheet, holding the chassis' declared cell
    long index = 0;
    int dataRank = 0, sheetRank = 0;
    std::vector<std::string> hud;  // HUD front art keys for the stem, best first
    bool vehicle = false;          // a named picture serves it only when a mod owns it (namedHudServesVehicle)
};
struct Pick { const Icon* icon = nullptr; const Icon* hud = nullptr; bool own = false; bool named = false; };
// Everything either caller knows about one unit's front art: Registry::front is the only choice made from it.
struct FrontAsk {
    Query query;                          // stem, name, sheet (canonical), index, dataRank, sheetRank
    int width = 0, height = 0;            // the size it draws at (hudIconSource at this window)
    std::string mechStrip, vehicleStrip;  // the stems of the two HUD strips at this window (mcui_high7, mcui_high8)
    std::string ownSheet;                 // a ground vehicle's strip (canonical); empty: the mech lookup
    int ownSheetRank = 0, modSheetRank = 1000001;   // that strip's VFS rank; data/art/mc2x_mechicons.tga's
    bool ground = false;                  // a ground vehicle: named HUD art serves only a mod's own (groundVehicleRules)
    bool subjectVehicle = false;          // any vehicle, helicopters too
    bool stockServes = false, bayServes = false;    // ownSheet path: sheetCellPick's source checks
};
// What the window and the mounted data say, the same for every caller: sizes and sheets at this window, and the VFS rank of a path.
struct HudEnv {
    int width = 0, height = 0;                                        // hudIconSource at this window
    std::string mechSheet, vehicleSheet, mechStrip, vehicleStrip;     // the two HUD sheets (canonical) and their strip stems
    std::function<int(std::string_view)> rank;                        // LookupModPriority of a canonical path
    std::function<bool(std::string_view stem, std::string_view sheet)> stockServes, bayServes;   // sheetCellPick's source checks
};
// The "data/..." tail of a chassis CSV path (the VFS key); a path may carry the install root in front.
inline std::string dataKeyOf(std::string_view path) {
    const auto at = path.rfind("data/");
    return std::string(at == std::string_view::npos ? path : path.substr(at));
}
inline std::string stemOf(std::string_view file) {
    const auto slash = file.find_last_of("/\\");
    std::string_view name = slash == std::string_view::npos ? file : file.substr(slash + 1);
    if (const auto dot = name.rfind('.'); dot != std::string_view::npos) name = name.substr(0, dot);
    return canonical(std::string(name));
}
// The one request both callers build, from one Subject: storage, purchase and deployment (apply) from the chassis they hold, the mission
// (blit) from the chassis it finds by the unit's appearance name. Nothing about the unit is guessed from the sheet a screen draws.
inline FrontAsk askFor(const Subject& subject, long index, const HudEnv& env) {
    FrontAsk ask;
    const bool ground = groundVehicleRules(subject);
    // A vehicle's own cell (IconIndex in the vehicle strip, a [Vehicles] number in mc2x_mechicons): the cell its salvage row draws.
    if (ground && index >= 0 && !subject.sheet.empty())
        ask.ownSheet = subject.sheet == kVehicleStrip ? env.vehicleSheet : canonical(subject.sheet);
    if (subject.vehicle && subject.sheet.empty() && index <= 0) index = -1;   // no vehicle cell: the silhouette, never mech sheet cell 0
    ask.query.stem = stemOf(subject.file);
    ask.query.name = canonical(subject.name);
    ask.query.sheet = env.mechSheet;     // the sheet the mission draws from; a template only gives the rectangle the picture is fitted to
    ask.query.index = index;
    ask.query.dataRank = env.rank(dataKeyOf(subject.file));
    ask.query.sheetRank = env.rank(env.mechSheet);
    ask.width = env.width; ask.height = env.height;
    ask.mechStrip = env.mechStrip; ask.vehicleStrip = env.vehicleStrip;
    ask.ground = ground;
    ask.subjectVehicle = subject.vehicle;
    ask.modSheetRank = env.rank("data/art/mc2x_mechicons.tga");
    if (!ask.ownSheet.empty()) {
        ask.ownSheetRank = env.rank(ask.ownSheet);
        ask.stockServes = env.stockServes(ask.query.stem, ask.ownSheet);
        ask.bayServes = env.bayServes(ask.query.stem, ask.ownSheet);
    }
    return ask;
}
// The catalog chassis the mission's unit names by its appearance stem: a mech's appearance is its CSV, a vehicle's the AppearanceName of its
// object fit (the catalog file name is another key, buildings.csv's). Null: the catalog does not hold it.
template <class Range, class Make>
std::optional<Subject> subjectByStem(const Range& variants, std::string_view stem, Make make) {
    for (const auto& variant : variants)   // an exact file stem first: two chassis may share one appearance name
        if (stemOf(variant->getFileName()) == stem) return make(*variant);
    for (const auto& variant : variants) {
        const auto& appearance = variant->getChassis()->getAppearanceName();
        if (!appearance.empty() && canonical(appearance) == stem) return make(*variant);
    }
    return std::nullopt;
}

// Source keys survive packing. Only this load-time cache owns atlas coordinates.
class Registry {
public:
    std::map<std::string, Icon> icons;
    int edge = 0;
    std::vector<uint32_t> atlas;

    bool add(std::string key, int w, int h, std::span<const uint32_t> pixels) {
        if (w <= 0 || h <= 0 || w > 16382 || h > 16382 || pixels.size() != static_cast<size_t>(w) * h)
            return false;
        icons[canonical(std::move(key))] = {w, h, 0, 0, {pixels.begin(), pixels.end()}};
        return true;
    }

    // The compatibility table is generated from the SOURCE grid, never the packed atlas.
    // Floor division deliberately preserves MCO's 1024/40 = 25 columns.
    void sheet(std::string key, std::span<const uint32_t> pixels,
               int w, int h, int cellW, int cellH, bool strip = false) {
        if (w <= 0 || h <= 0 || cellW <= 0 || cellH <= 0 || pixels.size() != static_cast<size_t>(w) * h) return;
        const int cols = w / cellW, rows = strip ? std::min(2, h / cellH) : h / cellH;
        for (int row = 0; row < rows; ++row) {
            for (int col = 0; col < cols; ++col) {
                std::vector<uint32_t> tile(static_cast<size_t>(cellW) * cellH);
                for (int y = 0; y < cellH; ++y)
                    std::copy_n(pixels.data() + static_cast<size_t>(row * cellH + y) * w + col * cellW,
                                cellW, tile.data() + static_cast<size_t>(y) * cellW);
                const auto iconKey = legacyKey(strip && row ? std::format("{}/back", key) : key,
                                               strip ? col : row * cols + col);
                add(iconKey, cellW, cellH, tile);
                if (!strip) {
                    auto& border = icons.at(iconKey).samplingBorder;
                    border.resize(static_cast<size_t>(cellW + 2) * (cellH + 2));
                    for (int y = -1; y <= cellH; ++y)
                        for (int x = -1; x <= cellW; ++x)
                            border[static_cast<size_t>(y + 1) * (cellW + 2) + x + 1] =
                                pixels[static_cast<size_t>(std::clamp(row * cellH + y, 0, h - 1)) * w +
                                       std::clamp(col * cellW + x, 0, w - 1)];
                }
            }
        }
    }

    const Icon* find(std::string key) const {
        auto it = icons.find(canonical(key));
        if (it == icons.end()) return nullptr;
        const auto& [name, icon] = *it;
        return &icon;
    }

    // Order: the mod's own art (CSV stem, then the author's MechName) -> its own HUD front art -> a sheet cell the
    // same source declares -> none (the caller draws its placeholder). One cell; the caller fits it.
    Pick select(const std::map<std::string, int>& priority, const Query& q) const {
        const auto rank = [&](const auto& key) -> std::optional<int> {
            const auto found = priority.find(key);
            if (found == priority.end()) return std::nullopt;
            const auto& [file, r] = *found;
            return r;
        };
        const std::string stem = "mech/" + q.stem, byName = "mech/" + q.name;
        const auto here = [&](const auto& key) {
            const auto r = rank(key);
            return r && sameSource(*r, q.dataRank) && find(key);
        };
        // The author's MechName names art too, when the same source that owns the chassis owns that file. It wins
        // over a same-stem icon another source owns: that one is the stock chassis' art, not this mod's.
        const std::string named = here(byName) && !here(stem) ? byName : stem;
        const auto namedRank = rank(named);
        // A stem another source owns names that source's mech, as little this chassis' art as its HUD file is.
        const int sheetRank = sheetServes(q.sheetRank, q.dataRank) ? q.sheetRank : std::numeric_limits<int>::max();
        const bool individual = here(named) && *namedRank <= sheetRank && namedHudServesVehicle(q.vehicle, *namedRank);
        Pick pick;
        int bestRank = individual ? *namedRank : sheetRank;
        // Use the HUD front art in the existing logistics rectangle, from the chassis' own source like every
        // other candidate. Unmatched art keeps its old source.
        for (const auto& key : q.hud) {
            const auto r = rank(key);
            if (!r || *r > bestRank || (pick.hud && *r == bestRank) || !sameSource(*r, q.dataRank)) continue;
            if (const Icon* icon = find(key)) { pick.hud = icon; bestRank = *r; }
        }
        if (pick.hud) { pick.icon = pick.hud; return pick; }
        if (individual) { pick.icon = find(named); pick.own = pick.named = true; }
        if (!pick.icon && sheetServes(q.sheetRank, q.dataRank)) pick.icon = find(legacyKey(q.sheet, q.index));
        return pick;
    }

    // A vehicle's named HUD art, the one list storage, purchase and deployment (apply) and the salvage row and force group (blit) share:
    // only a mod's own picture serves (namedHudServesVehicle), the best rank at or above the sheet's, the first key on a tie.
    const Icon* vehicleNamed(const std::map<std::string, int>& priority, const std::vector<std::string>& keys, int sheetRank) const {
        const Icon* best = nullptr;
        int bestRank = std::numeric_limits<int>::max();
        for (const auto& key : keys) {
            const auto found = priority.find(key);
            if (found == priority.end()) continue;
            const auto& [file, rank] = *found;
            if (!namedHudServesVehicle(true, rank) || rank > sheetRank || rank >= bestRank) continue;
            if (const Icon* icon = find(key)) { best = icon; bestRank = rank; }
        }
        return best;
    }

    // A vehicle's art in one order for every screen: its named HUD art (vehicleNamed), else its sheet cell (sheetCellPick: its own cell
    // before a mod's mech/<stem> picture, which serves only past the sheet); never the template's mech cell. Empty: no art (the caller's
    // silhouette). The salvage row and force group (blit) and storage, purchase and deployment (apply) both call this.
    Pick vehicleArt(const std::map<std::string, int>& priority, const std::vector<std::string>& keys, std::string_view sheet, long index,
                    std::string_view stem, bool stockServes, bool bayServes, int sheetRank) const {
        if (const Icon* hud = vehicleNamed(priority, keys, sheetRank)) return Pick{hud, hud, false, false};
        const std::string key = sheetCellPick(sheet, index, stem, stockServes, bayServes, [&](std::string_view k) { return find(std::string(k)) != nullptr; });
        const Icon* own = key.empty() ? nullptr : find(key);
        return own ? Pick{own, own, false, false} : Pick{};
    }

    // THE choice of a unit's front art, the only one: the mission's blit (salvage row, force group, deployment) and storage, purchase and
    // deployment's apply both ask this and add nothing of their own (no second filter, no second fallback). Without drawing: the Icon is
    // one sheet cell, one named picture or one sized picture; pick.hud/own/named say how the caller colours and crops it. null: no art
    // (the caller draws its class silhouette).
    Pick front(const std::map<std::string, int>& priority, const FrontAsk& ask) const {
        Query query = ask.query;
        const bool ground = ask.ground;
        const auto rankOf = [&](std::string_view key) -> std::optional<int> {
            const auto found = priority.find(canonical(std::string(key)));
            if (found == priority.end()) return std::nullopt;
            const auto& [file, r] = *found;
            return r;
        };
        // A key serves when no rank names it, or (a ground vehicle) when a mod owns it.
        const auto serves = [&](std::string_view key) {
            const auto r = rankOf(key);
            return namedHudServesVehicle(ground, r ? *r : kBaseRank);
        };
        const auto tiered = [&](std::string_view stem, bool vehicle) { return std::format("hud/{}/front/{}", vehicle ? ask.vehicleStrip : ask.mechStrip, stem); };
        // The front art at the size the mission's MechIcon draws: a helicopter's authored size wins, a stock mech keeps the single source.
        const auto frontRank = [&](std::string_view key) -> int {
            const auto r = rankOf(key);
            return r && find(std::string(key)) && namedHudServesVehicle(ground, *r) ? *r : 1000001;
        };
        query.hud = {hudFrontKey("front", query.stem, ask.width, ask.height, frontRank), tiered(query.stem, false), tiered(query.stem, true)};
        std::erase_if(query.hud, [&](std::string_view key) { return !serves(key); });
        query.vehicle = ground;
        Pick pick = ask.ownSheet.empty() ? select(priority, query)
            : vehicleArt(priority, vehicleHudKeys(query.stem, ask.mechStrip, ask.vehicleStrip), ask.ownSheet, query.index, query.stem, ask.stockServes, ask.bayServes, ask.ownSheetRank);
        // A chassis is one chassis whichever source owns its CSV: an MCO Atlas uses stock's Atlas art, an MCO Crab the bt2018 Crab.
        // Match by chassis name across sources, never by VFS rank, before any generic fallback. A mod chassis without art of its own
        // (MCO Ranger, Assault Copter...) finds the strip cooked from its model (tools/bt2018_mechs/mod_icons.py).
        const auto byChassis = [&](std::string_view base) -> const Icon* {
            const std::string chassis(base);
            for (const auto& key : {hudFrontKey("front", chassis, ask.width, ask.height, frontRank), tiered(base, false), tiered(base, true), tiered("bt2018_" + chassis, false), tiered("bt2018_" + chassis, true)})
                if (const Icon* found = serves(key) ? find(key) : nullptr) return found;
            return nullptr;
        };
        // A mod chassis numbers the MC2X sheet its mod ships; a template that draws from another sheet cannot serve that index.
        const auto modCell = [&] {
            const std::string modSheet = "data/art/mc2x_mechicons.tga";
            if (!pick.icon && ask.ownSheet.empty() && modOwned(query.dataRank) && (modSheet != query.sheet || ask.subjectVehicle) && modOwned(ask.modSheetRank)) {
                pick.icon = find(legacyKey(modSheet, query.index)); pick.own = pick.icon != nullptr;
            }
        };
        // A mod's helicopter (MC2X-TCE) names its picture by a cell of the mod's own sheet: that is the mission's pick, so it comes before
        // another source's art of the same chassis name.
        if (ask.subjectVehicle) modCell();
        if (!pick.icon && ask.ownSheet.empty()) {
            const std::string base = query.stem.starts_with("bt2018_") ? query.stem.substr(7) : query.stem;
            if (const Icon* icon = byChassis(base) ? byChassis(base) : byChassis(query.name)) pick.icon = pick.hud = icon;
        }
        // A stock chassis under a pack's replacement of the stock sheet: the stock sheet's own cell.
        if (!pick.icon && !modOwned(query.dataRank) && modOwned(query.sheetRank) && !ask.subjectVehicle) {
            pick.icon = find(legacyKey("stock/" + query.sheet, query.index)); pick.own = pick.icon != nullptr;
        }
        modCell();
        return pick;
    }

    // The picture a unit draws when no source has art for it, the one fallback of both screens: a stock silhouette of its class (a copter,
    // foot infantry, a tank, a weight class), never the missing-texture checkerboard and never a mech standing in for a vehicle. The
    // install's named "bulldog" and "infantry" pictures are helicopters. stripCell0 is the vehicle strip's first cell (a tank). Null: none.
    const Icon* silhouette(const Subject& subject, std::string_view stem, bool back, std::string_view stripCell0) const {
        const auto named = [&](std::string_view part) { return subject.name.find(part) != std::string::npos || stem.find(part) != std::string_view::npos; };
        const std::string side = back ? "back" : "front";
        const auto cls = [&](std::string_view c) { return find("hud/" + side + "/" + std::string(c)); };
        if (named("copter") || named("vtol")) return cls("mediumcopter");
        const bool foot = subject.foot || named("trooper") || named("battlearmor") || named("elemental");   // not "armored..." vehicles
        if (subject.vehicle || foot) {
            if (back) return cls(foot ? "infantry" : "bushwacker");
            const Icon* soldier = foot ? find(legacyKey("data/art/mc2x_mechicons.tga", 28)) : nullptr;   // the MC2X soldier cell
            return soldier ? soldier : find(std::string(stripCell0));
        }
        const Icon* byWeight = cls(subject.tons < 40 ? "jenner" : subject.tons < 60 ? "bushwacker" : subject.tons < 80 ? "catapult" : "atlas");
        return byWeight ? byWeight : cls("bushwacker");
    }

    // Lower VFS rank wins: a mod atlas must beat a base game's split icon.
    const Icon* lookup(std::string named, std::string legacy, int namedRank, int sheetRank) const {
        if (namedRank <= sheetRank)
            if (const Icon* icon = find(std::move(named))) return icon;
        return find(std::move(legacy));
    }

    // Single-source HUD icon first; a mod's tiered file wins only with a better (lower) VFS rank.
    const Icon* lookupHud(std::string single, std::string tiered, int singleRank, int tieredRank,
                          std::string legacy, int sheetRank) const {
        return lookup(tieredRank < singleRank ? std::move(tiered) : std::move(single), std::move(legacy),
                      std::min(singleRank, tieredRank), sheetRank);
    }

    bool pack() {
        std::vector<Icon*> ordered;
        size_t area = 0;
        for (auto& [key, icon] : icons) {
            ordered.push_back(&icon);
            area += static_cast<size_t>(icon.width + 2) * (icon.height + 2);
        }
        std::stable_sort(ordered.begin(), ordered.end(), [](const Icon* a, const Icon* b) {
            return a->height > b->height;
        });
        for (edge = 16; edge <= 16384; edge *= 2) {
            if (static_cast<size_t>(edge) * edge < area) continue;
            int x = 0, y = 0, rowH = 0;
            bool fits = true;
            for (Icon* icon : ordered) {
                if (x + icon->width + 2 > edge) { x = 0; y += rowH; rowH = 0; }
                if (icon->width + 2 > edge || y + icon->height + 2 > edge) { fits = false; break; }
                icon->x = x + 1; icon->y = y + 1;
                x += icon->width + 2;
                rowH = std::max(rowH, icon->height + 2);
            }
            if (!fits) continue;
            atlas.assign(static_cast<size_t>(edge) * edge, 0);
            for (const Icon* icon : ordered) {
                // Preserve legacy sheet filtering; loose images extrude their own edge.
                for (int dy = -1; dy <= icon->height; ++dy)
                    for (int dx = -1; dx <= icon->width; ++dx)
                        atlas[static_cast<size_t>(icon->y + dy) * edge + icon->x + dx] =
                            !icon->samplingBorder.empty() ?
                            icon->samplingBorder[static_cast<size_t>(dy + 1) * (icon->width + 2) + dx + 1] :
                            icon->pixels[static_cast<size_t>(std::clamp(dy, 0, icon->height - 1)) * icon->width +
                                         std::clamp(dx, 0, icon->width - 1)];
            }
            return true;
        }
        atlas.clear(); edge = 0;
        return false;
    }
};

} // namespace unit_icons

class aObject;
class LogisticsVariant;
namespace unit_icons {
// The Subject of a catalog chassis: what storage (apply) is handed and what the mission's blit finds by the unit's appearance name.
Subject subjectOf(const LogisticsVariant& variant);
// The mission knows a unit by its appearance stem only: the catalog says which chassis that is (null: none, a unit the catalog does not hold).
using SubjectFinder = std::optional<Subject>(*)(std::string_view stem);
void setSubjectFinder(SubjectFinder finder);
bool apply(aObject& widget, const aObject& source, long index, const Subject& subject);
void blit(std::string sheet, long index, bool back, uint32_t* dest, int stride, int width, int height,
          std::string chassis = {}, Icon* source = nullptr);   // source: the unscaled picture drawn, for callers that map its parts
// Pilot portraits: one image per pilot, chosen by the offline manifest (data/art/pilots/manifest*.json) from the pilot's profile stem.
// An unmapped pilot draws the manifest default and logs one [PILOT_PORTRAIT] line; there is no atlas or grid lookup.
// Reserved stems: "_dead" (the dead-pilot skull), "_helmet" (a unit with no pilot record).
const Icon* pilotPortrait(std::string_view pilotKey);
bool pilotPortraitUV(std::string_view pilotKey, unsigned long& sourceId, float& u0, float& v0, float& u1, float& v1);
bool applyPilotPortrait(aObject& widget, std::string_view pilotKey);
// A pilot restored from a save carries only its name: profiles register name -> stem when they load.
void registerPilotName(std::string_view name, std::string_view stem);
std::string pilotKeyFromName(std::string_view name);
const Icon& damageRect(long slot);
unsigned long damageTexture(long slot);
void shutdown();
}

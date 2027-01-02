#pragma once
// War Zones in a running company: the block "Zones" of the save, the board of the zone the company stands in, and the career step that moves a
// zone's level when a contract settles. Engine-free; the game fills `world()` from its files once, a test fills it with rows of its own.
// The block keeps: Mode (1 = War Zones), Lv_<system> (a level the company moved), Used<n> (keys of consumed offers, at most 64), Line<n> (the last
// five "what changed" lines) and, between signing and settling, Sign_key / Sign_zone / Sign_level (the frozen offer's zone and its level then).
#include "career_state.h"
#include "career_steps.h"
#include "career_travel.h"
#include "career_zones.h"
#include "difficulty_estimate.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace mc2::career::zg {
inline constexpr std::string_view blockName = "Zones";
inline constexpr std::size_t maxUsed = 64, maxLines = 5;

struct World {
    Sector sector;
    SectorClock clock;
    std::vector<CareerMap> maps;   // the maps the company can be offered: the base game's and the packs' (filled by the game before a board is read)
    double lightest = 0;           // tons of the lightest mech the company owns
    bool fromFiles = false;
};
// The four systems and six routes of the game, and the calendar of data/career/clock.fit as shipped: stand in when a file is refused.
inline World fallbackWorld() {
    World w;
    w.clock = {3062, 30, 12, 8, 12000, 8000};
    w.sector.id = w.sector.name = "home";
    for (const auto& s : career::sector) {
        SectorSystem x;
        x.id = s.id; x.name = s.name; x.text = s.description;
        w.sector.systems.push_back(std::move(x));
    }
    for (const auto& r : routes) w.sector.routes.push_back({std::string(r.from), std::string(r.to), r.days, r.cost});
    return w;
}
inline World& world() { static World w = fallbackWorld(); return w; }
// "" = both texts were read and the world is theirs; else why the four systems stand in (the world is left as it was).
// This slice knows the four home systems only: a system of the file that the game does not know is left out.
inline std::string setWorld(std::string_view homeText, std::string_view clockText) {
    auto home = readSector(homeText);
    if (!home) return "home.fit: " + home.error();
    auto clock = readClock(clockText);
    if (!clock) return "clock.fit: " + clock.error();
    std::erase_if(home->systems, [](const SectorSystem& s) { return !findSector(s.id); });
    if (home->systems.size() < 2) return "home.fit: fewer than two of the four home systems";
    world().sector = std::move(*home);
    world().clock = *clock;
    world().fromFiles = true;
    return {};
}

// Set by the START page when the next company is a War Zones company; the menu takes it (and clears it) when it answers Action::start.
inline bool& startZones() { static bool zones = false; return zones; }

inline const std::string* row(const State& s, std::string_view key) {
    const Block* b = findBlock(s, blockName);
    return b ? findRow(*b, key) : nullptr;
}
inline bool isZones(const State& s) { return s.order == Order::allMaps && row(s, "Mode") && *row(s, "Mode") == "1"; }
// Every row goes through the block rules of career::set: a row the save refuses would make the whole company unsavable.
inline bool setRow(Block& b, std::string_view key, std::string value) { return set(b, key, value); }
inline void dropRow(Block& b, std::string_view key) {
    std::erase_if(b.rows, [&](const auto& r) { return r.first == key; });
}
inline std::vector<std::string> listOf(const Block& b, std::string_view prefix, std::size_t most) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < most; ++i)
        if (const auto* v = findRow(b, std::string(prefix) + std::to_string(i))) out.push_back(*v);
    return out;
}
inline void setList(Block& b, std::string_view prefix, std::size_t most, std::vector<std::string> items) {
    for (std::size_t i = 0; i < most; ++i) dropRow(b, std::string(prefix) + std::to_string(i));
    if (items.size() > most) items.erase(items.begin(), items.end() - static_cast<std::ptrdiff_t>(most));
    for (std::size_t i = 0; i < items.size(); ++i) setRow(b, std::string(prefix) + std::to_string(i), std::move(items[i]));
}
// A line of the block survives the FIT grammar: no quote, no '[' or '=', no control character, a sane length.
inline std::string clean(std::string text) {
    for (char& c : text) if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f || c == '"' || c == '[' || c == '=') c = ' ';
    if (text.size() > 200) text.resize(200);
    return text;
}

inline long month(const State& s) { return std::max(0L, s.day) / std::max(1L, world().clock.monthDays); }
inline std::string nameOf(std::string_view system) {
    for (const auto& s : world().sector.systems) if (s.id == system && !s.name.empty()) return s.name;
    const auto known = findSector(system);
    return known ? std::string(known->name) : std::string(system);
}
inline std::vector<Zone> zoneList(const State& s) {
    auto z = zones(world().sector, world().clock, s.seed, month(s));
    if (!z) return {};
    for (auto& zone : *z)
        if (const auto* v = row(s, "Lv_" + zone.system)) {
            long level = 0;
            if (std::from_chars(v->data(), v->data() + v->size(), level).ec == std::errc{}) zone.level = std::clamp(level, 1L, 6L);
        }
    return *z;
}
inline std::optional<Zone> zoneAt(const State& s, std::string_view system) {
    for (auto& z : zoneList(s)) if (z.system == system) return z;
    return std::nullopt;
}
inline std::string keyOf(const State& s, const Contract& c) {
    return s.location + "@" + std::to_string(month(s)) + "/" + completedKey(Order::allMaps, c.source.mod, c.source.mission);
}
// What the block stores of an offer's key: a pack folder or a map file may hold '[' or '=' or be long, the block takes neither.
inline std::string tagOf(std::string_view key) {
    std::uint64_t h = 1469598103934665603ull;
    for (const unsigned char c : key) h = (h ^ c) * 1099511628211ull;
    return std::format("{:016x}", h);
}
inline bool consumed(const State& s, std::string_view key) {
    const Block* b = findBlock(s, blockName);
    if (!b) return false;
    const auto used = listOf(*b, "Used", maxUsed);
    return std::find(used.begin(), used.end(), tagOf(key)) != used.end();
}
inline const std::vector<MissionBv>& bvRows() {
    static const std::vector<MissionBv> rows = [] {
        std::vector<MissionBv> out;
        for (std::size_t i = 0; i < difficulty::kMissions.size(); ++i) out.push_back({std::format("mc2_{:02}", i + 1), difficulty::kMissions[i].bv, {}});
        return out;
    }();
    return rows;
}

struct Board { std::vector<ZoneOffer> offers; std::optional<Zone> zone; bool outside = false; };
// The offers of the zone the company stands in; outside a zone one or two small ones (a level 1 figure), so the company always has a choice.
// An offer the company consumed never comes back: the board is drawn again with its map counted as played, and never left empty by that.
inline Board board(const State& s) {
    Board out;
    Zone zone{s.location, {}, {}, 1, month(s)};
    if (auto here = zoneAt(s, s.location)) { zone = *here; out.zone = here; }
    else out.outside = true;
    std::vector<std::string> won = s.completed;
    ZoneInputs in;
    in.seed = s.seed; in.month = month(s); in.day = s.day; in.nextId = s.nextId;
    in.maps = world().maps; in.bv = bvRows(); in.lightestOwned = world().lightest;
    std::vector<ZoneOffer> first;
    for (int round = 0; round < 4; ++round) {
        in.won = won;
        auto drawn = offers(zone, in).offers;
        if (round == 0) first = drawn;
        std::vector<ZoneOffer> kept;
        for (auto& o : drawn) {
            if (consumed(s, o.key)) won.push_back(completedKey(Order::allMaps, o.contract.source.mod, o.contract.source.mission));
            else kept.push_back(std::move(o));
        }
        if (kept.size() == drawn.size() || round == 3) { out.offers = std::move(kept); break; }
    }
    if (out.offers.empty()) out.offers = std::move(first);
    if (out.outside && out.offers.size() > 2) out.offers.resize(2);
    return out;
}

inline std::string titleOf(const ZoneOffer& o) { return o.contract.source.title.empty() ? o.contract.source.mission : o.contract.source.title; }
inline std::vector<std::string> changeLines(const State& s) {
    const Block* b = findBlock(s, blockName);
    return b ? listOf(*b, "Line", maxLines) : std::vector<std::string>{};
}
inline std::string joined(const std::vector<std::string>& items) {
    std::string out;
    for (const auto& i : items) out += (out.empty() ? "" : ", ") + i;
    return out.empty() ? "none" : out;
}

// Steps of the career table.
inline void started(State& s, const Start& at) {
    if (!at.zones || at.order != Order::allMaps) return;
    if (Block* b = blockFor(s, blockName)) setRow(*b, "Mode", "1");
}
inline void signedOffer(State& s, const Contract& c) {
    if (!isZones(s)) return;
    const auto zone = zoneAt(s, s.location);
    const std::string key = keyOf(s, c), where = s.location;
    const long level = zone ? zone->level : 0;   // 0: signed outside a zone, no level moves
    if (Block* b = findBlock(s, blockName)) {
        setRow(*b, "Sign_key", tagOf(key));
        setRow(*b, "Sign_zone", where);
        setRow(*b, "Sign_level", std::to_string(level));
    }
}
inline void cancelled(State& s) {
    if (Block* b = findBlock(s, blockName)) for (const char* k : {"Sign_key", "Sign_zone", "Sign_level"}) dropRow(*b, k);
}
// Runs once: the signing rows it reads are dropped by it.
inline void settled(State& s, const Settled& done) {
    if (!isZones(s) || !row(s, "Sign_key")) return;
    const std::string tag = *row(s, "Sign_key"), where = row(s, "Sign_zone") ? *row(s, "Sign_zone") : s.location;
    long level = 0;
    if (const auto* v = row(s, "Sign_level")) std::from_chars(v->data(), v->data() + v->size(), level);
    State prev = s;   // the board as the company saw it when it signed
    prev.day = std::max(0L, s.day - (s.contract ? s.contract->days : 0L));
    if (done.won && s.contract && !prev.completed.empty() &&
        prev.completed.back() == completedKey(Order::allMaps, s.contract->source.mod, s.contract->source.mission)) prev.completed.pop_back();
    const auto before = board(prev).offers;
    Block* b = findBlock(s, blockName);
    if (!b) return;
    const long now = level > 0 ? settledLevel(level, done.won) : 0;
    if (level > 0) setRow(*b, "Lv_" + where, std::to_string(now));
    auto used = listOf(*b, "Used", maxUsed);
    used.push_back(tag);
    setList(*b, "Used", maxUsed, std::move(used));
    for (const char* k : {"Sign_key", "Sign_zone", "Sign_level"}) dropRow(*b, k);
    const auto after = board(s).offers;
    std::vector<std::string> left, came;
    const auto has = [](const std::vector<ZoneOffer>& v, const std::string& k) { return std::any_of(v.begin(), v.end(), [&](const ZoneOffer& o) { return o.key == k; }); };
    for (const auto& o : before) if (!has(after, o.key)) left.push_back(titleOf(o));
    for (const auto& o : after) if (!has(before, o.key)) came.push_back(titleOf(o));
    auto lines = listOf(*b, "Line", maxLines);
    // The contract itself settles only what the map's own goals do not pay: the offer's figure is the whole pay.
    long whole = 0;
    for (const auto& o : before) if (tagOf(o.key) == tag) whole = o.advertised;
    const std::string paid = whole > 0 ? std::format(" Pay {} in all, mission goals included.", whole) : std::string();
    lines.push_back(clean(level > 0 ? std::format("Day {}: {} level {} to {} ({}).{}", done.day, nameOf(where), level, now, done.won ? "won" : "lost", paid)
                                    : std::format("Day {}: outside a war zone, no level moved ({}).{}", done.day, done.won ? "won" : "lost", paid)));
    lines.push_back(clean("Offers left: " + joined(left) + "; came: " + joined(came) + "."));
    setList(*b, "Line", maxLines, std::move(lines));
}
}   // namespace mc2::career::zg

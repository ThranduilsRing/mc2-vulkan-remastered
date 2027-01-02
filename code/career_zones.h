#pragma once
// Career War Zones as pure rules: which systems of the sector are at war in a month, and the three offers of one zone. Whole numbers only
// (percent, days, C-bills); no clock, no pointer order: the same seed and month give the same zones and offers on every PC and after a reload,
// whatever order the inputs come in. Nothing is stored here. The strength of a mission comes in as rows; a mission without a row is unknown.
#include "career_catalog.h"
#include "career_sector.h"
#include "career_threat.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace mc2::career {
namespace zones_detail {
constexpr long minLevel = 1, maxLevel = 6;
struct Range { long low, high; };
// The six steps of threat (QUIET, SKIRMISH, CONTESTED, HEAVY, FRONT LINE, ALL-OUT): the figure of a zone lies inside the step of its level.
inline constexpr std::array<Range, 6> stepRange{{{3500, 6000}, {6000, 12000}, {12000, 25000}, {25000, 45000}, {45000, 65000}, {65000, 72000}}};
constexpr long minStrength = 70, maxStrength = 150;
constexpr long minDays = 6, spanDays = 9;          // 6 to 14
constexpr long minOpen = 20, spanOpen = 41;        // open until day + 20 to 60
constexpr long minEpisode = 2, spanEpisode = 3;    // a zone of a sector without sides lasts 2 to 4 months

inline std::uint64_t keyOf(long seed, std::string_view system, long month, std::uint64_t salt) {
    std::uint64_t h = splitmix(static_cast<std::uint64_t>(seed) * 0x100000001b3ull + salt);
    for (unsigned char c : system) h = splitmix(h ^ c);
    return splitmix(h ^ static_cast<std::uint64_t>(month) * 0x9e3779b1ull);
}
inline bool tagged(const SectorSystem& s, std::string_view tag) {
    return std::any_of(s.tags.begin(), s.tags.end(), [&](const std::string& t) { return story_detail::lower(t) == tag; });
}
inline long levelOf(long seed, std::string_view system, long month) { return minLevel + static_cast<long>(keyOf(seed, system, month, 0x21) % static_cast<std::uint64_t>(maxLevel)); }
}   // namespace zones_detail

struct Zone { std::string system, sideA, sideB; long level = 1; long month = 0; bool operator==(const Zone&) const = default; };
struct MissionBv { std::string mission; long bv = 0; std::string pack; };   // pack "" = the base game; no row = unknown
struct ZoneOffer {
    Contract contract;          // level and light stay 0; payout is the part of `advertised` the contract itself pays (Terms adjusts this one)
    long strength = 100;        // percent of the mission's battle value
    long targetBv = 0;
    bool asAuthored = false;    // the mission is flown as authored: 100 percent, or its strength is unknown
    long openUntil = 0;         // career day
    std::string against;        // the side it is flown against; "" in a sector without sides
    long advertised = 0;        // total compensation shown: the threat pay, never below minMissionPay
    long level = 1;             // the zone's level when offered
    std::string key;            // stable: system, month and the mission
};
struct ZoneInputs {
    long seed = 1, month = 0, day = 0, nextId = 1;
    std::span<const std::string> won;        // completedKey of every mission won
    std::span<const CareerMap> maps;
    std::span<const MissionBv> bv;
    double lightestOwned = 0;                // tons
    threat::Params params;                   // scatter and pay; the defaults are the documented ones
};
struct ZoneBoard { std::vector<ZoneOffer> offers; std::string shortage; };

// The systems at war in `month` (months since the clock's start year). A system with Side rows is at war while two of its sides stand that month;
// a sector without any Side row draws two or three of its systems, each keeping its zone for 2 to 4 months. A dated sector can have fewer than two.
inline std::expected<std::vector<Zone>, std::string> zones(const Sector& sector, const SectorClock& clock, long seed, long month) {
    using namespace zones_detail;
    month = std::max(month, 0L);
    std::vector<Zone> out;
    const bool dated = std::any_of(sector.systems.begin(), sector.systems.end(), [](const SectorSystem& s) { return !s.sides.empty(); });
    if (dated) {
        const Date d{clock.startYear + month / 12, month % 12 + 1, 1};
        for (const auto& sys : sector.systems) {
            if (tagged(sys, "no_war") || tagged(sys, "no_contracts")) continue;
            std::vector<const SideRow*> active;
            for (const auto& r : sys.sides) if (r.from <= d && d < r.to && r.share > 0) active.push_back(&r);
            if (active.size() < 2) continue;
            std::sort(active.begin(), active.end(), [](const SideRow* a, const SideRow* b) { return a->share != b->share ? a->share > b->share : a->power < b->power; });
            out.push_back({sys.id, active[0]->power, active[1]->power, levelOf(seed, sys.id, month), month});
        }
        return out;
    }
    std::vector<std::size_t> eligible;
    for (std::size_t i = 0; i < sector.systems.size(); ++i)
        if (!tagged(sector.systems[i], "no_war") && !tagged(sector.systems[i], "no_contracts")) eligible.push_back(i);
    if (eligible.size() < 2) return std::unexpected("the sector has fewer than two systems that may be at war: it cannot hold two War Zones");
    struct Slot { long end = 0; std::size_t system = 0; bool first = true; };
    const std::size_t count = std::min<std::size_t>(2 + keyOf(seed, {}, 0, 0x5107) % 2, eligible.size());
    std::vector<Slot> slots(count);
    for (long m = 0; m <= month; ++m) {
        std::vector<std::size_t> last;   // what was at war the month before
        if (m > 0) for (const auto& s : slots) last.push_back(s.system);
        for (std::size_t k = 0; k < count; ++k) {
            if (m != slots[k].end) continue;
            // Other slots keep their systems; a system another slot just left is not taken over, so no run of months is longer than an episode.
            // Ends never fall on the same month, so a free system is always left. Only a sector with as many systems as slots must repeat.
            std::vector<std::size_t> pool, fresh;
            for (const std::size_t e : eligible) {
                bool taken = false;
                for (std::size_t j = 0; j < count; ++j) taken = taken || (j != k && !slots[j].first && slots[j].system == e && slots[j].end > m);
                if (taken) continue;
                pool.push_back(e);
                if (std::find(last.begin(), last.end(), e) == last.end()) fresh.push_back(e);
            }
            const auto& from = fresh.empty() ? pool : fresh;
            const std::uint64_t r = keyOf(seed, {}, m, 0xe915ull + k);
            std::vector<long> lengths;
            for (long len = slots[k].first ? 1 : minEpisode; len <= (slots[k].first ? 4 : minEpisode + spanEpisode - 1); ++len) {
                bool clash = false;
                for (std::size_t j = 0; j < count; ++j) clash = clash || (j != k && slots[j].end == m + len);
                if (!clash) lengths.push_back(len);
            }
            if (lengths.empty()) lengths.push_back(minEpisode);
            slots[k].system = from[r % from.size()];
            slots[k].end = m + lengths[(r >> 20) % lengths.size()];
            slots[k].first = false;
        }
    }
    std::vector<std::size_t> now;
    for (const auto& s : slots) now.push_back(s.system);
    std::sort(now.begin(), now.end());
    for (const std::size_t i : now) out.push_back({sector.systems[i].id, {}, {}, levelOf(seed, sector.systems[i].id, month), month});
    return out;
}

// The level after a mission in the zone: one up when won, one down when lost, inside 1 to 6.
inline long settledLevel(long level, bool won) { return std::clamp(level + (won ? 1 : -1), zones_detail::minLevel, zones_detail::maxLevel); }

// Three offers at 60, 100 and 150 percent of the zone's figure. The first is a map the company's own lance can fly.
inline ZoneBoard offers(const Zone& zone, const ZoneInputs& in) {
    using namespace zones_detail;
    ZoneBoard board;
    const long level = std::clamp(zone.level, minLevel, maxLevel);
    const Range range = stepRange[static_cast<std::size_t>(level - 1)];
    const long figure = range.low + static_cast<long>(keyOf(in.seed, zone.system, in.month, 0xf16) % static_cast<std::uint64_t>(range.high - range.low + 1));
    const auto targets = threat::scatter(in.params, figure);

    struct Candidate { const CareerMap* map; bool known, won; long bv; std::string key; };
    std::vector<Candidate> all;
    for (const auto& m : in.maps) {
        if (m.pack.empty() && m.dropLimit < in.lightestOwned) continue;   // a base map its lance cannot be brought to; a pack's employer brings the mechs
        Candidate c{&m, false, false, 0, completedKey(Order::allMaps, m.pack, m.mission)};
        for (const auto& row : in.bv) if (row.bv > 0 && completedKey(Order::allMaps, row.pack, row.mission) == c.key) c.known = true, c.bv = row.bv;
        c.won = std::any_of(in.won.begin(), in.won.end(), [&](const std::string& w) { return mc2::str::iequals(w, c.key); });
        all.push_back(std::move(c));
    }
    std::vector<bool> used(all.size(), false);
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const long target = static_cast<long>(targets[i]);
        struct Pick { std::size_t at; int rank; long dist, strength, tbv; };
        std::optional<Pick> best;
        for (std::size_t a = 0; a < all.size(); ++a) {
            const Candidate& c = all[a];
            if (used[a] || (i == 0 && !c.map->pack.empty())) continue;   // a pack map comes with the employer's mechs: not the own lance
            Pick p{a, c.known ? (c.won ? 1 : 0) : 2, 0, 100, target};
            if (c.known) {
                p.strength = std::clamp(target * 100 / c.bv, minStrength, maxStrength);
                p.tbv = c.bv * p.strength / 100;
                p.dist = std::abs(p.tbv - target);
            }
            const auto order = [&](const Pick& x) { return std::tie(x.rank, x.dist, all[x.at].key); };
            if (!best || order(p) < order(*best)) best = p;
        }
        if (!best) {
            if (board.shortage.empty()) board.shortage = i == 0 ? "no map the company's own lance can fly" : "fewer than three maps to offer";
            continue;
        }
        used[best->at] = true;
        const Candidate& c = all[best->at];
        const std::uint64_t r = keyOf(in.seed, c.key, in.month, 0xc0de);
        ZoneOffer o;
        o.strength = best->strength; o.targetBv = best->tbv; o.asAuthored = !c.known || best->strength == 100;
        o.level = level;
        o.key = zone.system + "@" + std::to_string(in.month) + "/" + c.key;
        const bool pack = !c.map->pack.empty();
        o.advertised = std::min(maxFee, std::max(minMissionPay, static_cast<long>(threat::pay(in.params, o.targetBv, 100))));
        o.contract.id = in.nextId;
        o.contract.days = minDays + static_cast<long>((r >> 16) % spanDays);
        o.openUntil = in.day + minOpen + static_cast<long>((r >> 32) % spanOpen);
        auto& s = o.contract.source;
        s.mod = c.map->pack; s.mission = c.map->mission; s.title = c.map->title; s.campaign = std::string(homeCampaign);
        s.objective = std::string(pack ? packObjective : campaignObjective);
        // A stock map's objectives are paid by the campaign at home: the contract only tops them up. A pack's map pays into the employer's budget.
        s.payout = pack ? o.advertised : std::max(0L, o.advertised - static_cast<long>(c.map->objectivePay));
        if (!zone.sideA.empty()) {
            const bool flip = (r & 1) != 0;
            s.employer = flip ? zone.sideB : zone.sideA;
            o.against = flip ? zone.sideA : zone.sideB;
        } else {
            s.employer = std::string(employers[(r >> 8) % employers.size()]);
        }
        board.offers.push_back(std::move(o));
    }
    return board;
}
}   // namespace mc2::career

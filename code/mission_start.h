// mission_start.h -- the ONE record of what is decided before the first simulation step.
//
// WHY: career remix, co-op lances, match rules, TechScript, unit AI and the importers' campaigns each planned their own record,
// their own hello field and their own place in the save. They are sections of this record instead.
// THREE STATES, never mixed: a PENDING offer (a lobby may still change it), the ACCEPTED start (this record, constant from
// acceptance to teardown; rules are published and generators seeded only after it), and the RESOLVED battle (what the load made).
// RULES: a section nobody filled is not written, so a plain mission is one small section and a record has exactly one encoding.
// A record that is not valid can neither be written nor read. What a record says is a DECISION; that both PCs hold the same
// files and the same build is proven elsewhere (net/session.h Identity), never by this record.
// Growing: a new field or a new meaning of an old field raises its section's row in `sections`; serialize reads the stored version
// from Archive::sectionVersion and gives older bodies their defaults; a game that meets a newer section refuses (newerSection).
// Design and the order of events from menu to first step: A:/Games/mc2-ops/results/foundation-1231.md.
// Header-only over save::Archive; no engine headers.
#pragma once

#include "save_archive.h"
#include "../mclib/mission_kind.h"

#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::start {

using save::Archive;
using save::Bytes;
using save::Digest;

inline constexpr std::size_t maxRecordBytes = 16 * 1024;
inline constexpr std::uint32_t recordMagic = 0x3154534d;   // MST1, little endian fields
inline constexpr std::uint32_t noCommander = 0xffffffffu;
inline constexpr std::uint32_t maxMissionName = 79;        // Mission::missionFileName[80] (code/mission.h); a lobby has its own, shorter limit

enum class Section : std::uint16_t { Mission = 1, Mode = 2, Rules = 3, Deployment = 4, Remix = 5, Campaign = 6 };
struct SectionRow { Section id; std::uint16_t version; std::string_view name, order; };
// One row per section, ids rising by one. A new field or a new meaning: raise `version` and name the order. A new section: the next row.
inline constexpr SectionRow sections[] = {
    {Section::Mission, 1, "mission", "2140"},
    {Section::Mode, 1, "mode", "2140"},
    {Section::Rules, 1, "game rules", "2140"},
    {Section::Deployment, 1, "lance lists", "2140"},
    {Section::Remix, 1, "mission plan", "2140"},
    {Section::Campaign, 1, "campaign state", "2140"},
};
constexpr bool sectionsDense() {
    std::uint16_t next = 1;
    for (const auto& row : sections)
        if (static_cast<std::uint16_t>(row.id) != next++ || row.version == 0) return false;
    return true;
}
static_assert(sectionsDense());
constexpr const SectionRow* sectionRow(std::uint16_t id) {
    return id >= 1 && id <= std::size(sections) ? &sections[id - 1] : nullptr;
}

inline void text(Archive& a, std::string& value, std::uint32_t cap) {
    Bytes bytes(value.begin(), value.end());
    a.sequence(bytes, cap);
    if (a.reading() && a.good()) value.assign(bytes.begin(), bytes.end());
}

// Which mission, and which engine rules its campaign's pack needs (kind::mounted of the mounted campaign mod: ONE source).
// In a match the host's kind travels; the step never reads a mod's name.
struct Mission {
    std::string name;
    std::uint32_t seed = 0;
    mc2::kind::Kind kind;   // qualified: the member is named like the namespace
    void serialize(Archive& a) { text(a, name, maxMissionName); a(seed, kind.rules); }
    bool operator==(const Mission&) const = default;
};

enum class Frame : std::uint8_t { Single, Campaign, Career };
struct Mode {
    Frame frame = Frame::Single;
    std::uint8_t seats = 1;   // human players: 1 or 2
    bool coop = false;        // two seats on one side, each with an own lance
    void serialize(Archive& a) {
        auto value = static_cast<std::uint8_t>(frame);
        a(value, seats, coop);
        if (a.good() && value > 2) a.reject("mode");
        frame = static_cast<Frame>(value);
    }
    bool operator==(const Mode&) const = default;
};

// The host's values for a match. Empty in solo play, which publishes its rules as before.
struct Rules {
    std::uint32_t difficulty = 1, unlimitedAmmo = 1;
    std::string text;         // every travelling rule written out (code/game_rules.h), one parser on both PCs
    std::uint8_t unitAi = 0;  // 0 stock, 1 TechBrain: what the host's own decision gave AFTER it published `text`; the guest must arrive at the same
    void serialize(Archive& a) { a(difficulty, unlimitedAmmo); start::text(a, text, 4096); a(unitAi); }
    bool operator==(const Rules&) const = default;
};

// One mech of a lance. Names are resolved by each PC in its own verified content. A campaign mech travels as NUMBERS ONLY
// (no file bytes, no serialized game object): converted files never enter a record.
struct Unit {
    struct Part {
        std::uint16_t component = 0;
        std::uint8_t x = 0, y = 0;
        void serialize(Archive& a) { a(component, x, y); }
        bool operator==(const Part&) const = default;
    };
    std::string variant, pilot;
    std::array<std::uint32_t, 3> colours{};
    std::vector<Part> loadout;               // a customised mech's components; empty = the variant as it is defined
    std::vector<std::uint16_t> armor;        // points per location as it stands in the company; empty = whole
    std::vector<std::uint16_t> pilotValues;  // skills and rank in the pilot file's order; empty = the pilot as defined
    void serialize(Archive& a) {
        text(a, variant, 64);
        text(a, pilot, 64);
        a(colours);
        a.sequence(loadout, 64);
        a.sequence(armor, 16);
        a.sequence(pilotValues, 16);
    }
    bool operator==(const Unit&) const = default;
};
struct Seat {
    std::uint32_t givenQuarters = 0;   // unused tons handed to the partner, in quarter tons
    std::vector<Unit> units;           // spawn order; at most 4
    void serialize(Archive& a) { a(givenQuarters); a.sequence(units, 4); }
    bool operator==(const Seat&) const = default;
};
struct Deployment {
    std::uint8_t multiplierHalves = 3;   // 2, 3 or 4: the drop weight times 1, 1.5 or 2
    std::uint32_t dropWeight = 0;        // tons the host's campaign allows (purchased capacity included); 0 = the mission's own
    std::array<Seat, 2> seats;           // seat 0 is the host
    std::vector<std::string> reservePilots;
    void serialize(Archive& a) {
        a(multiplierHalves, dropWeight, seats);
        a.sequence(reservePilots, 16, [](Archive& archive, std::string& pilot) { text(archive, pilot, 64); });
    }
    bool operator==(const Deployment&) const = default;
};

// One authored mission played new: what the contract SIGNED. Which units the planner then picks is not known at signing (squad
// alternatives depend on difficulty and the mission's own draws): that is Resolved::enemies, computed at load by both PCs.
struct Remix {
    struct Entry {
        std::uint32_t group = 0, value = 0;
        void serialize(Archive& a) { a(group, value); }
        bool operator==(const Entry&) const = default;
    };
    std::uint16_t strength = 100;             // percent of the authored enemy force
    std::uint16_t planner = 0;                // the planner's own version: same record, same facts, same planner = same units
    std::vector<Entry> directions, styles;    // per enemy group, groups rising: entry set id; unit AI style id
    std::uint8_t supportKind = 0, supportCount = 0, light = 0, weather = 0, side = 0;
    std::string biome, season;
    std::uint16_t clauses = 0;
    void serialize(Archive& a) {
        a(strength, planner);
        a.sequence(directions, 64);
        a.sequence(styles, 64);
        a(supportKind, supportCount, light, weather, side);
        text(a, biome, 32);
        text(a, season, 32);
        a(clauses);
    }
    bool operator==(const Remix&) const = default;
};

// What a hosted campaign's scripts read of the HOST's campaign. Absent in a single mission and a plain match (their slots start cleared).
struct Campaign {
    std::vector<std::int32_t> values;   // the script slots, in slot order
    std::vector<std::string> events;    // named events that already happened, sorted
    void serialize(Archive& a) {
        a.sequence(values, 16);
        a.sequence(events, 64, [](Archive& archive, std::string& event) { text(archive, event, 48); });
    }
    bool operator==(const Campaign&) const = default;
};

struct Record {
    Mission mission;
    Mode mode;
    Rules rules;
    Deployment deployment;
    Remix remix;
    Campaign campaign;
    bool operator==(const Record&) const = default;
};

// A plain record changes NOTHING outside itself: no save block, nothing folded into a hash, no replay field. Stock, MC1 and MW4
// missions, alone or in their campaigns, are plain (a campaign or career frame alone does not make a record extended).
inline bool plain(const Record& record) {
    return record.mode.seats == 1 && record.rules == Rules{} && record.deployment == Deployment{} && record.remix == Remix{} &&
           record.campaign == Campaign{};
}

namespace detail {
constexpr bool nameByte(unsigned char c) {
    return c >= 0x20 && c < 0x7f && std::string_view("/\\:*?\"<>|").find(static_cast<char>(c)) == std::string_view::npos;
}
inline bool name(std::string_view value, std::size_t most) {
    if (value.empty() || value.size() > most) return false;
    for (const unsigned char c : value)
        if (!nameByte(c)) return false;
    return true;
}
inline bool rising(const std::vector<Remix::Entry>& entries) {
    for (std::size_t i = 1; i < entries.size(); ++i)
        if (entries[i].group <= entries[i - 1].group) return false;
    return true;
}
}   // namespace detail

// Empty when the record can be a start, else what is wrong. Every record that is built, received or loaded passes here: encode
// and decode both call it, so neither an invalid record nor its digest can exist. (Tons and content lookups: start::check, order 2008.)
inline std::string_view invalid(const Record& r) {
    if (!detail::name(r.mission.name, maxMissionName)) return "mission name";
    if ((r.mission.kind.rules & ~kind::allRules) != 0) return "mission kind";
    if (r.mode.seats < 1 || r.mode.seats > 2 || (r.mode.coop && r.mode.seats != 2)) return "mode";
    if (r.rules.unitAi > 1) return "unit ai";
    for (const unsigned char c : r.rules.text)
        if (c != '\n' && (c < 0x20 || c >= 0x7f)) return "rules text";
    if (!(r.deployment == Deployment{})) {
        if (!r.mode.coop) return "lance lists without co-op";
        if (r.deployment.multiplierHalves < 2 || r.deployment.multiplierHalves > 4) return "multiplier";
        std::vector<std::string_view> pilots(r.deployment.reservePilots.begin(), r.deployment.reservePilots.end());
        for (const auto& seat : r.deployment.seats)
            for (const auto& unit : seat.units) {
                if (!detail::name(unit.variant, 64)) return "variant name";
                pilots.push_back(unit.pilot);
            }
        for (std::size_t i = 0; i < pilots.size(); ++i) {
            if (!detail::name(pilots[i], 64)) return "pilot name";
            for (std::size_t j = 0; j < i; ++j)
                if (pilots[j] == pilots[i]) return "pilot twice";
        }
    }
    if (!(r.remix == Remix{})) {
        if (r.mode.frame != Frame::Career) return "mission plan without a career";
        if (r.remix.strength == 0 || r.remix.strength > 1000) return "strength";
        if (!detail::rising(r.remix.directions) || !detail::rising(r.remix.styles)) return "group order";
    }
    if (!(r.campaign == Campaign{}) && r.mode.frame == Frame::Single) return "campaign state without a campaign";
    return {};
}

// What the load made of the record, taken once, immediately before the first step, after EVERY source of units (parts, the
// company's lance, a top-up) and after groups are bound. Each PC computes it; it is compared, never sent ahead. That the two
// whole battles are equal is proven by the state hash of step 1, which exists already: this struct only adds what that hash cannot say.
struct Resolved {
    std::uint8_t version = 1;                                           // of this struct's own layout
    std::array<std::uint32_t, 2> commander{noCommander, noCommander};   // per seat
    Digest enemies{};   // part id, object type, variant of every unit that is not a seat's, in part order: the career's plan as built
    void serialize(Archive& a) {
        a(version);
        if (a.good() && version != 1) { a.reject("resolved_version"); return; }
        a(commander, enemies);
    }
    bool operator==(const Resolved&) const = default;
};

namespace detail {
template<class T>
void put(Archive& out, Section id, const T& value) {
    if (value == T{}) return;
    auto number = static_cast<std::uint16_t>(id);
    auto version = sectionRow(number)->version;
    Archive body;
    body.sectionVersion = version;
    T copy = value;
    body(copy);
    if (!body.good()) { out.reject("section"); return; }
    Bytes bytes = body.bytes();
    out(number, version);
    out.sequence(bytes, static_cast<std::uint32_t>(maxRecordBytes));
}
// `version` is the one the body was WRITTEN with: serialize reads it from Archive::sectionVersion and defaults what came later.
template<class T>
bool take(std::span<const std::uint8_t> bytes, T& value, std::uint16_t version) {
    Archive body(bytes);
    body.sectionVersion = version;
    body(value);
    return body.finish() && !(value == T{});   // an empty section is never written: one encoding per record
}
}   // namespace detail

// Empty when the record is not valid or a field is over its bound: such a record has no bytes and no digest.
inline Bytes encode(const Record& record) {
    if (!invalid(record).empty()) return {};
    Archive out;
    auto magic = recordMagic;
    out(magic);
    detail::put(out, Section::Mission, record.mission);
    detail::put(out, Section::Mode, record.mode);
    detail::put(out, Section::Rules, record.rules);
    detail::put(out, Section::Deployment, record.deployment);
    detail::put(out, Section::Remix, record.remix);
    detail::put(out, Section::Campaign, record.campaign);
    return out.good() && out.bytes().size() <= maxRecordBytes ? out.bytes() : Bytes{};
}

inline std::string newerSection(std::string_view name) {
    return "The other game is newer than this one (" + std::string(name) + "). Install the same version on both PCs.";
}

// Empty on success, else the reason; `record` is changed only on success, and then it is valid.
inline std::string decode(std::span<const std::uint8_t> bytes, Record& record) {
    static constexpr std::string_view malformed = "malformed mission start";
    if (bytes.size() > maxRecordBytes) return std::string(malformed);
    Archive in(bytes);
    std::uint32_t magic = 0;
    in(magic);
    if (!in.good() || magic != recordMagic) return std::string(malformed);
    Record read;
    std::uint16_t previous = 0;
    while (in.good() && in.remaining() != 0) {
        std::uint16_t number = 0, version = 0;
        in(number, version);
        if (!in.good() || number <= previous || version == 0) return std::string(malformed);
        previous = number;
        const auto* row = sectionRow(number);   // judged before a byte of the body is read
        if (!row) return newerSection("a part this version does not know");
        if (version > row->version) return newerSection(row->name);
        Bytes body;
        in.sequence(body, static_cast<std::uint32_t>(maxRecordBytes));
        if (!in.good()) return std::string(malformed);
        bool ok = false;
        switch (row->id) {
        case Section::Mission: ok = detail::take(body, read.mission, version); break;
        case Section::Mode: ok = detail::take(body, read.mode, version); break;
        case Section::Rules: ok = detail::take(body, read.rules, version); break;
        case Section::Deployment: ok = detail::take(body, read.deployment, version); break;
        case Section::Remix: ok = detail::take(body, read.remix, version); break;
        case Section::Campaign: ok = detail::take(body, read.campaign, version); break;
        }
        if (!ok) return std::string(malformed);
    }
    if (!in.finish() || !invalid(read).empty()) return std::string(malformed);
    record = std::move(read);
    return {};
}

// What both games compare and what an extended mission folds into the hash of step 1. None for a record that cannot be written:
// a start without a digest must be refused before anything is published.
inline std::optional<Digest> digest(const Record& record) {
    const auto bytes = encode(record);
    if (bytes.empty()) return std::nullopt;
    return save::sha256(bytes);
}
inline Digest digest(const Resolved& resolved) {
    Archive out;
    Resolved copy = resolved;
    out(copy);
    return save::sha256(out.bytes());
}

// The first section in which two records differ, in table order.
inline std::optional<Section> firstDifference(const Record& a, const Record& b) {
    if (!(a.mission == b.mission)) return Section::Mission;
    if (!(a.mode == b.mode)) return Section::Mode;
    if (!(a.rules == b.rules)) return Section::Rules;
    if (!(a.deployment == b.deployment)) return Section::Deployment;
    if (!(a.remix == b.remix)) return Section::Remix;
    if (!(a.campaign == b.campaign)) return Section::Campaign;
    return std::nullopt;
}

// The player's sentence for a match that is refused because the two records differ in this section.
constexpr std::string_view differs(Section section) {
    switch (section) {
    case Section::Mission: return "The two games are not starting the same mission.";
    case Section::Mode: return "One game is set to co-op and the other is not.";
    case Section::Rules: return "The two games have different game rules.";
    case Section::Deployment: return "The two games have different lance lists.";
    case Section::Remix: return "The two games have a different mission plan.";
    case Section::Campaign: return "The two games have a different campaign state.";
    }
    return "The two games do not start the same way.";
}

}   // namespace mc2::start

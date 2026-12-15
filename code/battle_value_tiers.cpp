#include "battle_value_tiers.h"

#include <algorithm>
#include <cmath>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <map>
#include <sstream>
#include <string>

namespace mc2bv::tiers {
namespace {

// One data row: the "l"/"f"/"st" tag and the raw value text after '='.
// Strings are double-quoted with no escapes, and a numeric tag must match the key's kind (unlike
// mc2bv::readProfile, which lets l and f stand in for each other): the table is generated, never
// hand-authored, so the strict form is the contract.
struct Row {
    std::string kind;
    std::string value;
};
using Section = std::map<std::string, Row, std::less<>>;

// "//" starts a comment, except inside a quoted string value.
std::string_view withoutComment(std::string_view line) {
    bool quoted = false;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        if (line[i] == '"')
            quoted = !quoted;
        else if (!quoted && line[i] == '/' && line[i + 1] == '/')
            return line.substr(0, i);
    }
    return line;
}

std::string_view trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

// The whole token must parse; the C parsers need a terminated copy.
std::optional<long> parseLong(std::string_view token) {
    if (token.empty()) return std::nullopt;
    const std::string copy(token);
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(copy.c_str(), &end, 10);
    if (errno != 0 || end != copy.c_str() + copy.size()) return std::nullopt;
    return value;
}

std::optional<double> parseDouble(std::string_view token) {
    if (token.empty()) return std::nullopt;
    // from_chars is locale-independent (strtod follows LC_NUMERIC and stops at the '.' under a comma locale).
    double value = 0.0;
    const char* last = token.data() + token.size();
    const auto [end, ec] = std::from_chars(token.data(), last, value);
    if (ec != std::errc() || end != last || !std::isfinite(value)) return std::nullopt;
    return value;
}

const Row* rowFor(const Section& section, std::string_view key, std::string_view kind) {
    const auto it = section.find(key);
    if (it == section.end()) return nullptr;
    const auto& [name, row] = *it;
    return row.kind == kind ? &row : nullptr;
}

std::optional<long> longField(const Section& section, std::string_view key) {
    const Row* row = rowFor(section, key, "l");
    return row ? parseLong(row->value) : std::nullopt;
}

std::optional<double> doubleField(const Section& section, std::string_view key) {
    const Row* row = rowFor(section, key, "f");
    return row ? parseDouble(row->value) : std::nullopt;
}

std::optional<std::string> stringField(const Section& section, std::string_view key) {
    const Row* row = rowFor(section, key, "st");
    if (!row) return std::nullopt;
    const std::string& value = row->value;
    // The size floor rejects an empty "" name, id or tier: a nameless row is never valid.
    if (value.size() < 3 || value.front() != '"' || value.back() != '"' ||
        value.find('"', 1) != value.size() - 1)
        return std::nullopt;
    return value.substr(1, value.size() - 2);
}

// "Mech12" -> 12 for prefix "Mech"; nullopt for anything else.
// Sections are indexed by this number (their order in the file is free) and the indices must be
// exactly 0..count-1; the FITini-first and FITend-last framing is required.
std::optional<std::size_t> sectionIndex(std::string_view header, std::string_view prefix) {
    if (!header.starts_with(prefix)) return std::nullopt;
    const std::string suffix(header.substr(prefix.size()));
    if (suffix.empty() || suffix.size() > 9 || suffix.find_first_not_of("0123456789") != std::string::npos)
        return std::nullopt;
    return static_cast<std::size_t>(std::stoul(suffix));
}

using SectionIndex = std::map<std::size_t, const Section*>;

// The section numbered `i`, or nullptr when the numbering has a gap.
const Section* sectionAt(const SectionIndex& index, long i) {
    const auto it = index.find(static_cast<std::size_t>(i));
    if (it == index.end()) return nullptr;
    const auto& [number, section] = *it;
    return section;
}

} // namespace

std::optional<Table> readTable(std::istream& input) {
    std::map<std::string, Section> sections;
    Section* current = nullptr;
    bool sawIni = false, sawEnd = false;
    std::string line;
    while (std::getline(input, line)) {
        const std::string_view text = trimmed(withoutComment(line));
        if (text.empty()) continue;
        if (sawEnd) return std::nullopt;
        if (!sawIni) {
            if (text != "FITini") return std::nullopt;
            sawIni = true;
            continue;
        }
        if (text == "FITend") {
            sawEnd = true;
            continue;
        }
        if (text == "FITini") return std::nullopt;
        if (text.front() == '[') {
            if (text.size() < 3 || text.back() != ']') return std::nullopt;
            const std::string name(text.substr(1, text.size() - 2));
            if (name.find_first_of(" \t") != std::string::npos) return std::nullopt;
            const auto [at, inserted] = sections.emplace(name, Section{});
            if (!inserted) return std::nullopt;
            current = &sections.at(name);
            continue;
        }
        if (!current) return std::nullopt;
        std::istringstream row{std::string(text)};
        std::string kind, key, equals;
        if (!(row >> kind >> key >> equals) || equals != "=" ||
            (kind != "l" && kind != "f" && kind != "st"))
            return std::nullopt;
        std::string rest;
        std::getline(row, rest);
        const std::string value(trimmed(rest));
        if (value.empty() || (kind != "st" && value.find_first_of(" \t") != std::string::npos))
            return std::nullopt;
        const auto [entry, added] = current->emplace(key, Row{kind, value});
        if (!added) return std::nullopt;
    }
    if (!sawIni || !sawEnd) return std::nullopt;

    if (!sections.contains("Table")) return std::nullopt;
    const Section& head = sections.at("Table");
    // Exact key counts: a section carrying an unknown key has the wrong size, and one missing
    // a required key fails its field fetch below (the same trick as readProfile).
    if (head.size() != 17) return std::nullopt;
    const auto version = longField(head, "TableVersion");
    const auto referenceMechs = longField(head, "ReferenceMechs");
    const auto referenceMech = longField(head, "ReferenceMech");
    const auto referenceSkill = doubleField(head, "ReferenceSkill");
    const auto engagementShare = doubleField(head, "EngagementShare");
    const auto skillFloor = doubleField(head, "SkillFloor");
    const auto skillSpan = doubleField(head, "SkillSpan");
    const auto cbillsPerBv = doubleField(head, "CbillsPerBv");
    std::optional<double> ai[6];
    for (int i = 0; i < 6; ++i) ai[i] = doubleField(head, "AiMultiplier" + std::to_string(i));
    const auto tierCount = longField(head, "TierCount");
    const auto mechCount = longField(head, "MechCount");
    const auto missionCount = longField(head, "MissionCount");
    if (!version || !referenceMechs || !referenceMech || !referenceSkill || !engagementShare ||
        !skillFloor || !skillSpan || !cbillsPerBv || !tierCount || !mechCount || !missionCount)
        return std::nullopt;
    for (const auto& m : ai)
        if (!m) return std::nullopt;
    // Version 2 only; counts and the reference lance are at least one; the engagement share,
    // every AI multiplier and the C-bills per BV rate are positive (the ratio divides by them).
    const auto fitsInt = [](long v) { return v >= 0 && v <= std::numeric_limits<int>::max(); };
    if (*version != 2 || *cbillsPerBv <= 0 ||!fitsInt(*referenceMechs) || !fitsInt(*referenceMech) ||
        !fitsInt(*tierCount) || !fitsInt(*mechCount) || !fitsInt(*missionCount) ||
        *referenceMechs < 1 || *tierCount < 1 || *mechCount < 1 || *missionCount < 1 ||
        *referenceMech >= *mechCount || *referenceSkill < 0 || *skillFloor < 0 || *skillSpan < 0 ||
        *engagementShare <= 0)
        return std::nullopt;
    for (const auto& m : ai)
        if (*m <= 0) return std::nullopt;

    SectionIndex mechSections, tierSections, missionSections;
    for (const auto& [header, section] : sections) {
        if (header == "Table") continue;
        SectionIndex* target = nullptr;
        std::optional<std::size_t> index;
        if ((index = sectionIndex(header, "Mech")))
            target = &mechSections;
        else if ((index = sectionIndex(header, "Tier")))
            target = &tierSections;
        else if ((index = sectionIndex(header, "Mission")))
            target = &missionSections;
        if (!target) return std::nullopt;
        const auto [slot, placed] = target->emplace(*index, &section);
        if (!placed) return std::nullopt;
    }
    if (mechSections.size() != static_cast<std::size_t>(*mechCount) ||
        tierSections.size() != static_cast<std::size_t>(*tierCount) ||
        missionSections.size() != static_cast<std::size_t>(*missionCount))
        return std::nullopt;

    Table table;
    table.version = static_cast<int>(*version);
    table.referenceMechs = static_cast<int>(*referenceMechs);
    table.referenceMech = static_cast<int>(*referenceMech);
    table.referenceSkill = *referenceSkill;
    table.engagementShare = *engagementShare;
    table.skillFloor = *skillFloor;
    table.skillSpan = *skillSpan;
    table.cbillsPerBv = *cbillsPerBv;
    for (int i = 0; i < 6; ++i) table.aiMultiplier[i] = *ai[i];

    for (long i = 0; i < *mechCount; ++i) {
        const Section* section = sectionAt(mechSections, i);
        if (!section || section->size() != 2) return std::nullopt;
        const auto name = stringField(*section, "Name");
        const auto bv = doubleField(*section, "Bv");
        if (!name || !bv || *bv < 0) return std::nullopt;
        table.mechs.push_back({*name, *bv});
    }

    for (long i = 0; i < *tierCount; ++i) {
        const Section* section = sectionAt(tierSections, i);
        if (!section || section->size() != 2) return std::nullopt;
        const auto name = stringField(*section, "Name");
        const auto minRatio = doubleField(*section, "MinRatio");
        if (!name || !minRatio || *minRatio < 0) return std::nullopt;
        table.tiers.push_back({*name, *minRatio});
    }

    for (long i = 0; i < *missionCount; ++i) {
        const Section* section = sectionAt(missionSections, i);
        if (!section || section->size() != 7) return std::nullopt;
        const auto id = stringField(*section, "Id");
        const auto units = longField(*section, "Units");
        const auto legacyBv = longField(*section, "LegacyBv");
        const auto mobileBv = doubleField(*section, "MobileBv");
        const auto staticBv = doubleField(*section, "StaticBv");
        const auto waveBv = doubleField(*section, "WaveBv");
        const auto tier = stringField(*section, "Tier");
        if (!id || !units || !legacyBv || !mobileBv || !staticBv || !waveBv || !tier ||
            !fitsInt(*units) || *legacyBv < 0 || *mobileBv < 0 || *staticBv < 0 || *waveBv < 0)
            return std::nullopt;
        table.missions.push_back({*id, static_cast<int>(*units), *legacyBv, *mobileBv, *staticBv, *waveBv, *tier});
    }

    // Mission ids are lookup keys and each Tier must name a table tier.
    for (std::size_t i = 0; i < table.missions.size(); ++i) {
        const auto& mission = table.missions[i];
        for (std::size_t j = 0; j < i; ++j)
            if (table.missions[j].id == mission.id) return std::nullopt;
        const bool known = std::any_of(table.tiers.begin(), table.tiers.end(),
                                       [&](const auto& tier) { return tier.name == mission.tier; });
        if (!known) return std::nullopt;
    }

    // Strictly descending: an equal adjacent MinRatio would leave the later tier unreachable.
    for (std::size_t i = 1; i < table.tiers.size(); ++i)
        if (!(table.tiers[i].minRatio < table.tiers[i - 1].minRatio)) return std::nullopt;
    if (table.tiers.back().minRatio != 0.0) return std::nullopt;

    return table;
}

std::optional<std::size_t> findMission(const Table& table, std::string_view id) {
    for (std::size_t i = 0; i < table.missions.size(); ++i)
        if (table.missions[i].id == id) return i;
    return std::nullopt;
}

double referenceLanceStrength(const Table& table) {
    // readTable rejects an out-of-range ReferenceMech; only a hand-built table reaches this guard.
    if (table.referenceMech < 0 || table.referenceMech >= static_cast<int>(table.mechs.size()))
        return 0.0;
    const double skill = std::clamp((table.referenceSkill + table.referenceSkill) * 0.005, 0.0, 1.0);
    return table.referenceMechs * std::round(table.mechs[static_cast<std::size_t>(table.referenceMech)].bv) *
        (table.skillFloor + table.skillSpan * skill);
}

double referenceRatio(const Table& table, const Mission& mission, long ai) {
    const double divisor = static_cast<double>(mission.legacyBv) * table.engagementShare *
                           table.aiMultiplier[std::clamp(ai, 0L, 5L)];
    return mission.legacyBv > 0 && divisor > 0.0 ? referenceLanceStrength(table) / divisor : 0.0;
}

long long estimatedCbills(const Table& table, const Mission& mission) {
    const double bv = mission.mobileBv + mission.staticBv + mission.waveBv;
    return table.cbillsPerBv > 0.0 && bv > 0.0 ? std::llround(bv * table.cbillsPerBv) : 0LL;
}

std::optional<std::size_t> tierFor(const Table& table, double ratio) {
    if (ratio <= 0.0) return std::nullopt;
    for (std::size_t i = 0; i < table.tiers.size(); ++i)
        if (ratio >= table.tiers[i].minRatio) return i;
    return std::nullopt; // only a table whose last MinRatio is not 0 can reach here
}

} // namespace mc2bv::tiers

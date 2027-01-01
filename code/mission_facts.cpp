// mission_facts.cpp -- the one reader of a mission (order 2036). Engine-free: text in, mc2::facts::Facts out.
// It repeats the engine's own reading: parts (code/mission_init_parts.cpp), squads, groups (code/mission_init_load.cpp),
// and goals that name a unit by its place (code/objective.cpp readUnit/moverAt).
#include "mission_facts.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

namespace mc2::facts {
namespace {

constexpr int maxCommanders = 8, maxGroups = 16, maxTeams = 8, maxAlternatives = 15;

std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return out;
}
std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == ';')) text.remove_suffix(1);
    return text;
}

// A flat [section] / "type key = value" reader; keys and sections are not case sensitive, as in FitIniFile.
struct Section { std::vector<std::pair<std::string, std::string>> lines; };
using Sections = std::map<std::string, Section>;

Sections parse(std::string_view text) {
    Sections out;
    Section* current = nullptr;
    while (!text.empty()) {
        const auto end = text.find('\n');
        std::string_view line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (const auto comment = line.find("//"); comment != std::string_view::npos) line = trim(line.substr(0, comment));
        if (line.empty()) continue;
        if (line.front() == '[') {
            const auto close = line.find(']');
            current = &out[lower(line.substr(1, close == std::string_view::npos ? line.size() - 1 : close - 1))];
            continue;
        }
        const auto eq = line.find('=');
        if (!current || eq == std::string_view::npos) continue;
        const auto left = trim(line.substr(0, eq));
        const auto space = left.find_last_of(" \t");
        std::string value(trim(line.substr(eq + 1)));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
        current->lines.emplace_back(lower(space == std::string_view::npos ? left : left.substr(space + 1)), std::move(value));
    }
    return out;
}

const std::string* find(const Sections& s, const std::string& section, std::string_view key) {
    const auto it = s.find(section);
    if (it == s.end()) return nullptr;
    const auto k = lower(key);
    for (const auto& [name, value] : it->second.lines)
        if (name == k) return &value;
    return nullptr;
}
double number(const Sections& s, const std::string& section, std::string_view key, double fallback = 0) {
    const auto* v = find(s, section, key);
    if (!v) return fallback;
    if (lower(*v) == "true") return 1;
    if (lower(*v) == "false") return 0;
    return std::strtod(v->c_str(), nullptr);
}
std::vector<long> list(const std::string& value) {
    std::vector<long> out;
    const char* p = value.c_str();
    while (*p) {
        char* end = nullptr;
        const long v = std::strtol(p, &end, 10);
        if (end == p) { ++p; continue; }
        out.push_back(v);
        p = end;
    }
    return out;
}

// code/objective.cpp areCloseEnough: the same relative tolerance.
bool closeEnough(float a, float b) {
    const double diff = std::fabs(static_cast<double>(a) - b);
    const double bigger = std::max(std::fabs(static_cast<double>(a)), std::fabs(static_cast<double>(b)));
    const double proportion = bigger != 0.0 ? diff / bigger : 0.0;
    return std::pow(10.0, -FLT_DIG) * 10.0 > proportion;
}

std::string section(std::string_view prefix, int a, std::string_view middle = {}, int b = -1, std::string_view tail = {}, int c = -1) {
    std::string out(prefix);
    out += std::to_string(a);
    out += middle;
    if (b >= 0) out += std::to_string(b);
    out += tail;
    if (c >= 0) out += std::to_string(c);
    return out;
}

const char* bindingName(Binding b) {
    switch (b) {
        case Binding::GoalByPlace: return "a goal names it by its place";
        case Binding::GroupSlot: return "a script asks for its commander group";
        case Binding::ScriptPart: return "a script names its part";
        case Binding::WatchId: return "a watch id is held";
        case Binding::Squad: return "its squad has alternatives";
        case Binding::Escort: return "it is escorted or escorts";
        case Binding::Route: return "it has an authored route";
        case Binding::ScriptZone: return "it starts in a script zone";
        case Binding::Dormant: return "it starts dormant";
        case Binding::Capturable: return "it is capturable";
        case Binding::SpecialBrain: return "it has its own brain";
    }
    return "";
}

// ABL calls: every identifier followed by '(' that is not a statement keyword. Until TechScript's class table is on main they all count as unknown.
std::uint32_t countCalls(std::string_view source) {
    static const std::set<std::string> keywords = {"if", "while", "for", "switch", "function", "return", "until", "repeat", "case"};
    std::uint32_t calls = 0;
    std::size_t i = 0;
    while (i < source.size()) {
        if (source.compare(i, 2, "//") == 0) { while (i < source.size() && source[i] != '\n') ++i; continue; }
        if (std::isalpha(static_cast<unsigned char>(source[i])) || source[i] == '_') {
            const auto start = i;
            while (i < source.size() && (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_')) ++i;
            auto j = i;
            while (j < source.size() && (source[j] == ' ' || source[j] == '\t')) ++j;
            if (j < source.size() && source[j] == '(' && !keywords.contains(lower(source.substr(start, i - start)))) ++calls;
            continue;
        }
        ++i;
    }
    return calls;
}

void put(std::string& out, std::string_view key, std::uint64_t value) {
    out += key;
    out += '=';
    out += std::to_string(value);
    out += '\n';
}
std::uint32_t bits(float f) { std::uint32_t v; std::memcpy(&v, &f, sizeof v); return v; }

}   // namespace

Facts read(std::string_view mission, std::string_view fitText, const Inputs& inputs) {
    Facts facts;
    facts.mission = std::string(mission);
    facts.kind = inputs.kind;
    facts.files.push_back(std::string(mission) + ".fit");
    const auto sections = parse(fitText);
    auto& units = facts.units;

    const long numParts = static_cast<long>(number(sections, "parts", "NumParts"));
    std::map<std::uint32_t, long> squadMax;
    bool typesUnknown = false;

    for (long i = 1; i <= numParts; ++i) {
        const auto part = "part" + std::to_string(i);
        Unit u;
        u.part = static_cast<std::uint32_t>(i);
        u.objectNumber = static_cast<std::uint32_t>(number(sections, part, "ObjectNumber"));
        u.team = static_cast<std::uint32_t>(std::clamp<long>(static_cast<long>(number(sections, part, "TeamID")), 0, maxTeams - 1));
        if (u.team == 2) u.team = 0;   // code/mission_init_parts.cpp:307, single player
        u.commander = static_cast<std::uint32_t>(std::max<long>(0, static_cast<long>(number(sections, part, "CommanderID"))));
        u.pilot = static_cast<std::uint32_t>(number(sections, part, "Pilot"));
        u.squad = static_cast<std::uint32_t>(number(sections, part, "SquadNum"));
        if (const auto* v = find(sections, part, "VariantNumber")) u.variant = *v; else u.variant = "0";
        u.active = number(sections, part, "Active") != 0;
        u.exists = number(sections, part, "Exists") != 0;
        u.destroyed = number(sections, part, "Damage") >= 1.0;
        u.x = static_cast<float>(number(sections, part, "PositionX"));
        u.y = static_cast<float>(number(sections, part, "PositionY"));
        if (const auto* brain = find(sections, "warrior" + std::to_string(u.pilot), "Brain")) u.brain = *brain;
        if (number(sections, part, "Captureable") != 0) u.bindings |= static_cast<std::uint16_t>(Binding::Capturable);
        if (!u.active || !u.exists) u.bindings |= static_cast<std::uint16_t>(Binding::Dormant);
        if (!u.brain.empty() && lower(u.brain) != "pbrain") u.bindings |= static_cast<std::uint16_t>(Binding::SpecialBrain);

        // A brace block in the warrior's own section is not read by the flat reader; the text of an order or an escort is seen in its lines.
        if (const auto warrior = sections.find("warrior" + std::to_string(u.pilot)); warrior != sections.end())
            for (const auto& line : warrior->second.lines) {
                if (line.first.find("waypoint") != std::string::npos || line.first.find("opord") != std::string::npos) u.bindings |= static_cast<std::uint16_t>(Binding::Route);
                if (line.first.find("escort") != std::string::npos) u.bindings |= static_cast<std::uint16_t>(Binding::Escort);
            }

        if (inputs.type) {
            const auto* csv = find(sections, part, "CSVFile");
            const auto info = inputs.type(u.objectNumber, csv ? std::string_view(*csv) : std::string_view{});
            if (info.known) u.moverClass = info.moverClass; else typesUnknown = true;
            if (info.known && info.moverClass != MoverClass::Other && u.commander == 0 && u.team == 0 && u.active && u.exists && !u.destroyed) {
                u.starter = true;
                facts.dropWeight += info.tons;
            }
        } else typesUnknown = true;
        if (u.commander < 32) facts.commanders |= 1u << u.commander;

        if (const auto* alt = find(sections, part, "IndicesOfAlternatives")) {
            std::vector<std::uint32_t> ids;
            for (const long id : list(*alt)) {
                if (id == -1 || static_cast<long>(ids.size()) >= maxAlternatives) break;
                ids.push_back(static_cast<std::uint32_t>(id));
            }
            auto& most = squadMax[u.squad];
            most = std::max<long>(most, static_cast<long>(ids.size()));
            u.alternatives = std::move(ids);   // part numbers for now; object numbers once every part is read
        }
        units.push_back(std::move(u));
    }

    // Alternatives are part ids in the file; the answer is what the squad may load: their object numbers.
    for (auto& u : units) {
        for (auto& id : u.alternatives) id = id >= 1 && id <= units.size() ? units[id - 1].objectNumber : 0;
        if (squadMax[u.squad] > 0) u.bindings |= static_cast<std::uint16_t>(Binding::Squad);
    }

    // Commander groups: the slot a mate has in its group is the position in the Mates line (code/mission_init_load.cpp:903-918).
    for (int c = 0; c < maxCommanders; ++c)
        for (int g = 0; g < maxGroups; ++g) {
            const auto name = "commander" + std::to_string(c) + "group:" + std::to_string(g);
            if (!sections.count(name)) break;
            const auto* mates = find(sections, name, "Mates");
            if (!mates) continue;
            int slot = 0;
            for (const long mate : list(*mates)) {
                if (mate > 0 && mate <= numParts) { units[mate - 1].group = g; units[mate - 1].mate = slot; }
                ++slot;
            }
        }

    // Goals that find a unit by its place.
    for (int t = 0; t < maxTeams; ++t) {
        const int count = static_cast<int>(number(sections, section("team", t, "objectives"), "NumObjectives"));
        for (int n = 0; n < count; ++n)
            for (int c = 0;; ++c) {
                const auto name = section("team", t, "objective", n, "condition", c);
                const auto* species = find(sections, name, "ConditionSpeciesString");
                if (!species) { if (sections.count(name)) continue; break; }
                const auto word = lower(*species);
                if (word.find("specific") == std::string::npos || word.find("unit") == std::string::npos) continue;
                Goal goal{static_cast<std::uint32_t>(t), static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(c), *species,
                          static_cast<float>(number(sections, name, "PositionX")), static_cast<float>(number(sections, name, "PositionY"))};
                for (auto& u : units)
                    if (closeEnough(u.x, goal.x) && closeEnough(u.y, goal.y)) {
                        if (!goal.matches++) goal.unit = u.part;
                        u.bindings |= static_cast<std::uint16_t>(Binding::GoalByPlace);
                    }
                const auto label = name + " (" + *species + ")";
                if (goal.matches == 0) facts.unknown.push_back("goal " + label + " finds no unit at its place: the mission is reported, not guessed");
                else if (goal.matches > 1) facts.unknown.push_back("goal " + label + " is ambiguous: " + std::to_string(goal.matches) + " units stand at its place, all are protected");
                facts.goals.push_back(std::move(goal));
            }
    }

    // Scripts: the brains the parts name.
    std::set<std::string> brains;
    for (const auto& u : units) if (!u.brain.empty()) brains.insert(u.brain);
    if (!inputs.readFile) {
        facts.unknown.push_back("scripts were not read: group asks and script commands are not counted");
    } else {
        std::string missing;
        bool lances[maxCommanders] = {};
        for (const auto& brain : brains) {
            const auto file = brain + ".abl";
            const auto source = inputs.readFile(file);
            if (!source) { missing += (missing.empty() ? "" : ", ") + file; continue; }
            facts.files.push_back(file);
            facts.scripts.unknown += countCalls(*source);
            const auto text = lower(*source);
            lances[0] |= text.find("playerlance") != std::string::npos;
            lances[1] |= text.find("clanstar") != std::string::npos;
            lances[2] |= text.find("alliedlance") != std::string::npos;
        }
        if (!missing.empty()) facts.unknown.push_back("scripts not readable: " + missing);
        for (auto& u : units)
            if (u.group >= 0 && u.commander < maxCommanders && lances[u.commander]) u.bindings |= static_cast<std::uint16_t>(Binding::GroupSlot);
    }
    if (typesUnknown) facts.unknown.push_back("object types were not all known from the files: mover class and tonnage unknown for some parts");
    facts.unknown.push_back("run time only: script part ids, watch ids, trigger zones and the random squad alternative");

    for (auto& u : units) {
        std::string why;
        for (std::uint16_t bit = 1; bit != 0 && bit <= static_cast<std::uint16_t>(Binding::SpecialBrain); bit = static_cast<std::uint16_t>(bit << 1))
            if (u.bindings & bit) why += (why.empty() ? "" : "; ") + std::string(bindingName(static_cast<Binding>(bit)));
        if (u.moverClass == MoverClass::Vehicle) why = "vehicle" + (why.empty() ? std::string() : "; " + why);
        if (!inputs.type || (u.moverClass == MoverClass::Other && why.empty())) { u.verdict = Verdict::Unknown; u.reason = "mover class not known from the files"; }
        else if (!why.empty()) { u.verdict = Verdict::Fixed; u.reason = why; }
        else { u.verdict = Verdict::Free; u.reason.clear(); }
    }

    std::sort(facts.files.begin(), facts.files.end());
    facts.files.erase(std::unique(facts.files.begin(), facts.files.end()), facts.files.end());

    std::string blob = "mission=" + facts.mission + "\n";
    put(blob, "kind", facts.kind.rules);
    put(blob, "commanders", facts.commanders);
    put(blob, "dropWeight", facts.dropWeight);
    put(blob, "scripts", facts.scripts.world); put(blob, "show", facts.scripts.show); put(blob, "local", facts.scripts.local);
    put(blob, "campaign", facts.scripts.campaign); put(blob, "refused", facts.scripts.refusedInCoop); put(blob, "unknownCalls", facts.scripts.unknown);
    for (const auto& u : units) {
        for (const auto v : {u.part, u.objectNumber, u.team, u.commander, u.squad, u.pilot, static_cast<std::uint32_t>(u.moverClass),
                             static_cast<std::uint32_t>(u.active), static_cast<std::uint32_t>(u.exists), static_cast<std::uint32_t>(u.destroyed),
                             static_cast<std::uint32_t>(u.starter), bits(u.x), bits(u.y), static_cast<std::uint32_t>(u.group),
                             static_cast<std::uint32_t>(u.mate), static_cast<std::uint32_t>(u.bindings), static_cast<std::uint32_t>(u.verdict)})
            blob += std::to_string(v) + ',';
        blob += u.variant + ',' + u.brain + ',' + u.reason + ',';
        for (const auto a : u.alternatives) blob += std::to_string(a) + ' ';
        blob += '\n';
    }
    for (const auto& g : facts.goals)
        blob += "goal " + std::to_string(g.team) + ',' + std::to_string(g.index) + ',' + std::to_string(g.condition) + ',' + g.species + ',' +
                std::to_string(bits(g.x)) + ',' + std::to_string(bits(g.y)) + ',' + std::to_string(g.matches) + ',' + std::to_string(g.unit) + '\n';
    for (const auto& f : facts.files) blob += "file " + f + '\n';
    for (const auto& line : facts.unknown) blob += "unknown " + line + '\n';
    facts.digest = save::sha256({reinterpret_cast<const std::uint8_t*>(blob.data()), blob.size()});
    return facts;
}

}   // namespace mc2::facts

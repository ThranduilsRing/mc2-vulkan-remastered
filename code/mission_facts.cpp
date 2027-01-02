// mission_facts.cpp -- the one reader of a mission. Engine-free: text in, mc2::facts::Facts out.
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

constexpr int maxCommanders = 8, maxGroups = 16, maxTeams = 8, maxAlternatives = 15, maxGroupMates = 12;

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

// FitIniFile::textToLong: "0x" anywhere makes the rest hex, else decimal.
long fitLong(std::string_view token) {
    const std::string text(token);
    const auto hex = text.find("0x");
    if (hex == std::string::npos) return std::atol(text.c_str());
    std::uint32_t value = 0;
    for (std::size_t i = hex + 2; i < text.size(); ++i) {
        const int c = std::toupper(static_cast<unsigned char>(text[i]));
        if (c >= '0' && c <= '9') value = (value << 4) | static_cast<std::uint32_t>(c - '0');
        else if (c >= 'A' && c <= 'F') value = (value << 4) | static_cast<std::uint32_t>(c - 'A' + 10);
        else break;
    }
    return static_cast<std::int32_t>(value);
}

// A flat [section] / "type key = value" reader; keys and sections are not case sensitive, as in FitIniFile.
// declared: the N of "l[N] key", else -1; types: the type word in front of the key ("c", "l", "ul", ...).
struct Section { std::vector<std::pair<std::string, std::string>> lines; std::vector<long> declared; std::vector<std::string> types; };
using Sections = std::map<std::string, Section>;

Sections parse(std::string_view text) {
    Sections out;
    Section* current = nullptr;
    // Every line is cut at ';' as the brain reader (slotParseLine) does, inside a multi-line block too; a brace block on one line
    // ("PrimaryOPORD { type = Escort; target = Warrior3; }") is also cut at the braces.
    std::vector<std::string> lines;
    while (!text.empty()) {
        const auto end = text.find('\n');
        std::string one(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (const auto comment = one.find("//"); comment != std::string::npos) one.resize(comment);
        const bool braces = one.find('{') != std::string::npos;
        for (auto& c : one) if (c == ';' || (braces && (c == '{' || c == '}'))) c = '\n';
        for (std::size_t from = 0; from <= one.size();) {
            const auto cut = one.find('\n', from);
            lines.push_back(one.substr(from, cut == std::string::npos ? std::string::npos : cut - from));
            if (cut == std::string::npos) break;
            from = cut + 1;
        }
    }
    for (const auto& raw : lines) {
        std::string_view line = trim(raw);
        if (line.empty()) continue;
        if (line.front() == '[') {
            const auto close = line.find(']');
            current = &out[lower(line.substr(1, close == std::string_view::npos ? line.size() - 1 : close - 1))];
            continue;
        }
        const auto eq = line.find('=');
        // An array goes on over the next lines (FitIniFile::readIdLongArray), also when its first value starts on the next line.
        if (current && eq == std::string_view::npos && !current->lines.empty() &&
            (current->lines.back().second.empty() || line.front() == '-' || line.front() == ',' || std::isdigit(static_cast<unsigned char>(line.front())))) {
            auto& value = current->lines.back().second;
            if (!value.empty() && value.back() != ',' && line.front() != ',') value += ',';
            value += std::string(line);
            continue;
        }
        if (!current || eq == std::string_view::npos) continue;
        const auto left = trim(line.substr(0, eq));
        const auto space = left.find_last_of(" 	");
        std::string value(trim(line.substr(eq + 1)));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
        long declared = -1;
        if (space != std::string_view::npos && left.size() > 3 && (left[0] == 'l' || left[0] == 'L') && left[1] == '[') {
            const auto close = left.find(']');
            if (close != std::string_view::npos && close < space) declared = fitLong(left.substr(2, close - 2));
        }
        current->lines.emplace_back(lower(space == std::string_view::npos ? left : left.substr(space + 1)), std::move(value));
        current->declared.push_back(declared);
        current->types.push_back(space == std::string_view::npos ? std::string() : lower(trim(left.substr(0, space))));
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
// The values of an array the way the loader's word reader splits them (commas and blanks), each by fitLong.
std::vector<long> list(const std::string& value) {
    std::vector<long> out;
    for (std::size_t i = 0; i < value.size();) {
        const auto end = value.find_first_of(", \t", i);
        if (end != i) out.push_back(fitLong(std::string_view(value).substr(i, end == std::string::npos ? std::string::npos : end - i)));
        if (end == std::string::npos) break;
        i = end + 1;
    }
    return out;
}

// FitIniFile::readIdLongArray: "l[N] key" reads exactly N values. Anything else (no N, an N past the caller's capacity, a count of values
// that is not N) is not understood completely: the values that stand there are returned, but complete is false and the caller protects them.
struct Array { std::vector<long> values; bool complete = true; };
Array array(const Sections& s, const std::string& section, std::string_view key, long capacity) {
    const auto it = s.find(section);
    if (it == s.end()) return {};
    const auto k = lower(key);
    for (std::size_t i = 0; i < it->second.lines.size(); ++i) {
        if (it->second.lines[i].first != k) continue;
        Array out{list(it->second.lines[i].second), true};
        const long declared = it->second.declared[i];
        out.complete = declared >= 0 && declared <= capacity && static_cast<long>(out.values.size()) == declared;
        return out;
    }
    return {};
}

// A team or commander field as the loader reads it: the byte form (readIdChar, a signed char), for the commander also the long form
// (readIdLong, the full value); then boundPartId. `bound` is set for anything but a plain id 0..count-1 or -1: the part is then protected.
std::uint32_t identity(const Sections& s, const std::string& section, std::string_view key, int count, bool longForm, bool& bound) {
    const auto it = s.find(section);
    const auto k = lower(key);
    long v = 0;
    bool read = false;
    if (it != s.end())
        for (std::size_t i = 0; i < it->second.lines.size() && !read; ++i) {
            if (it->second.lines[i].first != k) continue;
            const auto& type = it->second.types[i];
            if (type == "c") { v = static_cast<signed char>(fitLong(it->second.lines[i].second)); read = true; }
            else if (longForm && type == "l") { v = fitLong(it->second.lines[i].second); read = true; }
        }
    if (!read || v < -1 || v >= count) bound = true;
    return v == -1 ? kNone : v < -1 ? 0u : static_cast<std::uint32_t>(std::min<long>(v, count - 1));
}

// code/objective.cpp areCloseEnough: the same relative tolerance.
bool closeEnough(float a, float b) {
    const double diff = std::fabs(static_cast<double>(a) - b);
    const double bigger = std::max(std::fabs(static_cast<double>(a)), std::fabs(static_cast<double>(b)));
    const double proportion = bigger != 0.0 ? diff / bigger : 0.0;
    return 1e-5 > proportion;   // 10 ^ -FLT_DIG * 10, written out: no pow in code that decides a unit's verdict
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
        case Binding::Unreadable: return "the text about it is not understood completely";
    }
    return "";
}

// The executable text of a script: comments and the insides of strings are blanked, so no search sees them.
std::string executable(std::string_view source) {
    std::string out(source);
    std::size_t i = 0;
    while (i < out.size()) {
        if (out.compare(i, 2, "//") == 0) { while (i < out.size() && out[i] != '\n') out[i++] = ' '; continue; }
        if (out.compare(i, 2, "/*") == 0) {
            const auto end = out.find("*/", i + 2);
            const auto stop = end == std::string::npos ? out.size() : end + 2;
            for (; i < stop; ++i) if (out[i] != '\n') out[i] = ' ';
            continue;
        }
        if (out[i] == '"' || out[i] == '\'') {
            const char quote = out[i++];
            while (i < out.size() && out[i] != quote && out[i] != '\n') out[i++] = ' ';
            if (i < out.size() && out[i] == quote) ++i;
            continue;
        }
        ++i;
    }
    return out;
}

// ABL calls: an identifier followed by '(' that is not a statement keyword, or one that stands alone as a statement (`initOrders;`).
// Until TechScript's class table is on main they all count as unknown.
std::uint32_t countCalls(std::string_view source) {
    static const std::set<std::string> keywords = {"if", "while", "for", "switch", "function", "return", "until", "repeat", "case", "then", "else", "do",
                                                   "begin", "end", "break", "continue", "endif", "endwhile", "endfor", "endfunction", "endcase", "code", "endcode"};
    static const std::set<std::string> opens = {"then", "else", "do", "begin", "repeat", "code"};
    const auto text = executable(source);
    std::uint32_t calls = 0;
    std::size_t i = 0;
    std::string before = ";";   // the last word or punctuation mark before the identifier
    while (i < text.size()) {
        if (std::isalpha(static_cast<unsigned char>(text[i])) || text[i] == '_') {
            const auto start = i;
            while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '_')) ++i;
            const auto word = lower(std::string_view(text).substr(start, i - start));
            auto j = i;
            while (j < text.size() && (text[j] == ' ' || text[j] == '\t')) ++j;
            if (!keywords.contains(word) && j < text.size()) {
                if (text[j] == '(') ++calls;
                else if (text[j] == ';' && (before == ";" || before == "{" || before == "}" || opens.contains(before))) ++calls;
            }
            before = word;
            continue;
        }
        if (!std::isspace(static_cast<unsigned char>(text[i]))) before = std::string(1, text[i]);
        ++i;
    }
    return calls;
}

// The commander groups a script names: PlayerLance0 + n, ClanStar0 + n, AlliedLance0 + n. Group -1 = "some group of it, not known which".
std::set<std::pair<int, int>> groupAsks(std::string_view source) {
    static const std::pair<const char*, int> names[] = {{"playerlance", 0}, {"clanstar", 1}, {"alliedlance", 2}};
    const auto text = lower(executable(source));
    std::set<std::pair<int, int>> asks;
    std::size_t i = 0;
    while (i < text.size()) {
        if (!std::isalpha(static_cast<unsigned char>(text[i])) && text[i] != '_') { ++i; continue; }
        const auto start = i;
        while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '_')) ++i;
        // The whole identifier, underscores left out (the ABL headers write PLAYER_LANCE0): savedPlayerLance0 is not PlayerLance0.
        std::string stripped;
        for (std::size_t k = start; k < i; ++k)
            if (text[k] != '_') stripped += text[k];
        const std::string_view word = stripped;
        for (const auto& [name, commander] : names) {
            const std::size_t length = std::strlen(name);
            if (!word.starts_with(name) || word.find_first_not_of("0123456789", length) != std::string_view::npos) continue;
            // A group is known only when it stands alone (or as name + decimal number) as an argument or the right side of an assignment: after
            // '(' of a call, ',' or '=' and before ')', ',' or ';'. Whatever else stands around it may reach any group of the commander.
            const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
            int group = -1;
            if (word.size() > length && word.size() - length <= 3) {
                group = 0;
                for (std::size_t d = length; d < word.size(); ++d) group = group * 10 + (word[d] - '0');
            }
            auto before = start;
            while (before > 0 && blank(text[before - 1])) --before;
            bool opened = false;
            if (before > 0) {
                const char mark = text[before - 1];
                if (mark == ',' || mark == '=') opened = true;
                else if (mark == '(') {   // the bracket of a call, not one that only groups an expression
                    auto call = before - 1;
                    while (call > 0 && blank(text[call - 1])) --call;
                    opened = call > 0 && (std::isalnum(static_cast<unsigned char>(text[call - 1])) || text[call - 1] == '_');
                }
            }
            const auto closes = [&](std::size_t at) { return at < text.size() && (text[at] == ')' || text[at] == ',' || text[at] == ';'); };
            auto p = i;
            while (p < text.size() && blank(text[p])) ++p;
            bool closed = closes(p);
            if (!closed && p < text.size() && text[p] == '+' && group >= 0) {
                auto digits = p + 1;
                while (digits < text.size() && blank(text[digits])) ++digits;
                auto stop = digits;
                while (stop < text.size() && std::isdigit(static_cast<unsigned char>(text[stop]))) ++stop;
                auto after = stop;
                while (after < text.size() && blank(text[after])) ++after;
                if (stop > digits && stop - digits <= 3 && closes(after)) { group += std::atoi(text.substr(digits, stop - digits).c_str()); closed = true; }
            }
            if (!opened || !closed) group = -1;
            asks.emplace(commander, group);
        }
    }
    return asks;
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
    if (!inputs.kindKnown) facts.unknown.push_back("campaign kind was not given by the caller: the rules of a campaign pack are not known");
    facts.files.push_back(std::string(mission) + ".fit");
    const auto sections = parse(fitText);
    auto& units = facts.units;

    const long numParts = static_cast<long>(number(sections, "parts", "NumParts"));
    std::map<std::uint32_t, long> squadMax;
    bool typesUnknown = false;
    std::set<std::uint32_t> unclearSquads;   // squads whose alternatives list is not understood
    std::set<long> namedParts;               // parts a list that is not understood names: bound

    for (long i = 1; i <= numParts; ++i) {
        const auto part = "part" + std::to_string(i);
        Unit u;
        u.part = static_cast<std::uint32_t>(i);
        u.objectNumber = static_cast<std::uint32_t>(number(sections, part, "ObjectNumber"));
        bool unclear = false;
        u.team = identity(sections, part, "TeamID", maxTeams, false, unclear);
        if (u.team == 2) u.team = 0;   // code/mission_init_parts.cpp:307, single player
        u.commander = identity(sections, part, "CommanderID", maxCommanders, true, unclear);
        if (unclear) u.bindings |= static_cast<std::uint16_t>(Binding::Unreadable);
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

        // The editor writes an order into the [Part] itself, a hand-made mission into the warrior's section; an escort is a key or the value of a type.
        // A cleared editor route writes OrderType = 0 and WaypointCount = 0: that is no route.
        if (number(sections, part, "OrderType") != 0 || number(sections, part, "WaypointCount") > 0) u.bindings |= static_cast<std::uint16_t>(Binding::Route);
        for (const auto& owner : {part, "warrior" + std::to_string(u.pilot)})
            if (const auto held = sections.find(owner); held != sections.end())
                for (const auto& [key, value] : held->second.lines) {
                    if (owner != part && (key.find("waypoint") != std::string::npos || key.find("opord") != std::string::npos)) u.bindings |= static_cast<std::uint16_t>(Binding::Route);
                    if (key.find("escort") != std::string::npos || lower(value) == "escort") u.bindings |= static_cast<std::uint16_t>(Binding::Escort);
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

        if (find(sections, part, "IndicesOfAlternatives")) {
            std::vector<std::uint32_t> ids;
            const auto listed = array(sections, part, "IndicesOfAlternatives", maxAlternatives);
            if (listed.complete) {
                for (const long id : listed.values) {
                    if (id == -1 || static_cast<long>(ids.size()) >= maxAlternatives) break;
                    ids.push_back(static_cast<std::uint32_t>(id));
                }
            } else {
                // The loader's list is then cut short or empty: the whole squad and every part the list names are protected.
                unclearSquads.insert(u.squad);
                namedParts.insert(listed.values.begin(), listed.values.end());
            }
            auto& most = squadMax[u.squad];
            most = std::max<long>(most, static_cast<long>(ids.size()));
            u.alternatives = std::move(ids);   // part numbers for now; object numbers once every part is read
        }
        units.push_back(std::move(u));
    }

    // Alternatives are part ids in the file; the answer is what the squad may load: their object numbers.
    // The engine seeks the alternative's block by name, so it may lie beyond NumParts (the editor writes them there).
    for (auto& u : units) {
        for (auto& id : u.alternatives) {
            const auto block = "part" + std::to_string(id);
            if (sections.count(block)) id = static_cast<std::uint32_t>(number(sections, block, "ObjectNumber"));
            else { facts.unknown.push_back("part " + std::to_string(u.part) + " names alternative part " + std::to_string(id) + ", which has no block"); id = 0; }
        }
        if (squadMax[u.squad] > 0) u.bindings |= static_cast<std::uint16_t>(Binding::Squad);
        if (unclearSquads.contains(u.squad)) u.bindings |= static_cast<std::uint16_t>(Binding::Unreadable);
    }

    // An escort's target is protected as much as the escort.
    // A target is protected whatever else the block says; a Warrior or Part name on any other line of it that is not a brain name is a
    // line this reader does not understand, and the unit it names counts as bound.
    const auto bindPilot = [&units](std::uint32_t pilot, Binding how) {
        for (auto& other : units) if (other.pilot == pilot) other.bindings |= static_cast<std::uint16_t>(how);
    };
    for (const auto& u : units)
        for (const auto owner : {"part" + std::to_string(u.part), "warrior" + std::to_string(u.pilot)})
            if (const auto held = sections.find(owner); held != sections.end())
                for (const auto& [key, value] : held->second.lines) {
                    const auto text = lower(value);
                    if (key == "target" || key == "escorttarget") {
                        const auto digits = text.starts_with("warrior") ? value.c_str() + 7 : value.c_str();
                        bindPilot(static_cast<std::uint32_t>(std::strtoul(digits, nullptr, 10)), Binding::Escort);
                    } else if (key != "brain")
                        for (const auto* word : {"warrior", "part"})
                            for (auto at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
                                const auto digits = text.c_str() + at + std::strlen(word);
                                if (!std::isdigit(static_cast<unsigned char>(*digits))) continue;
                                const auto number = static_cast<std::uint32_t>(std::strtoul(digits, nullptr, 10));
                                if (word[0] == 'w') bindPilot(number, Binding::Unreadable);
                                else if (number >= 1 && number <= units.size()) units[number - 1].bindings |= static_cast<std::uint16_t>(Binding::Unreadable);
                            }
                }

    // Commander groups: the slot a mate has in its group is the position in the Mates line (code/mission_init_load.cpp:903-918).
    for (int c = 0; c < maxCommanders; ++c)
        for (int g = 0; g < maxGroups; ++g) {
            const auto name = "commander" + std::to_string(c) + "group:" + std::to_string(g);
            if (!sections.count(name)) break;
            int slot = 0;
            const auto mates = array(sections, name, "Mates", maxGroupMates);
            if (!mates.complete) { namedParts.insert(mates.values.begin(), mates.values.end()); continue; }   // named parts are bound, group -1
            for (const long mate : mates.values) {
                if (mate > 0 && mate <= numParts) { units[mate - 1].group = g; units[mate - 1].mate = slot; }
                ++slot;
            }
        }

    for (const long named : namedParts)
        if (named >= 1 && named <= numParts) units[named - 1].bindings |= static_cast<std::uint16_t>(Binding::Unreadable);

    // Goals that find a unit by its place.
    for (int t = 0; t < maxTeams; ++t) {
        const int count = static_cast<int>(number(sections, section("team", t, "objectives"), "NumObjectives"));
        // Success conditions and failure conditions (a convoy that must live) name units the same way.
        for (int n = 0; n < count; ++n)
            for (const bool failure : {false, true}) {
                const int conditions = static_cast<int>(number(sections, section("team", t, "objective", n), failure ? "NumFailureConditions" : "NumConditions"));
                for (int c = 0; c < conditions; ++c) {
                    const auto name = section("team", t, "objective", n, failure ? "failurecondition" : "condition", c);
                    const auto* species = find(sections, name, failure ? "FailureConditionSpeciesString" : "ConditionSpeciesString");
                    if (!species) continue;
                    const auto word = lower(*species);
                    if (!word.empty() && std::isdigit(static_cast<unsigned char>(word.front()))) {
                        facts.unknown.push_back("goal " + name + " names its kind by number (" + *species + "): not resolved");
                        continue;
                    }
                    if (word.find("specific") == std::string::npos || word.find("unit") == std::string::npos) continue;
                    Goal goal{static_cast<std::uint32_t>(t), static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(c), *species,
                              static_cast<float>(number(sections, name, "PositionX")), static_cast<float>(number(sections, name, "PositionY"))};
                    // The engine walks its mover list, which holds the mechs before the vehicles: the first mech there is the one it binds.
                    for (auto& u : units)
                        if (closeEnough(u.x, goal.x) && closeEnough(u.y, goal.y)) {
                            const bool first = !goal.matches++;
                            const bool better = !first && u.moverClass == MoverClass::Mech && units[goal.unit - 1].moverClass != MoverClass::Mech;
                            if (first || better) goal.unit = u.part;
                            u.bindings |= static_cast<std::uint16_t>(Binding::GoalByPlace);
                        }
                    const auto label = name + " (" + *species + ")";
                    if (goal.matches == 0) facts.unknown.push_back("goal " + label + " finds no unit at its place: the mission is reported, not guessed");
                    else if (goal.matches > 1) facts.unknown.push_back("goal " + label + " is ambiguous: " + std::to_string(goal.matches) + " units stand at its place, all are protected");
                    facts.goals.push_back(std::move(goal));
                }
            }
    }

    // Scripts: the brains the parts name.
    // The brains the parts name and the mission's own script ([Script] ScenarioScript, else LegacyScenarioScript).
    // The file names carry the folder the loader looks in, so a brain and the mission script of one name stay two scripts.
    std::set<std::string> scripts, unread;
    const auto brainFile = [](const std::string& brain) { return "warriors/" + brain + ".abl"; };
    for (const auto& u : units) if (!u.brain.empty()) scripts.insert(brainFile(u.brain));
    std::string scenario;
    if (const auto* v = find(sections, "script", "ScenarioScript")) scenario = *v;
    if (scenario.empty()) if (const auto* v = find(sections, "script", "LegacyScenarioScript")) scenario = *v;
    const auto scenarioFile = scenario.empty() ? std::string() : scenario + ".abl";
    if (!scenario.empty()) scripts.insert(scenarioFile);
    if (!inputs.readFile) {
        unread = scripts;
        facts.unknown.push_back("scripts were not read: group asks and script commands are not counted");
    } else {
        std::string missing;
        std::set<std::pair<int, int>> asks;
        for (const auto& file : scripts) {
            const auto source = inputs.readFile(file);
            if (!source) { missing += (missing.empty() ? "" : ", ") + file; unread.insert(file); continue; }
            facts.files.push_back(file);
            facts.scripts.unknown += countCalls(*source);
            const auto more = groupAsks(*source);
            asks.insert(more.begin(), more.end());
            if (lower(executable(*source)).find("include") != std::string::npos)
                facts.unknown.push_back("script " + file + " includes other files: they are not followed");
        }
        if (!missing.empty()) facts.unknown.push_back("scripts not readable: " + missing);
        for (auto& u : units)
            if (u.group >= 0 && u.commander < maxCommanders && (asks.contains({static_cast<int>(u.commander), u.group}) || asks.contains({static_cast<int>(u.commander), -1})))
                u.bindings |= static_cast<std::uint16_t>(Binding::GroupSlot);
    }
    if (typesUnknown) facts.unknown.push_back("object types were not all known from the files: mover class and tonnage unknown for some parts");
    facts.unknown.push_back("run time only: script part ids, watch ids, trigger zones and the random squad alternative");

    for (auto& u : units) {
        std::string why;
        for (std::uint16_t bit = 1; bit != 0 && bit <= static_cast<std::uint16_t>(Binding::Unreadable); bit = static_cast<std::uint16_t>(bit << 1))
            if (u.bindings & bit) why += (why.empty() ? "" : "; ") + std::string(bindingName(static_cast<Binding>(bit)));
        if (u.moverClass == MoverClass::Vehicle) why = "vehicle" + (why.empty() ? std::string() : "; " + why);
        if (!inputs.type || (u.moverClass == MoverClass::Other && why.empty())) { u.verdict = Verdict::Unknown; u.reason = "mover class not known from the files"; }
        else if (!why.empty()) { u.verdict = Verdict::Fixed; u.reason = why; }
        // A script that was not read may name this unit by its part id, its place or its group: free needs every reference excluded.
        // Any unread script may name a group (a brain reaches its commander's groups), so a group member waits for all of them.
        else if ((!scenarioFile.empty() && unread.contains(scenarioFile)) || (!u.brain.empty() && unread.contains(brainFile(u.brain))) || (u.group >= 0 && !unread.empty())) {
            u.verdict = Verdict::Unknown; u.reason = "a script that may name it was not read";
        }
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

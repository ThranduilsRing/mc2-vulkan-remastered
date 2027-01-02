#include "UnitOrderCommands.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <set>

namespace editor::document {
namespace {
using Kind = UnitOrder::Kind;
struct Edit { Span span; std::string text; };

auto reject(std::string reason) { return std::unexpected(LoadError{"brain/order", std::move(reason), 0}); }
bool finite(double value) { return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max(); }
std::string newline(std::string_view bytes) { return bytes.find("\r\n") == bytes.npos ? "\n" : "\r\n"; }

const Section* root(const Syntax& syntax, std::string_view name)
{
    for (const auto& section : syntax.sections)
        if (!section.parent && identifier(section.name) == identifier(name)) return &section;
    return nullptr;
}
const Section* child(const Syntax& syntax, const Section& parent, std::string_view name)
{
    for (const auto& section : syntax.sections)
        if (section.parent == parent.id && identifier(section.name) == identifier(name)) return &section;
    return nullptr;
}
const Field* find(const Syntax& syntax, const Section& section, std::string_view name)
{
    for (const auto id : section.fields) {
        const auto& field = syntax.fields[static_cast<std::size_t>(id.value - 1)];
        if (identifier(field.name) == identifier(name)) return &field;
    }
    return nullptr;
}
// Brace-block fields have no type prefix, so the reader keeps their value as the token's text.
std::optional<std::string> textOf(const Field* field)
{
    if (!field || field->value.size() != 1) return std::nullopt;
    if (const auto* s = std::get_if<std::string>(&field->value[0])) return *s;
    if (const auto* n = std::get_if<std::int64_t>(&field->value[0])) return std::to_string(*n);
    if (const auto* d = std::get_if<double>(&field->value[0])) return std::format("{}", *d);
    return std::get<bool>(field->value[0]) ? "true" : "false";
}
std::optional<double> numberOf(const Field* field)
{
    const auto value = textOf(field);
    if (!value) return std::nullopt;
    double n{};
    const auto [end, ec] = std::from_chars(value->data(), value->data() + value->size(), n);
    if (ec != std::errc{} || end != value->data() + value->size() || !std::isfinite(n)) return std::nullopt;
    return n;
}
std::optional<bool> boolOf(const Field* field)
{
    const auto value = textOf(field);
    if (!value) return std::nullopt;
    const auto folded = identifier(*value);
    if (folded == "true" || folded == "1") return true;
    if (folded == "false" || folded == "0") return false;
    return std::nullopt;
}
std::optional<Kind> kindOf(std::string_view type)
{
    const auto folded = identifier(type);
    if (folded == "patrol") return Kind::patrol;
    if (folded == "guard") return Kind::guard;
    if (folded == "sentry") return Kind::sentry;
    return std::nullopt;
}
std::string_view typeName(Kind kind) { return kind == Kind::patrol ? "Patrol" : kind == Kind::guard ? "Guard" : "Sentry"; }

std::optional<UnitOrder> readOrder(const Syntax& syntax, const Section& brain)
{
    const auto* primary = child(syntax, brain, "PrimaryOPORD");
    if (!primary) return std::nullopt;
    const auto type = textOf(find(syntax, *primary, "type"));
    const auto kind = type ? kindOf(*type) : std::nullopt;
    if (!kind) return std::nullopt;
    UnitOrder result; result.kind = *kind;
    result.loop = boolOf(find(syntax, *primary, "loop")).value_or(false);
    std::vector<std::pair<double, std::array<double, 2>>> points;
    for (const auto& section : syntax.sections) {
        if (section.parent != primary->id || identifier(section.name) != "waypoint") continue;
        const auto x = numberOf(find(syntax, section, "x")), y = numberOf(find(syntax, section, "y"));
        if (!x || !y) continue;
        points.push_back({numberOf(find(syntax, section, "index")).value_or(static_cast<double>(points.size())), {*x, *y}});
    }
    std::ranges::stable_sort(points, {}, &decltype(points)::value_type::first);
    for (const auto& point : points) result.points.push_back(point.second);
    result.engageRadius = numberOf(find(syntax, brain, "EngageRadius"));
    result.returnToPost = boolOf(find(syntax, brain, "ReturnToPost"));
    return result;
}

std::expected<void, LoadError> validate(const UnitOrder& order)
{
    if (order.kind == Kind::patrol) {
        if (order.points.empty() || order.points.size() > unitOrderMaxPoints) return reject("a patrol needs one to eight points");
        for (const auto& point : order.points)
            if (!finite(point[0]) || !finite(point[1])) return reject("a patrol point is not a finite number");
    } else if (order.kind != Kind::none && (!order.points.empty() || order.loop)) {
        return reject("only a patrol has points and a loop");
    }
    if (order.engageRadius && (!finite(*order.engageRadius) || *order.engageRadius < 0)) return reject("the engage radius must be zero or more");
    return {};
}

// The bytes to cut for a declaration or block: its whole line when nothing else stands on it, else it and its separator.
Span cut(const std::string& fit, Span span)
{
    auto end = span.end;
    while (end < fit.size() && (fit[end] == ' ' || fit[end] == '\t')) ++end;
    if (end < fit.size() && fit[end] == ';') { ++end; span.end = end; }
    while (end < fit.size() && (fit[end] == ' ' || fit[end] == '\t')) ++end;
    auto begin = span.begin;
    while (begin > 0 && (fit[begin - 1] == ' ' || fit[begin - 1] == '\t')) --begin;
    const bool startsLine = begin == 0 || fit[begin - 1] == '\n';
    const bool endsLine = end >= fit.size() || fit[end] == '\r' || fit[end] == '\n';
    if (startsLine && endsLine) {
        if (end < fit.size() && fit[end] == '\r') ++end;
        if (end < fit.size() && fit[end] == '\n') ++end;
        return {begin, end};
    }
    return {span.begin, end};
}
Span declaration(const std::string& fit, const Field& field)
{
    auto begin = fit.rfind(field.name, field.syntax.begin);
    if (!field.prefix.empty()) {
        while (begin > 0 && (fit[begin - 1] == ' ' || fit[begin - 1] == '\t')) --begin;
        while (begin > 0 && std::isalnum(static_cast<unsigned char>(fit[begin - 1]))) --begin;
    }
    return cut(fit, {begin, field.syntax.end});
}
std::string indentOf(const std::string& fit, std::size_t at)
{
    const auto start = fit.rfind('\n', at == 0 ? 0 : at - 1);
    const auto from = start == fit.npos ? 0 : start + 1;
    auto end = from;
    while (end < at && (fit[end] == ' ' || fit[end] == '\t')) ++end;
    return fit.substr(from, end - from);
}
std::string primaryText(const UnitOrder& order, const std::string& indent, const std::string& nl)
{
    const auto inner = indent + "    ";
    std::string text = "PrimaryOPORD {" + nl + inner + "type = " + std::string(typeName(order.kind)) + ";" + nl;
    if (order.kind == Kind::patrol) {
        text += inner + std::string("loop = ") + (order.loop ? "true" : "false") + ";" + nl;
        for (std::size_t i = 0; i < order.points.size(); ++i)
            text += inner + std::format("Waypoint {{ index={}; x={}; y={}; }}", i, order.points[i][0], order.points[i][1]) + nl;
    }
    return text + indent + "}";
}
std::string edited(std::string fit, std::vector<Edit> edits)
{
    std::ranges::stable_sort(edits, [](const Edit& a, const Edit& b) {
        return a.span.begin == b.span.begin ? a.span.end > b.span.end : a.span.begin > b.span.begin;
    });
    for (const auto& edit : edits) fit.replace(edit.span.begin, edit.span.end - edit.span.begin, edit.text);
    return fit;
}

// Edits the order of one Warrior in `fit`. Only PrimaryOPORD and the switches the order owns change: the scalar Brain,
// archetype, secondary and tertiary orders, tactics and unknown content stay byte for byte.
std::expected<void, LoadError> editOrder(std::string& fit, std::string_view warriorName, const UnitOrder& order)
{
    auto parsed = decodeFit(fit);
    if (!parsed) return std::unexpected(parsed.error());
    const auto& syntax = *parsed;
    const auto* warrior = root(syntax, warriorName);
    if (!warrior) return reject("the unit has no Warrior section");
    const auto nl = newline(fit);
    const auto* brain = child(syntax, *warrior, "Brain");
    if (!brain) {
        if (order.kind == Kind::none) return {};
        // The Warrior ends where the next section starts; a line break is only needed when that is not a line start.
        const auto end = warrior->syntax.end;
        std::string block = std::string(end == 0 || fit[end - 1] == '\n' ? "" : nl.c_str()) + "Brain {" + nl + " compatibilityMode = \"Hybrid\";" + nl;
        if (order.engageRadius) block += std::format(" EngageRadius = {};", *order.engageRadius) + nl;
        if (order.returnToPost) block += std::string(" ReturnToPost = ") + (*order.returnToPost ? "true" : "false") + ";" + nl;
        if (order.kind == Kind::sentry) block += " PoweredDown = true;" + nl + " WakeOnAttack = true;" + nl;
        block += " " + primaryText(order, " ", nl) + nl + "}" + nl;
        fit.insert(warrior->syntax.end, block);
        return {};
    }
    const auto* primary = child(syntax, *brain, "PrimaryOPORD");
    std::optional<Kind> old;
    if (primary) {
        const auto type = textOf(find(syntax, *primary, "type"));
        old = type ? kindOf(*type) : std::nullopt;
        if (!old) return reject("the Brain block holds an order of a type the editor does not write (" +
            type.value_or("without a type") + "); remove it by hand or keep it");
    }
    std::vector<Edit> edits;
    if (order.kind == Kind::none) {
        if (!primary) return {};
        const auto remaining = std::ranges::count_if(syntax.sections, [&](const Section& s) { return s.parent == brain->id; });
        const auto* mode = find(syntax, *brain, "compatibilityMode");
        // A block that holds nothing but what this command wrote goes with its order.
        if (remaining == 1 && brain->fields.size() == 1 && mode && identifier(textOf(mode).value_or("")) == "hybrid") {
            edits.push_back({cut(fit, brain->syntax), {}});
        } else {
            edits.push_back({cut(fit, primary->syntax), {}});
            if (old == Kind::sentry)
                for (const auto key : {"PoweredDown", "WakeOnAttack"})
                    if (const auto* field = find(syntax, *brain, key)) edits.push_back({declaration(fit, *field), {}});
        }
        fit = edited(std::move(fit), std::move(edits));
        return {};
    }
    std::vector<std::string> added;
    const auto set = [&](std::string_view key, std::optional<std::string> value) {
        const auto* field = find(syntax, *brain, key);
        if (field && value) edits.push_back({field->syntax, std::move(*value)});
        else if (field) edits.push_back({declaration(fit, *field), {}});
        else if (value) added.push_back(std::string(key) + " = " + *value + ";");
    };
    if (order.engageRadius) set("EngageRadius", std::format("{}", *order.engageRadius));
    if (order.returnToPost) set("ReturnToPost", *order.returnToPost ? "true" : "false");
    if (order.kind == Kind::sentry) { set("PoweredDown", "true"); set("WakeOnAttack", "true"); }
    else if (old == Kind::sentry) { set("PoweredDown", std::nullopt); set("WakeOnAttack", std::nullopt); }
    const auto closing = brain->syntax.end - 1;
    const auto indent = primary ? indentOf(fit, primary->syntax.begin) : std::string(" ");
    if (primary) edits.push_back({primary->syntax, primaryText(order, indent, nl)});
    else added.push_back(primaryText(order, indent, nl));
    if (!added.empty()) {
        // A closing brace alone on its line takes whole lines before it; one sharing a line takes a line break first.
        const auto lineStart = fit.rfind('\n', closing) == fit.npos ? 0 : fit.rfind('\n', closing) + 1;
        const bool alone = fit.find_first_not_of(" \t", lineStart) == closing;
        std::string block;
        for (const auto& line : added) block += (alone ? indent : std::string(" ")) + line + nl;
        if (alone) edits.push_back({{lineStart, lineStart}, std::move(block)});
        else edits.push_back({{closing, closing}, nl + block});
    }
    fit = edited(std::move(fit), std::move(edits));
    return {};
}

std::vector<EntityId> identities(const MissionDocument& doc)
{
    std::vector<EntityId> result;
    for (const auto& entity : doc.entities()) result.push_back(entity.id);
    return result;
}
std::expected<std::string, LoadError> orderedFit(const MissionDocument& doc, std::string fit,
    std::span<const EntityId> units, const UnitOrder& order)
{
    if (auto ok = validate(order); !ok) return std::unexpected(ok.error());
    std::set<std::string> done;
    for (const auto id : units) {
        const auto* unit = doc.entity(id);
        if (!unit) return reject("the unit does not exist");
        if (!unit->warrior) {
            if (order.kind == Kind::none) continue;
            return reject("the unit has no Warrior assignment to carry an order");
        }
        const auto name = doc.section(*unit->warrior)->name;
        // Units that share a Warrior share its order: it is written once.
        if (!done.insert(identifier(name)).second) continue;
        if (auto ok = editOrder(fit, name, order); !ok) return std::unexpected(ok.error());
    }
    return fit;
}
std::expected<void, LoadError> commit(CommandHistory& history, std::string fit, std::string label)
{
    const auto& doc = history.document();
    if (fit == doc.fitBytes()) return {};
    const auto placements = doc.placementBytes();
    return history.commitStructure(std::move(fit), {placements.begin(), placements.end()}, identities(doc), std::move(label));
}
}

std::expected<void, LoadError> setUnitOrder(CommandHistory& history, EntityId unit, const UnitOrder& order)
{
    const auto& doc = history.document();
    const std::array units{unit};
    auto fit = orderedFit(doc, doc.fitBytes(), units, order);
    if (!fit) return std::unexpected(fit.error());
    return commit(history, std::move(*fit), "Unit order");
}

std::optional<UnitOrder> unitOrder(const MissionDocument& document, EntityId unit)
{
    const auto* entity = document.entity(unit);
    if (!entity || !entity->warrior) return std::nullopt;
    // Read the current bytes: the document's node numbers are not positions in its syntax lists after an edit.
    const auto syntax = decodeFit(document.fitBytes());
    if (!syntax) return std::nullopt;
    const auto* warrior = root(*syntax, document.section(*entity->warrior)->name);
    const auto* brain = warrior ? child(*syntax, *warrior, "Brain") : nullptr;
    if (!brain) return std::nullopt;
    return readOrder(*syntax, *brain);
}

std::expected<void, LoadError> setPatrolAndOrder(CommandHistory& history, std::span<const EntityId> units,
    std::optional<PatrolPath> path, const UnitOrder& order)
{
    const auto& doc = history.document();
    if (units.empty()) return reject("missing_units");
    if (auto ok = validate(order); !ok) return std::unexpected(ok.error());
    // The Part keys and the block must describe the same walk, or the old editor and the game would disagree.
    if (path.has_value() != (order.kind == Kind::patrol)) return reject("a path goes with a patrol order and only with it");
    if (path) {
        bool same = path->loop == order.loop && path->points.size() == order.points.size();
        for (std::size_t i = 0; same && i < order.points.size(); ++i)
            same = path->points[i].position[0] == order.points[i][0] && path->points[i].position[1] == order.points[i][1];
        if (!same) return reject("the path and the patrol order differ");
    }
    bool changed{};
    auto fit = patrolPathFit(doc, doc.fitBytes(), units, path, changed);
    if (!fit) return std::unexpected(fit.error());
    auto ordered = orderedFit(doc, std::move(*fit), units, order);
    if (!ordered) return std::unexpected(ordered.error());
    return commit(history, std::move(*ordered), "Patrol path and order");
}
}

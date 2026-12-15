#include "battle_value.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

namespace mc2bv {
namespace {
void nonnegative(double value) {
    if (!std::isfinite(value) || value < 0)
        throw std::invalid_argument("BV requires finite nonnegative values");
}
void validate(const Profile& p) {
    if (p.version < 1 || p.version > 3) throw std::invalid_argument("unsupported BV profile");
    for (double v : {p.armor, p.structure, p.defensiveEquipment, p.defenseSpeed,
                     p.jump, p.offenseSpeed, p.unsustained, p.ammoPerShot, p.ammoCap,
                     p.vehiclePerRating, p.weaponScale, p.rangeRef, p.rangeShort, p.rangeMedium, p.rangeLong, p.excess, p.ecm, p.sensorCap, p.sensorDivisor})
        nonnegative(v);
    if (p.unsustained >= 1) throw std::invalid_argument("BV heat discount must be below one");
    if (p.version >= 2 && (p.rangeRef <= 0 || p.sensorDivisor <= 0 || p.excess > 1))
        throw std::invalid_argument("BV v2 range reference, sensor divisor and excess share must be sane");
}
} // namespace

std::optional<Profile> readProfile(std::istream& input) {
    std::map<std::string, double> values;
    std::string line;
    while (std::getline(input, line)) {
        const auto comment = line.find("//");
        if (comment != std::string::npos) line.resize(comment);
        std::istringstream row(line);
        std::string type, key, equals, extra;
        if (!(row >> type)) continue;
        if (type == "FITini" || type == "[BattleValue]" || type == "FITend") continue;
        double value{};
        if ((type != "l" && type != "f") || !(row >> key >> equals >> value) ||
            equals != "=" || (row >> extra))
            return std::nullopt;
        const auto [entry, inserted] = values.emplace(key, value);
        if (!inserted) return std::nullopt;
    }
    if (!values.count("BvProfile")) return std::nullopt;
    const double version = values.at("BvProfile");
    std::vector<std::string> keys;
    if (version == 1)
        keys = {"BvProfile", "Armor", "Structure", "DefensiveEquipment", "DefenseSpeed", "Jump", "OffenseSpeed",
                "Unsustained", "AmmoPerShot", "AmmoCap", "VehiclePerRating"};
    else if (version == 3) // canon (tabletop BV2): armor/structure/equipment multipliers and the heat-overflow share
        keys = {"BvProfile", "Armor", "Structure", "DefensiveEquipment", "ExcessValue", "VehiclePerRating"};
    else if (version == 2)
        keys = {"BvProfile", "Armor", "Structure", "DefenseSpeed", "Jump", "OffenseSpeed", "Ecm", "SensorCap",
                "SensorDivisor", "WeaponScale", "RangeRef", "ExcessValue", "RangeShort", "RangeMedium", "RangeLong",
                "VehiclePerRating"};
    else
        return std::nullopt;
    // Mod profiles predating VehiclePerRating omit it: default, do not fail closed.
    values.emplace("VehiclePerRating", 1.5);
    if (values.size() != keys.size()) return std::nullopt;
    for (const auto& key : keys) if (!values.count(key)) return std::nullopt;
    Profile p;
    p.version = static_cast<int>(version);
    p.armor = values.at("Armor"); p.structure = values.at("Structure");
    p.vehiclePerRating = values.at("VehiclePerRating");
    if (version == 3) {
        p.defensiveEquipment = values.at("DefensiveEquipment"); p.excess = values.at("ExcessValue");
    } else {
        p.defenseSpeed = values.at("DefenseSpeed"); p.jump = values.at("Jump"); p.offenseSpeed = values.at("OffenseSpeed");
    }
    if (version == 1) {
        p.defensiveEquipment = values.at("DefensiveEquipment"); p.unsustained = values.at("Unsustained");
        p.ammoPerShot = values.at("AmmoPerShot"); p.ammoCap = values.at("AmmoCap");
    } else if (version == 2) {
        p.ecm = values.at("Ecm"); p.sensorCap = values.at("SensorCap"); p.sensorDivisor = values.at("SensorDivisor");
        p.weaponScale = values.at("WeaponScale"); p.rangeRef = values.at("RangeRef"); p.excess = values.at("ExcessValue");
        p.rangeShort = values.at("RangeShort"); p.rangeMedium = values.at("RangeMedium"); p.rangeLong = values.at("RangeLong");
    }
    try { validate(p); } catch (const std::invalid_argument&) { return std::nullopt; }
    return p;
}

namespace {
int rounded(double result) {
    if (!std::isfinite(result) || result >= std::numeric_limits<int>::max())
        return std::numeric_limits<int>::max();
    return static_cast<int>(std::floor(result + 0.5));
}
// Weapons spend the sink budget in BV-per-heat order at full value; what does not fit keeps `excess` of its value.
int computeV2(const Layout& layout, const Variant& variant, const Components& components, const Profile& p) {
    std::vector<Weapon> weapons = components.weapons;
    for (const auto& w : weapons) { nonnegative(w.rating); nonnegative(w.heat); }
    std::stable_sort(weapons.begin(), weapons.end(), [](const Weapon& a, const Weapon& b) {
        const double ra = a.heat > 0 ? a.rating / a.heat : std::numeric_limits<double>::infinity();
        const double rb = b.heat > 0 ? b.rating / b.heat : std::numeric_limits<double>::infinity();
        return ra > rb;
    });
    double budget = variant.heatBudget, offense = 0;
    for (const auto& w : weapons) {
        const double fraction = w.heat > 0 ? std::min(1.0, budget / w.heat) : 1.0;
        offense += w.rating * (p.excess + (1 - p.excess) * fraction);
        budget = std::max(0.0, budget - w.heat * fraction);
    }
    offense *= (1 + variant.speed * p.offenseSpeed) * (1 + std::min(components.sensor, p.sensorCap) / p.sensorDivisor);
    const double defense = (layout.armor * p.armor + layout.structure * p.structure) *
        (1 + variant.speed * p.defenseSpeed + variant.jump * p.jump) * (1 + components.ecm * p.ecm);
    return rounded(defense + offense);
}

double round2(double v) { return std::floor(v * 100 + 0.5) / 100; }
int targetMovementModifier(double mp) { // tabletop TMM bands by movement points
    return mp < 3 ? 0 : mp < 5 ? 1 : mp < 7 ? 2 : mp < 10 ? 3 : mp < 18 ? 4 : mp < 25 ? 5 : 6;
}
// Canon (Sarna BV2) arithmetic on tabletop inputs. Layout = armor / internal structure points, Variant.speed = run MP,
// Variant.jump = jump MP, Variant.heatBudget = heat efficiency (6 + dissipation - movement heat), Weapon.rating = table BV.
//   defense = (armor*Armor + structure*Structure + equipment*DefensiveEquipment) * (1 + TMM/10), TMM = max(run, jump+1 band)
//   offense = sum(weapon BV) * speedFactor; weapons sorted by BV desc (heat asc on ties), cumulative heat past the
//             efficiency keeps ExcessValue (0.5) of its BV; speedFactor = round2((1 + (run + ceil(jump/2) - 5)/10)^1.2)
//   total   = round half up. Pure: the sort key is the whole weapon, so input order cannot change the result.
int computeCanon(const Layout& layout, const Variant& variant, const Components& components, const Profile& p) {
    std::vector<Weapon> weapons = components.weapons;
    for (const auto& w : weapons) { nonnegative(w.rating); nonnegative(w.heat); }
    std::sort(weapons.begin(), weapons.end(), [](const Weapon& a, const Weapon& b) {
        return a.rating != b.rating ? a.rating > b.rating : a.heat < b.heat;
    });
    double heat = 0, offense = 0;
    for (const auto& w : weapons) {
        heat += w.heat;
        offense += heat <= variant.heatBudget ? w.rating : w.rating * p.excess;
    }
    const double mp = variant.speed + std::ceil(variant.jump / 2);
    const double speedFactor = round2(std::pow(std::max(0.0, 1 + (mp - 5) / 10), 1.2));
    const int tmm = std::max(targetMovementModifier(variant.speed),
                             variant.jump > 0 ? targetMovementModifier(variant.jump) + 1 : 0);
    const double defense = (layout.armor * p.armor + layout.structure * p.structure +
                            components.defensiveEquipment * p.defensiveEquipment) * (1 + tmm / 10.0);
    return rounded(defense + offense * speedFactor);
}
} // namespace

double weaponRating(double damage, double volley, double recycle, double maxRange, const Profile& p) {
    validate(p);
    for (double v : {damage, volley, maxRange}) nonnegative(v);
    if (!(recycle > 0) || !std::isfinite(recycle)) throw std::invalid_argument("BV weapon needs a positive recycle time");
    return p.weaponScale * damage * volley / recycle * std::sqrt(maxRange / p.rangeRef);
}

int compute(const Layout& layout, const Variant& variant, const Components& components,
            const Profile& p) {
    validate(p);
    for (double v : {layout.armor, layout.structure, variant.speed, variant.jump,
                     variant.heatBudget, components.defensiveEquipment, components.ecm, components.sensor}) nonnegative(v);
    if (p.version == 3) return computeCanon(layout, variant, components, p);
    if (p.version == 2) return computeV2(layout, variant, components, p);
    std::vector<Weapon> weapons;
    double offense = 0;
    for (const auto& w : components.weapons) {
        nonnegative(w.rating);
        nonnegative(w.heat);
        if (w.ammoShots) {
            nonnegative(*w.ammoShots);
            if (*w.ammoShots == 0) continue;
            offense += w.rating * std::min(p.ammoCap, *w.ammoShots * p.ammoPerShot);
        }
        offense += w.rating * p.unsustained;
        weapons.push_back(w);
    }
    std::sort(weapons.begin(), weapons.end(), [](const Weapon& a, const Weapon& b) {
        if (a.heat == 0 || b.heat == 0) return a.heat == 0 && b.heat != 0;
        return a.rating / a.heat > b.rating / b.heat;
    });
    double budget = variant.heatBudget;
    for (const auto& w : weapons) {
        const double fraction = w.heat == 0 ? 1 : std::min(1.0, budget / w.heat);
        offense += w.rating * (1 - p.unsustained) * fraction;
        budget = std::max(0.0, budget - w.heat * fraction);
    }
    const double defense = (layout.armor * p.armor + layout.structure * p.structure +
        components.defensiveEquipment * p.defensiveEquipment) *
        (1 + variant.speed * p.defenseSpeed + variant.jump * p.jump);
    const double result = defense + offense * (1 + variant.speed * p.offenseSpeed);
    if (!std::isfinite(result) || result >= std::numeric_limits<int>::max())
        return std::numeric_limits<int>::max();
    return static_cast<int>(std::floor(result + 0.5));
}

int vehicleValue(double battleRating, const Profile& p) {
    validate(p);
    nonnegative(battleRating);
    const double result = battleRating * p.vehiclePerRating;
    if (!std::isfinite(result) || result >= std::numeric_limits<int>::max())
        return std::numeric_limits<int>::max();
    return static_cast<int>(std::floor(result + 0.5));
}
} // namespace mc2bv

// Offline report adapter: one numeric variant per line, no engine linkage.
#ifdef MC2_BV_REPORT_MAIN
#include <fstream>
#include <iostream>
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::ifstream file(argv[1]); // path-audit: loose-only; offline evaluator's explicit profile argument.
    const auto profile = mc2bv::readProfile(file);
    if (!profile) return 2;
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        if (!line.empty() && line[0] == 'V') { // "V <BattleRating>": vehicle profile value
            char tag{};
            double rating{};
            if (!(in >> tag >> rating)) return 2;
            try { std::cout << mc2bv::vehicleValue(rating, *profile) << '\n'; }
            catch (const std::invalid_argument&) { return 2; }
            continue;
        }
        mc2bv::Layout l;
        mc2bv::Variant v;
        mc2bv::Components c;
        unsigned count{};
        if (!(in >> l.armor >> l.structure >> v.speed >> v.jump >> v.heatBudget >>
              c.defensiveEquipment >> count) || count > 1024) return 2;
        if (profile->version == 2) { // v2 wire: "damage missiles recycle band heat" per weapon, then "ecm sensor"
            try {
                for (unsigned i = 0; i < count; ++i) {
                    double damage{}, missiles{}, recycle{}, heat{};
                    std::string band;
                    if (!(in >> damage >> missiles >> recycle >> band >> heat)) return 2;
                    const double reach = band == "long" ? profile->rangeLong : band == "medium" ? profile->rangeMedium
                                       : band == "short" ? profile->rangeShort : -1;
                    if (reach < 0) return 2;
                    c.weapons.push_back({mc2bv::weaponRating(damage, missiles, recycle, reach, *profile), heat, std::nullopt});
                }
                std::string extra2;
                if (!(in >> c.ecm >> c.sensor) || (in >> extra2)) return 2;
                std::cout << mc2bv::compute(l, v, c, *profile) << '\n';
            } catch (const std::invalid_argument&) { return 2; }
            continue;
        }
        for (unsigned i = 0; i < count; ++i) {
            mc2bv::Weapon w;
            std::string kind;
            if (!(in >> w.rating >> w.heat >> kind)) return 2;
            if (kind == "ammo") {
                double shots{};
                if (!(in >> shots)) return 2;
                w.ammoShots = shots;
            } else if (kind != "energy") return 2;
            c.weapons.push_back(w);
        }
        std::string extra;
        if (in >> extra) return 2;
        try { std::cout << mc2bv::compute(l, v, c, *profile) << '\n'; }
        catch (const std::invalid_argument&) { return 2; }
    }
}
#endif

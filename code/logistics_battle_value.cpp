#include "logistics_battle_value.h"

#include <algorithm>
#include <memory>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>

#include "battle_value.h"
#include "cmponent.h"
#include "game_rules.h"
#include "logisticsdata.h"
#include "file.h"
#include "logisticscomponent.h"
#include "logisticsvariant.h"
#include "mech_quirks.h"
#include "../GameOS/gameos/utils/mc2log.h"

namespace mc2bv {
const Profile* loadedProfile() {
    static const std::optional<Profile> profile = [] () -> std::optional<Profile> {
        File file;
        if (file.open("data/defs/rules/battle_value.fit") != NO_ERR) return std::nullopt;
        std::string text(file.fileSize(), '\0');
        if (!text.empty() && file.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(text.size())) != static_cast<long>(text.size()))
            return std::nullopt;
        std::istringstream in(text);
        return readProfile(in);
    }();
    return profile ? &*profile : nullptr;
}

// The Advanced rules' Battle Value weights (code/game_rules.h) applied to the shipped profile; stock rules return it untouched.
static Profile tunedProfile(const Profile& stock) {
    const mc2::rules::GameRules& rules = LogisticsData::instance ? LogisticsData::instance->rules() : mc2::rules::current();
    if (mc2::rules::advancedIsStock(rules)) return stock;
    Profile p = stock;
    p.weaponScale *= rules.bvWeapon / 100.0;
    p.armor *= rules.bvArmor / 100.0;
    p.structure *= rules.bvStructure / 100.0;
    p.excess = rules.bvExcess / 100.0;
    return p;
}

// The quirk table, read once and only when the rule asks; a bad file leaves it empty (no quirks) with one log line.
static const mc2::mech_quirks::Table& quirkTable() {
    static const mc2::mech_quirks::Table table = [] {
        const auto log = [](const std::string& line) { MC2_LOG(Core, Warn, "{}", line); };
        File file;
        if (file.open("data/career/mech_quirks.fit") != NO_ERR) { log("mech_quirks.fit: cannot be opened; no mech has quirks"); return mc2::mech_quirks::Table{}; }
        std::string text(file.fileSize(), '\0');
        if (!text.empty() && file.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(text.size())) != static_cast<long>(text.size())) {
            log("mech_quirks.fit: cannot be read; no mech has quirks");
            return mc2::mech_quirks::Table{};
        }
        return mc2::mech_quirks::readTable(text, log);
    }();
    return table;
}

// The inputs mirror tools/battle_value.py (the offline calibration of the same calculator) one for one.
int variantValue(LogisticsVariant& variant) {
    const Profile* stockProfile = loadedProfile();
    if (!stockProfile) return 0;
    const mc2::rules::GameRules& rules = LogisticsData::instance ? LogisticsData::instance->rules() : mc2::rules::current();
    const Profile tuned = stockProfile->version == 2 ? tunedProfile(*stockProfile) : *stockProfile;
    const Profile* profile = &tuned;
    LogisticsComponent* parts[64];
    long count = 64;
    if (variant.getComponents(count, parts) != 0) return 0;

    Layout layout;
    layout.armor = variant.getArmor();
    if (const LogisticsChassis* chassis = variant.getChassis())
        layout.structure = std::accumulate(chassis->structure.begin(), chassis->structure.end(), 0.0);
    Variant v;
    v.speed = variant.getSpeed();
    Components comps;
    double jumpHeat = 0; // jump jets draw from the sink budget before any weapon does
    for (long i = 0; i < count; ++i) {
        LogisticsComponent& c = *parts[i];
        if (c.isWeapon()) {
            double reach = c.getRangeType() == LogisticsComponent::LONG ? profile->rangeLong
                         : c.getRangeType() == LogisticsComponent::MEDIUM ? profile->rangeMedium : profile->rangeShort;
            // The Advanced rules' per-class reach replaces the band's for its weapons (the sqrt(reach / RangeRef) term of the weapon value).
            if (profile->version == 2 && c.getRangeType() <= LogisticsComponent::LONG) {
                mc2::rules::StockBands bands;
                bands.hi[0] = static_cast<float>(profile->rangeShort); bands.hi[1] = static_cast<float>(profile->rangeMedium); bands.hi[2] = static_cast<float>(profile->rangeLong);
                const float custom = mc2::rules::overriddenReach(rules.weaponRange, c.getID(), c.getRangeType(), bands);
                if (custom > 0.0f) reach = custom;
            }
            if (c.getRecycleTime() <= 0) continue;
            comps.weapons.push_back({weaponRating(c.getDamage(), c.getMissilesOnHit(), c.getRecycleTime(), reach, *profile),
                                     std::trunc(c.getHeat())});
        } else if (c.getType() == COMPONENT_FORM_JUMPJET) {
            v.jump = 1;
            jumpHeat += std::trunc(c.getHeat());
        } else if (c.getType() == COMPONENT_FORM_ECM) comps.ecm = std::max<double>(comps.ecm, c.getDamage());
        else if (c.getType() == COMPONENT_FORM_SENSOR) comps.sensor = std::max<double>(comps.sensor, c.getDamage());
    }
    v.heatBudget = std::max(0.0, static_cast<double>(variant.getMaxHeat()) - jumpHeat);
    const int value = compute(layout, v, comps, *profile);
    if (!rules.mechQuirks) return value;   // off: the old number, untouched
    return mc2::mech_quirks::corrected(value, mc2::mech_quirks::quirksOf(quirkTable(), variant.getFileName(), variant.getName()));
}
} // namespace mc2bv

#include <cctype>
#include "difficulty_estimate.h"
#include "logisticsdata.h"
#include "logisticsmech.h"
#include "logisticspilot.h"

namespace mc2bv {
std::string lanceDifficultyLine() {
    namespace dif = mc2::difficulty;
    if (!LogisticsData::instance) return {};
    const int mission = dif::missionIndex(LogisticsData::instance->getCurrentMission());
    float lance = 0.0f;
    for (LogisticsMech* mech : LogisticsData::instance->getForceGroup()) {
        if (!mech) continue;
        const LogisticsPilot* pilot = mech->getPilot();
        lance += dif::mechStrength(variantValue(*mech->getVariant()), pilot ? pilot->getGunnery() : 50.0f, pilot ? pilot->getPiloting() : 50.0f);
    }
    const dif::Tier* tier = dif::tierFor(dif::ratio(lance, mission, LogisticsData::instance->rules().ai));
    if (!tier) return {};
    std::string text = std::string("ESTIMATED DIFFICULTY: ") + tier->name;
    for (char& c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
}
} // namespace mc2bv

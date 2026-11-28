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
#include "file.h"
#include "logisticscomponent.h"
#include "logisticsvariant.h"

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

// The inputs mirror tools/bv_calibration_report.py (the offline calibration of the same calculator) one for one.
int variantValue(LogisticsVariant& variant) {
    const Profile* profile = loadedProfile();
    if (!profile) return 0;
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
    std::unordered_map<int, double> ammo;     // ammo id -> shots carried
    std::unordered_map<int, int> users;       // ammo id -> weapons drawing on it
    double nonWeaponHeat = 0;
    for (long i = 0; i < count; ++i) {
        const LogisticsComponent& c = *parts[i];
        if (c.getType() == COMPONENT_FORM_AMMO) ammo[c.getID()] += c.getRecycleTime();
        if (const_cast<LogisticsComponent&>(c).isWeapon() && c.getAmmo() != 0) ++users[c.getAmmo()];
    }
    for (long i = 0; i < count; ++i) {
        LogisticsComponent& c = *parts[i];
        if (c.isWeapon()) {
            Weapon w{c.getBattleRating(), c.getHeat(), std::nullopt};
            if (c.getAmmo() != 0) w.ammoShots = ammo[c.getAmmo()] / users[c.getAmmo()];
            comps.weapons.push_back(w);
            continue;
        }
        nonWeaponHeat += c.getHeat();
        if (c.getType() == COMPONENT_FORM_JUMPJET) v.jump = 1;
        else if (c.getType() == COMPONENT_FORM_ECM) comps.defensiveEquipment += c.getBattleRating();
    }
    v.heatBudget = std::max(0.0, static_cast<double>(variant.getMaxHeat()) - nonWeaponHeat);
    return compute(layout, v, comps, *profile);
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
    std::string text = std::string("DIFFICULTY: ") + tier->name + " - " + tier->line;
    for (char& c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
}
} // namespace mc2bv

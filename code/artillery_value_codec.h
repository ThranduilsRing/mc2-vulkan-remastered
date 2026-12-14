// Artillery value fields; native ArtilleryData remains the legacy reader ABI.
#pragma once
#include "artlry.h"
#include "object_value_codec.h"

namespace mc2::save {
inline constexpr auto artilleryTag = fourcc('A', 'R', 'T', 'Y');
struct ArtilleryRecord {
    ArtilleryData value{};
    void serialize(Archive& a) {
        auto& v = value;
        gameObjectFields(a, v);
        a(v.artilleryType, v.teamId, v.commanderId);
        if (v.artilleryType < 0 || v.artilleryType >= NUM_ARTILLERY_TYPES)
            a.reject("artillery_type");
        auto& s = v.info.strike;
        a(s.timeToImpact, s.timeToLaunch, s.sensorRange, s.timeToBlind,
          s.sensorSystemIndex, s.contactUpdate);
        // Active slots index Team::teams, Commander::commanders and the sensor pool from these;
        // unused slots hold uninitialized teamId/commanderId (objectTypeNum 0), so they stay unchecked.
        if (v.objectTypeNum != 0 && (v.teamId < -1 || v.teamId >= MAX_TEAMS ||
            v.commanderId < -1 || v.commanderId >= MAX_COMMANDERS ||
            s.sensorSystemIndex < -1 || s.sensorSystemIndex >= MAX_SENSORS))
            a.reject("artillery_indices");
        for (auto& character : s.timeString) a(character);
        bool inView = false; // Camera-derived; preserve the wire slot, rebuild after load.
        a(s.explosionOffFlags, v.effectId, v.bombRunStarted, inView,
          v.iFacePosition.x, v.iFacePosition.y, v.iFacePosition.z);
        if (a.reading()) v.inView = false;
    }
};
// Only inView is derived among ArtilleryData class fields. The sensor pool
// index and contact-update clock survive; sensor contacts themselves rebuild
// in loadActivateAndFinalize. Runtime bomber/appearance/effect owners and
// presentationInitialized/presentationImpactStarted remain outside this
// record: init() clears them and presentationUpdate reconstructs the effects.
}

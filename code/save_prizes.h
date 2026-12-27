#pragma once
#include <iterator>
#include <string>

namespace mc2::save {
// A script can give away a wreck just once. The saved roster already names
// its new owner, so it cannot tell the result page who lost the unit.
inline void writePrizes(auto& fit, auto& objects)
{
    bool started = false;
    for (long i = 0; i < objects.numMechs; ++i) {
        auto* mech = objects.getMech(i);
        if (!mech || !mech->prizeWreck) continue;
        if (!started) {
            fit.writeBlock("PrizeWrecks");
            started = true;
        }
        const auto key = "Unit" + std::to_string(mech->getHandle());
        fit.writeIdLong(key.c_str(), mech->prizeLossTeam ? mech->prizeLossTeam->getId() : -1L);
    }
}

inline void restorePrizes(auto& fit, auto& objects, const auto& teams)
{
    if (fit.seekBlock("PrizeWrecks") != 0) return;
    for (long i = 0; i < objects.numMechs; ++i) {
        auto* mech = objects.getMech(i);
        if (!mech || !(mech->isDisabled() || mech->isDestroyed())) continue;
        const auto key = "Unit" + std::to_string(mech->getHandle());
        long team = -1;
        if (fit.readIdLong(key.c_str(), team) != 0 || team < -1 || team >= std::ssize(teams)) continue;
        mech->prizeWreck = true;
        mech->prizeLossTeam = team < 0 ? nullptr : teams[team];
    }
}
}

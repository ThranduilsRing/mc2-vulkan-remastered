#pragma once
// Switching the MODS rows of a RUNNING campaign (owner 12-11: every rule editable at any time; a part that no longer fits or exists is simply
// removed and the player told). The mech bay writes the campaign to a scratch save under the NEW rules and returns to the main menu, which
// remounts the layers and loads that save in repair mode (logisticsdata_save.cpp readSavedVariant, logisticsvariant_package.cpp setLoadout):
// the same sequence as the Load dialog, so mounting, catalog rebuild and save validation stay on one tested path.
#include <string>

namespace mc2::rules_switch {
struct State {
    std::string pendingSave;    // scratch save the main menu loads next ("" = no switch pending)
    bool        repairLoad = false;   // the load now running is a rules switch: unknown parts are dropped, overlapping parts repacked
};
inline State& state() { static State s; return s; }
inline bool tolerantLoad() { return state().repairLoad; }
}  // namespace mc2::rules_switch

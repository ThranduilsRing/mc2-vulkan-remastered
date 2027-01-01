// mission_facts_game.h -- calls the one mission reader from the game's loader (tag MISSION_INIT).
#pragma once

#include <string>

class Mission;

namespace mc2::facts {

// Once the movers exist: reads the mission text the loader holds and prints one summary line when the tag is asked for.
void reportLoadedMission(Mission& loaded, const std::string& fitText);

}   // namespace mc2::facts

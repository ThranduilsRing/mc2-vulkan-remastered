// mission_facts_game.h -- calls the one mission reader from the game's loader (tag MISSION_FACTS).
#pragma once

#include <string>
#include <string_view>

namespace mc2::facts {

// Once the movers exist: reads the mission text the loader holds and prints one summary line when the tag is asked for.
void reportLoadedMission(std::string_view mission, const std::string& fitText);

}   // namespace mc2::facts

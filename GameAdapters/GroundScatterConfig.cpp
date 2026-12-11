// GameAdapters/GroundScatterConfig.cpp
//
// Pure (no engine, no GPU) part of the GroundScatter boundary: reconfigure() and
// deriveActive(). Compiled into the game library and the offline unit tests.

#include "GroundScatter.h"

#include <cstring>

namespace GameAdapters {
namespace GroundScatter {

ApplyReport reconfigure(const RequestedConfig& requested, const ActiveConfig& active)
{
    // 06.2: every field applies on the next mission load (vegetation is built once per load).
    (void)requested; (void)active;
    return ApplyReport{Apply::NextMissionLoad, Apply::NextMissionLoad};
}

ActiveConfig deriveActive(bool moduleOn, bool cardsOn, const char* coverName)
{
    ActiveConfig a;
    if (!moduleOn) return a;
    const bool named   = coverName && coverName[0] != '\0';
    const bool pebbles = named && std::strcmp(coverName, "pebbles") == 0;
    if (cardsOn || (named && !pebbles)) a.groundCover = Level::Low;
    if (named) a.rocks = Level::Low;
    return a;
}

} // namespace GroundScatter
} // namespace GameAdapters

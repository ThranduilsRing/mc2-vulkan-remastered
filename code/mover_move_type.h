#pragma once

enum MoveType {
    MOVETYPE_GROUND,
    MOVETYPE_AIR,
    MOVETYPE_DRONE,
    NUM_MOVETYPES
};

// MC2X keeps drones distinct from aircraft, but both use the air path map.
constexpr long moveLevelForType(long type) {
    return type == MOVETYPE_GROUND ? 0 :
        (type == MOVETYPE_AIR || type == MOVETYPE_DRONE) ? 2 : -1;
}

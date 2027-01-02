// The game's hard-ground distance field, built at load from what each drawer draws. Main thread only; nothing reads it yet
// except its own log line.
#pragma once
#include "hard_field.h"
#include <cstdint>
#include <vector>

namespace gos_terrain_indirect {

// The bake's per-tile decisions for the map as they will be published at the first draw, captured at load before anything
// is published. owner is row * mapSide + col; words holds the two planes of the cement words.
struct HardFieldInputs {
    long mapSide = 0;
    std::vector<uint8_t> owner;
    std::vector<uint32_t> words;
};

struct HardAt {
    bool valid = false;
    float slabDistance = -32.0f, roadDistance = -32.0f;
    uint32_t slabRecord = 0, roadRecord = 0;
};

extern mc2hard::Field g_hardField;

const mc2hard::Field& HardField();
HardAt hardAt(float wx, float wy);

// Gate MC2_HARD_FIELD_AUDIT: once after each full build, when the first road bake has published, compares the field with its
// drawn sources and with today's coverage and logs HARD_AUDIT lines. Main thread; changes nothing.
void AuditHardField();

// Called by the decal bake: the decisions of a bake that publishes nothing, and the tiles a mutation named.
void SetHardFieldPreview(HardFieldInputs&& inputs);
void ClearHardFieldPreview();
void HardFieldMarkTile(uint32_t tile);
void HardFieldMarkAll();
long RoadOwnerSide();   // mapSide of the published road owner record, 0 when none

}  // namespace gos_terrain_indirect

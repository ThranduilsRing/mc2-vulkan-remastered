// One line per mission system that owns an optional block in the in-mission save:
//   MC2_MISSION_SYSTEM(name, tag, version)     tag 0 = the system has no save block
// Add rows at the END. The order of the rows is the order they are written, cleared and restored in, so a row may rely on the
// rows above it. The record named `name` is defined in mission_systems.cpp; the tag and version also feed save_sections.h.
// No include guard: this file is read several times with different MC2_MISSION_SYSTEM definitions.
MC2_MISSION_SYSTEM(stance, mc2::save::tagStance, 1)
MC2_MISSION_SYSTEM(probe_cells, mc2::save::tagProbeCells, 1)

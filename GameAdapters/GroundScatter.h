// GameAdapters/GroundScatter.h
//
// DECLARATION ONLY (VEGETATION-06.1). Proposed boundary for the ground-scatter
// engine feature of docs/VEGETATION-MODULE.md sections 5.3 and 6.4. Nothing
// defines or calls these yet; VEGETATION-06.2 extracts VegetationAdapter and
// the rock adapter behind it. Not part of any runtime path; no gates.
//
// Ownership rules (the contract this header fixes):
//   - CPU placement policy only. No Vulkan handles, pipelines or buffers appear
//     here; those stay in the VFX island (vulkan_vfx_island.cpp).
//   - Two generators (cover cards, rock meshes) and two GPU passes stay
//     separate. They share lifecycle, PlacementInputs and ViewParams only.
//   - ActiveConfig is latched once per mission load (MissionLoadSequence B0)
//     and is the only config code reads. RequestedConfig is what options store.
//   - PlacementInputs is built once per load and borrowed (never owned) by load().
//   - Tree policy never enters this header (trees stay in the tree adapter).

#pragma once

#include <cstddef>
#include <cstdint>

class Terrain;
class MissionMap;

namespace GameAdapters {
namespace GroundScatter {

// ---- Configuration (doc 6.4) ----------------------------------------------

enum class Level : std::uint8_t { Off = 0, Low = 1, High = 2 };

// What the options UI stores and shows.
struct RequestedConfig {
    Level groundCover = Level::Off;
    Level rocks       = Level::Off;
};

// Latched at load; every field applies on the NEXT mission load.
struct ActiveConfig {
    Level groundCover = Level::Off;
    Level rocks       = Level::Off;
};

// When a requested change takes effect. Per-view params are Live.
enum class Apply : std::uint8_t { Live, NextMissionLoad };

struct ApplyReport {
    Apply groundCover = Apply::NextMissionLoad;
    Apply rocks       = Apply::NextMissionLoad;
};

// Pure: compares requested to active, reports per field. No side effects.
ApplyReport reconfigure(const RequestedConfig& requested, const ActiveConfig& active);

// ---- Placement inputs (doc 5.3) --------------------------------------------

// Units: wu = MC2 world units (TerrainObject position space).
// Order: cell index is row-major (row = Y cell, col = X cell), matching Terrain.
struct PlacementInputs {
    const Terrain*      terrain         = nullptr;  // classify + hard-surface source; required
    const MissionMap*   gameMap         = nullptr;  // occupancy; nullptr in the editor biome view (no MOVE packet)
    const std::uint8_t* forestMask      = nullptr;  // one byte per cell, nonzero = mission-marked forest; null = no forest
    std::size_t         forestMaskCells = 0;        // byte count at forestMask (0 when null)
    std::uint32_t       mapSeed         = 0;        // mapSeed(terrainName): same seed => same population, any caller
};

// ---- Per-view parameters (doc 6.2) -----------------------------------------

enum class ViewClass : std::uint8_t { Tactical = 0, Chase = 1, Cockpit = 2 };

struct ViewParams {
    ViewClass viewClass      = ViewClass::Tactical;
    float     coverMaxDistWu = 0.0f;  // wu; Tactical: unused (the s_blockMeta lodLevel rule keeps applying)
    float     coverDensity   = 1.0f;  // fraction [0,1] of the LOADED population drawn, by stable per-instance hash
};

// ---- Lifecycle (doc 6.1, step B4 and unload) --------------------------------

// B4. Builds the cover and rock populations for `active`; ensures VFX pipelines
// if either is active. Returns false only on a failure that leaves nothing drawn.
bool load(const ActiveConfig& active, const PlacementInputs& inputs);

// Per frame. Submits draw commands for the active generators. No-op when unloaded.
void flush(const ViewParams& view,
           const float* terrainLightDir_4f, float timeSeconds,
           float camChunkX, float camChunkY, float camChunkZ);

// Mission end. Mission-scoped state dies here; safe to call when never loaded.
void unload();

// ---- Diagnostics (log-only; the T0b/T5 population-hash proofs) -------------

struct Diagnostics {
    std::uint64_t coverPopulationHash = 0;  // hash of placed cover instances (0 = none)
    std::uint64_t rockPopulationHash  = 0;  // hash of placed rock instances (0 = none)
    std::uint32_t coverInstances      = 0;
    std::uint32_t rockInstances       = 0;
};
Diagnostics diagnostics();

} // namespace GroundScatter
} // namespace GameAdapters

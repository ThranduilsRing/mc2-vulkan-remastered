// Shared offline and mission-load evaluator of the existing terrain macro-color response.
#pragma once
#include "snow_slab_objects.h"
#include "terrain_surface_asset.h"
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>

namespace mc2terrain {
struct SurfaceCookInput {
    std::span<const SurfaceColor> color;
    // The original resolved atlas can exceed the cooked image size. Sample bytes directly
    // rather than expanding a 5120+ square source to a second float image at load time.
    std::span<const uint8_t> rgba;
    bool srgb = false;
    static constexpr uint32_t kMaxSourceSide = 16384;
    uint32_t colorWidth = 0, colorHeight = 0;
    float topLeftX = 0, topLeftY = 0, worldSpan = 0;
    std::span<const float> shore;
    uint32_t shoreWidth = 0, shoreHeight = 0;
    std::array<float, 4> shoreBounds{}; // north-west x/y, width/height in world units
    float waterElevation = 0;
    bool followCoast = false;
    bool sharp = false; // no nine-tap blur: the colour image itself is the ground (streets, runways)
    bool staticBreakup = false; // encoded in macroColor alpha; editable tint stays in the shader
    uint32_t outputWidth = 0, outputHeight = 0;
};

std::vector<SurfaceColor> surfaceColorsFromRgba(std::span<const uint8_t> rgba, bool srgb);
bool validSurfaceCookInput(const SurfaceCookInput& input);
uint64_t surfaceCookSourceHash(const SurfaceCookInput& input);
// UVs have the original atlas convention (north at v=0); caller validates input once per cook.
SurfaceColor evaluateSurfaceMacro(const SurfaceCookInput& input, float u, float v);
float evaluateSurfaceBreakup(float worldX, float worldY);
// Maximum vertical deviation from the native fixed TL-BR fine mesh, per stride.
// Non-divisible footprints stay fine so a coarse capture cannot truncate coverage.
std::array<float, 6> terrainPatchHeightErrors(std::span<const float> heights, uint32_t side,
    uint32_t originX, uint32_t originY, uint32_t quadsX, uint32_t quadsY);
// Padded (side + 2) lattice, same indexing as SurfaceGradients::texels; 1 = open, lower = occluded.
std::vector<float> cookTerrainShapeAo(std::span<const float> heights, uint32_t side, float cellWorld);
// bakeAo = false leaves SurfaceGradients::ao empty (a height patch keeps the mission's earlier bake).
std::optional<SurfaceGradients> cookSurfaceGradients(std::span<const float> heights, uint32_t side, bool bakeAo = true);
// A cook that runs beside the load: `cancel` set stops it at the next band (nothing is returned), belowNormal lowers its workers.
struct SurfaceCookControl {
    const std::atomic<bool>* cancel = nullptr;
    bool belowNormal = false;
};
std::optional<SurfaceAsset> cookSurface(const SurfaceCookInput& input, const SurfaceCookControl& control = {});
void setCurrentThreadBelowNormal();

// What a cook started early hands to the island: the packed-cache hit, or the cooked asset with its packed RGBA8 colours.
struct EarlyCookResult {
    uint64_t key = 0;   // packedSurfaceSourceHash of the inputs the job was given
    std::optional<PackedSurfaceAsset> packed;
    std::optional<SurfaceAsset> cooked;
    std::vector<uint32_t> colors;
    const char* origin = "none";
};
// One early cook at a time, on its own thread. The job owns every byte it reads. take() joins and hands the result over only when
// its key is the one the caller computed from the final inputs; abandon() and a new start() cancel and join, and drop the result.
class EarlyCookSlot {
public:
    using Job = std::function<std::optional<EarlyCookResult>(const std::atomic<bool>& cancel)>;
    EarlyCookSlot();
    EarlyCookSlot(const EarlyCookSlot&) = delete;
    EarlyCookSlot& operator=(const EarlyCookSlot&) = delete;
    ~EarlyCookSlot();
    void start(Job job);
    std::optional<EarlyCookResult> take(uint64_t key);
    void abandon();
    bool running() const { return state_ != nullptr; }
private:
    struct State;
    std::unique_ptr<State> state_;
};
// `left` and `top`: the world place of the map's corner (texel 0, 0); `sunX`, `sunY`, `sunZ`: toward the sun, unit length.
void spreadPavingSnow(std::span<const uint8_t> base, std::span<uint8_t> rgba, int w, int h, float span, float left, float top,
                      float sunX, float sunY, float sunZ, std::span<const SlabObject> objects);
// Which sides of each cement-atlas cell its asphalt reaches: bit 0 north, 1 south, 2 west, 3 east (row-major cells).
std::vector<uint8_t> roadArtSides(std::span<const uint8_t> atlas, int atlasSide, int grid, int count);
enum class RoadTile : uint8_t { Empty, Paved, Runway, Other };
inline std::vector<RoadTile> roadTiles;

// What a tile's overlay is, kept from load: the overlay table is purged before the first draw, and the
// legacy roadTiles only exist when road layers load. Soft and Bridge stay Other for every roadTiles reader.
enum class FieldKind : uint8_t { Empty, Paved, Runway, Other, Soft, Bridge };
inline std::vector<FieldKind> fieldKinds;

// The ids are the Overlays enum of mapdata.h (terrain_init.cpp asserts it); this header cannot include it.
inline FieldKind fieldKindOf(int overlay) {
    switch (overlay) {
    case -1: return FieldKind::Empty;
    case 0: case 2: return FieldKind::Soft;                  // DIRT_ROAD, ROUGH
    case 1: case 6: case 12: return FieldKind::Paved;        // PAVED_ROAD, DAMAGED_ROAD, X_DAMAGED_PAVED
    case 7: return FieldKind::Runway;
    case 14: case 15: case 16: return FieldKind::Bridge;     // OBRIDGE, X_PAVED_ROAD_BRIDGE, DAMAGED_BRIDGE
    default: return FieldKind::Other;
    }
}
inline void setFieldKind(long row, long col, long side, int overlay) {
    const size_t i = static_cast<size_t>(row) * side + col;
    if (fieldKinds.size() == static_cast<size_t>(side) * side && i < fieldKinds.size()) fieldKinds[i] = fieldKindOf(overlay);
}
inline RoadTile roadTileOf(FieldKind kind) {
    return kind == FieldKind::Paved ? RoadTile::Paved : kind == FieldKind::Runway ? RoadTile::Runway
         : kind == FieldKind::Empty ? RoadTile::Empty : RoadTile::Other;
}
inline constexpr uint32_t kRoadDecal = 1u << 23;
bool markAsphalt(std::span<uint32_t> words, int side, std::span<const RoadTile> tiles, std::span<const uint8_t> art);
// Roads that stop in open ground, for snow to bury their last metres (drawing only; terrain_snow_slab.slang). `words`:
// the cement words, plane 0 pads and plane 1 road art, side^2 each, tile row 0 at the north edge. An end has its road
// (by the art: in-town roads are painted into the paving cells) joined behind, none to the sides or ahead, and no solid
// paving ahead. Every tile with a street gets its sides in the road word, bits 17 (north), 18 (south), 19 (west), 20
// (east); an end also bit 21 (it crosses the tile) or 22 (it stops at the middle). Ends at the map edge or at an object
// are left. Returns the ends as {x, y, side 0..3}.
std::vector<std::array<int, 3>> markRoadEnds(std::span<uint32_t> words, int side, std::span<const uint8_t> art,
                                             std::span<const SlabObject> objects);
// RGBA8 = grass, dirt, snow, concrete; rock is the remaining weight. Terrain
// material indices and authored control weights override the legacy color import.
// MC2_SNOW_LOOK: what decides where on a snow map the snow lies (the painted map only says how much a region has).
struct SnowShape {
    std::span<const float> height;   // heightSide^2 map vertices, row 0 at the south edge
    uint32_t heightSide = 0;
    float span = 0;                  // world units across the map
    float sun[3] = {0, 0, 1};        // unit direction to the sun, x/y world, z up
    float waterLevel = -1e30f;
    float* ground = nullptr;          // out, 3 floats: mean painted colour of the bare land beside the snow
};
std::vector<uint8_t> cookSurfaceMaterials(const SurfaceAsset& surface,
    std::span<const float> materials, uint32_t side, std::span<const uint8_t> control, uint32_t controlSide,
    uint32_t width, uint32_t height, bool sandProfile = false,
    float snowNearTexels = 0.0f,   // > 0: MC2_SNOW_LOOK, snow from the painted colour (shade counts near bright snow)
    const SnowShape* snowShape = nullptr);   // with it: the painted share, laid out by sun, wind and ground shape
// The one wind of a snow map (shader twin: snow_cover.slang snowWindTo): away from the sun, turned by +35 degrees.
inline std::array<float, 2> snowWindTo(float sunX, float sunY) {
    const float len = std::sqrt(sunX * sunX + sunY * sunY);
    if (len < 0.0001f) return {0.8f, -0.6f};
    const float ax = -sunX / len, ay = -sunY / len;
    return {0.819152f * ax - 0.573576f * ay, 0.573576f * ax + 0.819152f * ay};
}

} // namespace mc2terrain

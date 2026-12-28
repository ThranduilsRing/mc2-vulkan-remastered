// Shared offline and mission-load evaluator of the existing terrain macro-color response.
#pragma once
#include "terrain_surface_asset.h"
#include <atomic>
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
    EarlyCookSlot() = default;
    EarlyCookSlot(const EarlyCookSlot&) = delete;
    EarlyCookSlot& operator=(const EarlyCookSlot&) = delete;
    ~EarlyCookSlot() { abandon(); }
    void start(Job job);
    std::optional<EarlyCookResult> take(uint64_t key);
    void abandon();
    bool running() const { return state_ != nullptr; }
private:
    struct State;
    std::unique_ptr<State> state_;
};
// RGBA8 = grass, dirt, snow, concrete; rock is the remaining weight. Terrain
// material indices and authored control weights override the legacy color import.
std::vector<uint8_t> cookSurfaceMaterials(const SurfaceAsset& surface,
    std::span<const float> materials, uint32_t side, std::span<const uint8_t> control, uint32_t controlSide,
    uint32_t width, uint32_t height, bool sandProfile = false);
} // namespace mc2terrain

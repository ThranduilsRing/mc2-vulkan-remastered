// terrain_field_store.h - CPU-owned terrain inputs for native rendering.
//
// WHAT: the height field (mapSide^2 floats, whole-map and patch writes), the per-vertex cement words, and the 4x visual height
// bake with its mip maxes, each with a version that changes on every write. Versions are unique for the process (0 = never
// written), so a recreated store never matches a version a consumer copied from the previous one.
// Patch writes (including craters) change the version used by native consumers to refresh their copies.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>
#include "../../RenderCore/KtxLoader.h"
#include "terrain_surface_asset.h"

namespace mc2terrain {

// A width x height row-major image of one texel type (the shore sidecars), empty until written.
template <typename Texel>
struct FieldImage {
    std::vector<Texel> texels;
    int width = 0;
    int height = 0;
    uint64_t version = 0;
};

// The terrain colormap atlas as its GL upload took it: RGBA8 texels (R first) or the level-0 BC7 blocks of a .ktx2 sidecar.
struct ColormapAtlas {
    static constexpr uint32_t kRgba8 = 37, kRgba8Srgb = 43, kBc7Unorm = 145, kBc7Srgb = 146;   // VkFormat values
    std::vector<uint8_t> bytes;
    int width = 0;
    int height = 0;
    uint32_t vkFormat = 0;
    uint64_t version = 0;
    size_t byteCount = 0;   // what the level was, kept after the bytes are dropped
    std::function<std::shared_ptr<const std::vector<uint8_t>>()> reload;   // reads the same file again; empty = the bytes are never dropped
    // The whole level: the held bytes, else read again (and then only held by the caller). Null when a reread does not match what was uploaded.
    std::shared_ptr<const std::vector<uint8_t>> get() const;
};

// Validated RGBA8 slot upload, including the synthesized normal for an absent cliff slot.
bool flatCliffSlots(std::span<const uint8_t> pixels, size_t layerBytes);

// Cooked detail-normal layers: one BC7 or RGBA8 linear image holding every layer, level-major (level 0 of all layers, then level 1, ...),
// with its full mip chain. Absent (null image) when any used layer has no cooked sidecar; the renderer then imports the TGA slots.
struct MaterialNormalArray {
    std::shared_ptr<const RenderCore::KtxImage> image;   // null once the card has the array (dropImage); readers go through get()
    uint32_t layers = 0;                                  // 0 = no array
    uint64_t version = 0;
    bool grassSourceAo = false;   // grass layer is the cooked turf, whose normal-texel B channel holds source AO
    bool cliffDisplacementFlat = false;   // layer 5 (cliff) alpha is 255 in every texel of every mip: the cliff march and height normal do nothing
    uint32_t side = 0, vkFormat = 0;      // what the image was, kept after it is dropped
    int mipCount = 0;
    size_t bytes = 0;
    std::function<std::shared_ptr<const RenderCore::KtxImage>()> reload;   // reads the same files again; empty = the image is never dropped
    bool present() const { return layers != 0; }
    // The whole image: the held one, else read again (and then only held by the caller). Null when a reread does not match what was uploaded.
    std::shared_ptr<const RenderCore::KtxImage> get() const;
};

// Layers stacked into one array image, level-major (normals: BC7 or RGBA8; the others: BC7 only). Null when a layer does not fit.
std::shared_ptr<RenderCore::KtxImage> stackNormalLayers(std::span<const RenderCore::KtxImage> layers);
std::shared_ptr<RenderCore::KtxImage> stackBc7Layers(std::span<const RenderCore::KtxImage> layers);

enum class WaterShoreHeightKind : int32_t {
    RawHeight = 0,
    ShoreSdf = 1,
};

class TerrainFieldStore {
public:
    // Whole-map writes. Return false (with a log line) and keep the previous field on a null / empty / oversized input.
    bool setHeight(const float* elevations, int mapSide);
    bool setCementWords(const uint32_t* words, int count);
    bool setVisualHeight(const float* fine, int side, const float* mipMaxes, int mipFloats);
    void clearVisualHeight();   // mission change: a missing or rejected bake must not leave the previous one
    // Lifts shallow isolated sub-water pits of the stored visual height above the plane (see fillShallowPonds); the plane is only
    // known once the mission's water block is read, after the bake was stored. Returns the vertices lifted.
    size_t liftShallowPonds(float waterElev);

    // A (quadCountX + 1) x (quadCountY + 1) row-major block at (originX, originY). Rejected (with a log line) unless it fits
    // the stored map of the same side.
    bool patchHeight(const float* rows, int originX, int originY, int quadCountX, int quadCountY, int mapSide);

    // The grid rectangles written by patchHeight since the last take (x0, y0, x1, y1 in vertices, inclusive); a whole-map setHeight clears it.
    struct HeightPatch { int x0, y0, x1, y1; };
    std::vector<HeightPatch> takeHeightPatches() { std::vector<HeightPatch> out; out.swap(patches_); return out; }

    const std::vector<float>& height() const { return height_; }
    int mapSide() const { return mapSide_; }
    uint64_t heightGeneration() const { return heightGeneration_; }
    uint64_t patchSerial() const { return patchSerial_; }   // successful patchHeight calls, ever
    uint64_t heightVersion() const { return heightVersion_; }

    // Valley-fog floor: the regional low ground under each vertex (the height field's minimum over a 8-cell radius, then a
    // 4-cell box blur), mapSide^2 floats in the height field's layout. The valley-fog layer fills from here up to
    // floor + thickness, so basins fill and ridges stand clear. Rebuilt on first read after every height write.
    const std::vector<float>& fogFloor() const { if (fogFloorVersion_ != heightVersion_) bakeFogFloor(); return fogFloor_; }
    float fogFloorMax() const { fogFloor(); return fogFloorMax_; }

    const std::vector<uint32_t>& cementWords() const { return cement_; }
    uint64_t cementVersion() const { return cementVersion_; }

    // Fine bake (side^2 floats) followed by the mip maxes, the layout the shaders index.
    const std::vector<float>& visualHeight() const { return visual_; }
    const std::vector<float>& waterShoreCells() const { return waterShoreCells_; }
    int visualSide() const { return visualSide_; }
    int visualMipFloats() const { return visualMipFloats_; }
    uint64_t visualHeightVersion() const { return visualVersion_; }

    bool setTerrainTypes(const float* types, int side);
    bool setControlMap(const uint8_t* rgba, int side);
    bool setOverlay(const uint8_t* rgba, int width, int height);
    const FieldImage<float>& terrainTypes() const { return terrainTypes_; }
    const FieldImage<uint8_t>& controlMap() const { return controlMap_; }
    const FieldImage<uint8_t>& overlay() const { return overlay_; }

    // Clear the previous mission's shore data; native draws must not read an empty field.
    void clearShoreFields();

    // The water shore sidecars of the loaded mission: the shoreline mask (RGBA8: signed distance, wet, foam, valid) and the
    // hi-res shore height (R32F). Rejected (with a log line, previous image kept) on a null or out-of-range size.
    bool setShorelineMask(const uint8_t* rgba, int width, int height);
    bool setWaterShoreHeight(const float* heights, int width, int height);
    bool setWaterShoreHeight(const float* heights, int width, int height, WaterShoreHeightKind kind);
    const FieldImage<uint8_t>& shorelineMask() const { return shorelineMask_; }   // 4 bytes a texel
    const FieldImage<float>& waterShoreHeight() const { return waterShoreHeight_; }
    WaterShoreHeightKind waterShoreHeightKind() const { return waterShoreHeightKind_; }

    // World (x,y) pairs of the loaded mission's trees (the forest-floor mask is splatted from them); a new version on every set.
    // `leafy` and `conifers`: the subsets of `xy` that shed leaves and needles (the forest floor); palms are in neither.
    void setTreePositions(std::vector<float> xy, std::vector<float> leafy = {}, std::vector<float> conifers = {});
    const std::vector<float>& leafTreePositions() const { return leafXY_; }
    const std::vector<float>& treePositions() const { return treeXY_; }
    const std::vector<float>& coniferPositions() const { return coniferXY_; }
    uint64_t treeVersion() const { return treeVersion_; }

    // Cliff relief keep-out of the loaded mission: one byte per 32 wu cell (side = 4 * quads), 1 = no relief there (something to stand on: passable
    // ground, road, cement, building, tree). Uploaded once per map load; a new version on every set.
    void setReliefKeepOut(std::vector<uint8_t> cells, int side);
    const std::vector<uint8_t>& reliefKeepOut() const { return reliefKeepOut_; }
    int reliefKeepOutSide() const { return reliefKeepOutSide_; }
    uint64_t reliefKeepOutVersion() const { return reliefKeepOutVersion_; }

    // The cement / road overlay atlas of the loaded mission (RGBA8, R first), as the GL atlas was uploaded. Rejected (with a log
    // line, previous image kept) on a null or out-of-range size.
    bool setCementAtlas(const uint8_t* rgba, int width, int height);
    const FieldImage<uint8_t>& cementAtlas() const { return cementAtlas_; }   // 4 bytes a texel

    // Rejected (with a log line, previous atlas kept) on an empty input, an edge out of range, an unknown format or a byte count
    // that is not one level of that format at that size.
    bool setColormapAtlas(std::span<const uint8_t> bytes, int width, int height, uint32_t vkFormat);
    const ColormapAtlas& colormapAtlas() const { return colormapAtlas_; }
    // The card has the atlas: let go of the CPU bytes (size, format and version stay). Ignored without a reload (an RGBA8 atlas has no file).
    using ColormapReload = std::function<std::shared_ptr<const std::vector<uint8_t>>()>;
    void setColormapAtlasReload(ColormapReload reload);   // after the matching setColormapAtlas: the file that made the bytes, read again
    void dropColormapAtlasBytes();

    // Every layer must be BC7 UNORM, square, the same size and mip-complete; otherwise the previous array is cleared.
    bool setMaterialNormals(std::span<const RenderCore::KtxImage> layers);
    const MaterialNormalArray& materialNormals() const { return materialNormals_; }
    void setGrassSourceAo(bool on) { materialNormals_.grassSourceAo = on && static_cast<bool>(materialNormals_.image); }

    // TERRAIN-BAKE: the baked ground-detail array (tools/mc2texcook/bake_terrain_detail.py): BC7 UNORM, square, the same size, mip-complete.
    // Layers: grass L, dirt L, rock L, forest L, grass H, dirt H. Cleared (and false returned) on any mismatch; the shader then keeps the old taps.
    bool setBakedDetail(std::span<const RenderCore::KtxImage> layers);
    const MaterialNormalArray& bakedDetail() const { return bakedDetail_; }

    // FOREST-FLOOR (GroundRockLook bit 32768): needle and leaf litter, layers colour+height x2 then slope normals x2; the same
    // BC7 rules as the baked array. Cleared (and false returned) on any mismatch or an empty span.
    bool setLitter(std::span<const RenderCore::KtxImage> layers);
    const MaterialNormalArray& litter() const { return litter_; }

    // The card has the array: let go of the CPU copy. Ignored for an array without a reload (it could not be read again).
    using ArrayReload = std::function<std::shared_ptr<const RenderCore::KtxImage>()>;
    void setMaterialNormalsReload(ArrayReload reload);   // after the matching set call; the files that made the array, read again
    void setBakedDetailReload(ArrayReload reload);
    void setLitterReload(ArrayReload reload);
    void dropMaterialNormalsImage();
    void dropBakedDetailImage();
    void dropLitterImage();

    bool setSurfaceAsset(SurfaceAsset asset, uint64_t expectedSource);
    bool loadSurfaceAsset(std::span<const uint8_t> bytes, uint64_t expectedSource);
    void keepMaterialSamples();   // once the colours are packed for the card: the full float picture (256 MB at 4096) goes, the materials read the same texels
    void clearSurfaceAsset();
    const SurfaceAsset& surfaceAsset() const { return surfaceAsset_; }
    uint64_t surfaceVersion() const { return surfaceVersion_; }

private:
    void bakeFogFloor() const;

    std::vector<float> height_;
    std::vector<HeightPatch> patches_;
    mutable std::vector<float> fogFloor_;
    mutable float fogFloorMax_ = 0.0f;
    mutable uint64_t fogFloorVersion_ = 0;
    int mapSide_ = 0;
    uint64_t patchSerial_ = 0;
    uint64_t heightGeneration_ = 0;   // whole-field replacements, including save restores
    uint64_t heightVersion_ = 0;
    std::vector<uint32_t> cement_;
    uint64_t cementVersion_ = 0;
    std::vector<float> visual_;
    std::vector<float> waterShoreCells_;
    int visualSide_ = 0;
    int visualMipFloats_ = 0;
    uint64_t visualVersion_ = 0;
    FieldImage<float> terrainTypes_;
    FieldImage<uint8_t> controlMap_, overlay_;
    FieldImage<uint8_t> shorelineMask_;
    FieldImage<float> waterShoreHeight_;
    WaterShoreHeightKind waterShoreHeightKind_ = WaterShoreHeightKind::RawHeight;
    FieldImage<uint8_t> cementAtlas_;
    std::vector<float> treeXY_;
    std::vector<float> leafXY_, coniferXY_;
    uint64_t treeVersion_ = 0;
    std::vector<uint8_t> reliefKeepOut_;
    int reliefKeepOutSide_ = 0;
    uint64_t reliefKeepOutVersion_ = 0;
    ColormapAtlas colormapAtlas_;
    MaterialNormalArray materialNormals_;
    MaterialNormalArray bakedDetail_;
    MaterialNormalArray litter_;
    SurfaceAsset surfaceAsset_;
    uint64_t surfaceVersion_ = 0;
};

}  // namespace mc2terrain

// The store owned by the terrain LOD-chunk subsystem: created by gos_TerrainLodChunk_Init, destroyed by
// gos_TerrainLodChunk_Destroy; null outside that window.
mc2terrain::TerrainFieldStore* gos_TerrainFieldStore();

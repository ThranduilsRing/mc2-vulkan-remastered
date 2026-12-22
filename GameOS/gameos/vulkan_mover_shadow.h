#pragma once
#include "shadow_mover_fit.h"
#include "vk_owned.h"
#include "vk_frame_ring.h"
#include "vk_desc_write_cache.h"
#include "vulkan_mech_island.h"   // Mc2MechDrawRun
#include "vulkan_shadow_island_live.h"
#include "../../RenderCore/gpu_abi/GpuStaticPropInstance.h"
#include <span>
#include <vector>

namespace mc2vk {
class VulkanContext;

// CPU union fit and receiver resources. The shadow island owns the one D16 image
// and lends its render pass to both prop and skinned caster pipelines.
class MoverShadowState {
public:
    bool init(VulkanContext& ctx, bool unionPath);
    void clearGeometry();
    bool cacheGeometry(const Mc2ShadowGeomFeed& feed, const void* vertices, const void* indices);
    bool prepare(uint64_t epoch, int mapSide, const float cameraRows[16], mc2shadow::Vec3 sun,
                 std::span<const GpuStaticPropInstance> props, std::span<const GpuStaticPropInstance> buildings, bool maskReady,
                 uint64_t stableKey = 0, size_t stableProps = 0);
    const std::vector<GpuStaticPropInstance>& props() const { return props_; }
    // Selected casters after the first rigidCount() are static buildings: they cast and receive in the raster map only, never in the RT mover TLAS.
    size_t rigidCount() const { return props_.size() - buildingsSelected_; }
    // The prop casters the raster map draws: all of props() without the ray-traced sun, else only the leaves the movers TLAS cannot place.
    const std::vector<GpuStaticPropInstance>& rasterProps() const { return rasterProps_; }
    // Set before prepare(): some in-view mech run is missing from the movers TLAS, so its spheres stay in the raster map's fit.
    void setMechsRaster(bool on) { mechsRaster_ = on; }
    const mc2shadow::MoverShadowFrame& frame() const { return frame_; }
    // stamp (optional, one per destination set): skips the binding-24 write when its sampler/view/layout did not change.
    // Binding 25 (a fresh frame-ring slice) is written every call.
    bool bind(VkDevice device, VkDescriptorSet set, VkImageView depth, bool ready, DescWriteStamp* stamp = nullptr) const;
    uint32_t actorCount() const { return actorCount_; }
    uint32_t visibleActorCount() const { return static_cast<uint32_t>(spheres_.size()-props_.size()); }
    // Set before prepare() of the frame: the mechs are traced from the frame TLAS, the raster map keeps only the rigid prop casters.
    void setRtMovers(bool on) { rtMovers_ = on; }
    bool rtMovers() const { return rtMovers_; }

    // Per-frame mech actor spheres (MC2 frame) and the instance -> actor map, stamped with the frame epoch. Called once per frame before the local-light passes; prepare() reuses it.
    void refreshMechActors(uint64_t epoch, const float cameraRows[16], mc2shadow::Vec3 sun);
    // Per-run draw masks for ShadowMechCasters::record: 1 = some mech of the run can matter to that map. False (mask all ones) when the map is unknown or the epoch is not the refreshed one.
    bool runMaskView(uint64_t epoch, const std::vector<Mc2MechDrawRun>& runs, std::vector<uint8_t>& mask) const { return mech_.viewMask(epoch, runs, mask); }
    bool runMaskLight(uint64_t epoch, const std::vector<Mc2MechDrawRun>& runs, const float pos[3], float farDistance, std::vector<uint8_t>& mask) const { return mech_.lightMask(epoch, runs, pos, farDistance, mask); }

private:
    void updateGround();
    mc2shadow::MechActorTable mech_;
    struct Bounds { mc2shadow::Vec3 lo, hi; bool valid = false; };
    mc2shadow::MoverSphere propSphere(const GpuStaticPropInstance& instance, const Bounds& bounds) const;
    void appendMechs(const float cameraRows[16], mc2shadow::Vec3 sun, float ground);
    VkDevice device_ = VK_NULL_HANDLE;
    std::vector<Bounds> bounds_;
    uint64_t boundsGeneration_ = 0;   // bumped whenever bounds_ changes; folded into the sphere cache key
    mc2shadow::StaticSphereCache propCache_, buildingCache_;   // PERF: static prop spheres per registry generation
    std::vector<GpuStaticPropInstance> props_;
    size_t buildingsSelected_ = 0;
    std::vector<mc2shadow::MoverSphere> spheres_;
    std::vector<GpuStaticPropInstance> rasterProps_;
    std::vector<mc2shadow::MoverSphere> rasterSpheres_;   // the raster map's fit set: rasterProps_ spheres, then the mechs it draws
    bool mechsRaster_ = true;
    std::vector<uint32_t> boneOffsets_;
    mc2shadow::MoverShadowFrame frame_{};
    uint64_t heightVersion_ = ~0ull;
    float ground_ = 0, extent_ = 0, mechRadius_ = 0;
    uint32_t mechGeneration_ = ~0u, actorCount_ = 0;
    bool rtMovers_ = false;
    // The engine frame ticket covers ALL receivers, unlike the producer's fence.
    FrameAlloc active_{};
    uint64_t activeFrame_=~0ull;
    OwnedBuffer inactive_;
    OwnedImage dummy_;
    OwnedImageView dummyView_;
    OwnedSampler sampler_;
};

// Fixed set-0 bindings 24 (raw depth) and 25 (frame UBO), shared by every
// receiver. Call after retiring the receiver's descriptor set for this frame.
bool bindMoverShadowDescriptors(VkDevice device, VkDescriptorSet set, DescWriteStamp* stamp24 = nullptr);
bool readMoverShadowSun(float (&sun)[4]);
}

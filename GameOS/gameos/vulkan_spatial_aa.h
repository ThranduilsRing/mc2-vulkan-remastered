#pragma once
#include <cstdint>
#include <memory>
#include <volk.h>
struct VkImageResource;
namespace mc2vk {
class VulkanContext;
// Resources belong to the present chain. prepare/reset require all users retired; record adds no submit or CPU wait.
class SpatialAA {
public:
    SpatialAA();
    ~SpatialAA();
    bool prepare(VulkanContext& ctx, const VkImageResource& output, int mode);
    void record(VkCommandBuffer cb, const VkImageResource& output);
    // MC2_POST_FUSE: SMAA 1x can take its input straight from the composite pass instead of copying the finished output. directView() is the
    // view the composite renders into (null when unavailable); call beginDirect() before that pass, then record() as usual.
    VkImageView directView();
    void beginDirect(VkCommandBuffer cb, const VkImageResource& output);
    uint64_t generation() const { return generation_; }   // changes whenever the resources (and so directView()) are rebuilt
    void submitted();
    void reset();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint64_t generation_ = 0;
    int failedMode_ = -1;
    uint32_t failedW_ = 0, failedH_ = 0;
};
}

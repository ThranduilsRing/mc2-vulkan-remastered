// vulkan_pt_reference.h -- the path-tracer reference picture: a standing, paused view gathered to the true light (sun, constant sky, 3 bounces).
//
// WHAT: with MC2_PT_REFERENCE=1 (or while `pt shot` runs) the present path replaces the scene colour by the running average of path-traced samples of the
// whole ray scene (vk_rt_scene). It is a reference and photo tool, not a game mode: what the picture holds and leaves out is docs/techniques/path-tracer.md.
// COST: with the switch unset and no shot pending nothing here allocates, registers or submits; every entry point returns after one cached flag test.
#ifndef MC2_VULKAN_PT_REFERENCE_H
#define MC2_VULKAN_PT_REFERENCE_H

#include <cstdint>
#include <string>

struct VkCommandBuffer_T;
struct VkImage_T;

namespace mc2vk::pt {

// The mission update reports the pause state each frame (never true in multiplayer); the switch shows the gathering picture only while it is set.
void setPaused(bool paused);

// Present side, composite command buffer open, scene colour in COLOR_ATTACHMENT_OPTIMAL: runs this frame's micro-batches (each a blocking submit under
// 20 ms) and, when an averaged picture exists, overwrites `image` with it. False = nothing written, the normal picture stands.
bool recordDisplay(VkCommandBuffer_T* cb, VkImage_T* image, uint32_t width, uint32_t height, uint32_t vkFormat);

// `pt shot <samples> <file>`: gathers `samples` per pixel at the current view, writes a PFM (32-bit float RGB), then returns to the normal picture.
// False with `why` when it cannot start (multiplayer, a shot already running, no ray query).
bool requestShot(uint32_t samples, const std::string& path, std::string& why);

}  // namespace mc2vk::pt

#endif  // MC2_VULKAN_PT_REFERENCE_H

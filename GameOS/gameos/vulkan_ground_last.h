// MC2_GROUND_LAST (ground_last.h): what the frame's passes call. Main thread only. Implemented in vulkan_terrain_island_run.cpp.
#pragma once
typedef struct VkCommandBuffer_T* VkCommandBuffer;   // the same typedef Vulkan declares; no header, no order against volk
#include <functional>

namespace mc2::ground_last {
// The scheduler's promise to drain() after the opaque props and plants. Without it the ground is drawn at its usual place.
void open();
void close();   // drains, then takes the promise back
void drain();   // records and submits the waiting draws now; nothing waiting = nothing happens
std::function<void(VkCommandBuffer)> peek();   // the waiting draws, to be recorded inside another pass's command buffer
void submitted();                              // that command buffer was submitted: the draws are used up
bool attach(std::function<void(VkCommandBuffer)> more);
}  // namespace mc2::ground_last

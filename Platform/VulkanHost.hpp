#pragma once
#include <vector>

namespace mc2::platform {
bool AppendVulkanSurfaceExtensions(std::vector<const char*>& extensions);
bool RetainVulkanDriver();
}

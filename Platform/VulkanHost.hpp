#pragma once
#include <vector>

namespace mc2::platform {
bool AppendVulkanSurfaceExtensions(std::vector<const char*>& extensions);
bool RetainVulkanDriver();
bool AllowOffscreenPresentFallback();
void LogLoadedGraphicsModules();
struct RenderDocModule {
    void* module;
    void* function;
    const char* missingModule;
};
RenderDocModule FindRenderDoc();
}

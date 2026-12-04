#include "ImGuiHost.hpp"
#include "imgui_impl_sdl3.h"

namespace mc2::platform {
void InitializeImGuiHost(SDL_Window* window) { ImGui_ImplSDL3_InitForVulkan(window); }
void BeginImGuiHostFrame() { ImGui_ImplSDL3_NewFrame(); }
void ShutdownImGuiHost() { ImGui_ImplSDL3_Shutdown(); }
}

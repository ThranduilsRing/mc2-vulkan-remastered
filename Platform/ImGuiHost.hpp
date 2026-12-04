#pragma once
struct SDL_Window;

namespace mc2::platform {
void InitializeImGuiHost(SDL_Window* window);
void BeginImGuiHostFrame();
void ShutdownImGuiHost();
}

#include "ToySceneHost.h"
#include "tool_vk_shell.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include "imgui.h"
#include "backends/imgui_impl_sdl3.h"
#include "backends/imgui_impl_vulkan.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char** argv) {
    const auto start = std::chrono::steady_clock::now();
    bool headless = false;
    int frames = 0;
    const char* screenshot = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--headless") == 0) headless = true;
        else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            char* end = nullptr;
            const long count = std::strtol(argv[++i], &end, 10);
            if (*end || count < 1 || count > 10000) return 2;
            frames = static_cast<int>(count);
        } else if (std::strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) screenshot = argv[++i];
        else {
            std::fprintf(stderr, "Usage: mc2_toy_scene [--headless --frames N --screenshot file.png]\n");
            return 2;
        }
    }
    if (headless && frames == 0) return 2;
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE;
    if (headless || toolvk::captureRequested()) flags |= SDL_WINDOW_HIDDEN;
    SDL_Window* window = SDL_CreateWindow("MC2 Toy Scene (stub host)", 1280, 720, flags);
    if (!window) {
        std::fprintf(stderr, "Window: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    toolvk::Shell shell;
    if (!toolvk::init(shell, window, "mc2_toy_scene")) {
        toolvk::shutdown(shell);
        ImGui::DestroyContext();
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    if (screenshot) {
        shell.capturePath = screenshot;
        shell.captureFrame = frames ? frames : 3;
    }
    toy_scene::StubToySceneHost stub;
    toy_scene::ToySceneHost& host = stub;
    const char* phases[] = {"P0 stock terrain", "P1 stock TGL mech", "P2 prop", "P3 water"};
    bool loaded[4]{};
    for (int i = 0; i < 4; ++i) loaded[i] = host.load(static_cast<toy_scene::Phase>(i));
    toy_scene::OrbitCamera camera;
    std::array<float, 3> sun{{-0.4f, -0.7f, -0.5f}};
    const char* reloadStatus = "Shader reload hook idle";
    bool running = true;
    bool timedOut = false;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT ||
                (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                 event.window.windowID == SDL_GetWindowID(window))) running = false;
        }
        if (!running) break;
        if (headless && std::chrono::steady_clock::now() - start > std::chrono::seconds(30)) {
            timedOut = true;
            break;
        }
        if (!toolvk::begin(shell)) { SDL_Delay(10); continue; }
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGui::Begin("Toy Scene");
        ImGui::TextUnformatted("Scene host is stubbed: no stock content rendered");
        for (int i = 0; i < 4; ++i) ImGui::Text("%s: %s", phases[i], loaded[i] ? "loaded" : "TODO");
        ImGui::SliderAngle("Orbit yaw", &camera.yaw);
        ImGui::SliderFloat("Elevation", &camera.elevation, 1.0f, 90.0f, "%.1f degrees");
        ImGui::SliderFloat("Distance", &camera.distance, 1.0f, 500.0f);
        ImGui::SliderFloat3("Sun direction", sun.data(), -1.0f, 1.0f);
        if (ImGui::Button("Reload shaders")) reloadStatus = host.reloadShaders();
        ImGui::TextUnformatted(reloadStatus);
        ImGui::End();
        host.draw({camera.view(), sun});
        ImGui::Render();
        if (toolvk::end(shell)) running = false;
        if (shell.frameNo == 1) {
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            std::printf("toy_scene startup_shell_ms=%.3f scene_ready=false\n", ms);
            std::fflush(stdout);
        }
        if (frames && shell.frameNo >= frames) running = false;
    }
    const bool success = !timedOut && !shell.submitFailed &&
        (!frames || shell.frameNo >= frames) && (!screenshot || shell.captureSucceeded);
    toolvk::shutdown(shell);
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return success ? 0 : 1;
}

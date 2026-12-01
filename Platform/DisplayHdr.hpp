#pragma once
struct SDL_Window;
namespace mc2::platform {
struct DisplayHdr {
    void* monitor = nullptr;
    bool cached = false;
    bool enabled = false;
    float peakNits = 1000.0f;
};
DisplayHdr QueryDisplayHdr(SDL_Window* window, DisplayHdr previous, bool refresh);
}

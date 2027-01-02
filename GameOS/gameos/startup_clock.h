#pragma once
// The process clock of the [TIME] lines. Lives in the gameos library so every target that uses it links it.
#include <SDL3/SDL.h>
#include <string_view>

extern Uint64 g_startup_t0;   // SDL performance counter at the top of main()
double startup_elapsed();
void startup_phase(std::string_view name);

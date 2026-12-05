#include "Platform/Dialog.hpp"
#include <SDL3/SDL_messagebox.h>
#include <cstdio>
namespace mc2::platform {
// A player who starts the game from a file manager has no terminal, so the fatal text (usually "no Vulkan device") must
// reach a window. SDL's message box works before SDL_Init and returns at once when there is no display.
void ShowNativeFatalDialog(const char* text) {
    std::fprintf(stderr, "MechCommander 2: %s\n", text ? text : "");
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MechCommander 2", text ? text : "", nullptr);
}
}

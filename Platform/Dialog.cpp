#include "Platform/Dialog.hpp"
#include <SDL2/SDL.h>
#include <cstdio>
namespace mc2::platform {
void ShowNativeFatalDialog(const char* text);
void ShowFatalDialog(const char* text, bool unattended) {
    if (unattended) {
        std::fprintf(stderr, "Platform fatal dialog suppressed: title=\"MechCommander 2\" text=%s\n", text);
        std::fflush(stderr);
        return;
    }
    ShowNativeFatalDialog(text);
}
int ShowDialog(const char* text, const char* title, unsigned type) {
    const unsigned icon = type & 0xf0u;
    const Uint32 flags = icon == 0x10u ? SDL_MESSAGEBOX_ERROR : icon == 0x30u ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_INFORMATION;
    if ((type & 0x0fu) == 1u) {
        const SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "OK"},
            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 2, "Cancel"}};
        const SDL_MessageBoxData box{flags, nullptr, title ? title : "", text ? text : "", 2, buttons, nullptr};
        int result = 2;
        if (SDL_ShowMessageBox(&box, &result) != 0 || result < 0) return 2;
        return result;
    }
    return SDL_ShowSimpleMessageBox(flags, title ? title : "", text ? text : "", nullptr) == 0 ? 1 : 0;
}
}

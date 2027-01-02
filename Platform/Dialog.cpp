#include "Platform/Dialog.hpp"
#include <SDL3/SDL.h>
#include <cstdio>
namespace mc2::platform {
void ShowNativeFatalDialog(const char* text);
void ShowFatalDialog(const char* text, bool unattended) {
    if (!unattended) g_windowsOpened.fetch_add(1);
    if (unattended) {
        std::fprintf(stdout, "Platform fatal dialog suppressed: title=\"MechCommander 2\" text=%s\n", text);
        std::fflush(stdout);
        return;
    }
    ShowNativeFatalDialog(text);
}
int ShowDialog(const char* text, const char* title, unsigned type) {
    g_windowsOpened.fetch_add(1);
    const unsigned icon = type & 0xf0u;
    const Uint32 flags = icon == 0x10u ? SDL_MESSAGEBOX_ERROR : icon == 0x30u ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_INFORMATION;
    if ((type & 0x0fu) == 1u) {
        const SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "OK"},
            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 2, "Cancel"}};
        const SDL_MessageBoxData box{flags, nullptr, title ? title : "", text ? text : "", 2, buttons, nullptr};
        int result = 2;
        if (!SDL_ShowMessageBox(&box, &result) || result < 0) return 2;
        return result;
    }
    return SDL_ShowSimpleMessageBox(flags, title ? title : "", text ? text : "", nullptr) ? 1 : 0;
}
}

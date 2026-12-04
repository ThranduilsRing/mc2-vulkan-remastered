#define NOMINMAX
#include "../GameStartup.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <io.h>
#include <SDL3/SDL_system.h>
#include <windows.h>
#include "../../GameOS/gameos/player_log.h"

// Hybrid GPU drivers read these exports when selecting an adapter.
extern "C" {
    __declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
    __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

namespace mc2::platform {
bool UsePlayerLog() { return _fileno(stdout) < 0 && _fileno(stderr) < 0; }

bool HasNativeStartupArgument(const char* name)
{
    for (int i = 1; i < __argc; ++i)
        if (std::strcmp(__argv[i], name) == 0)
            return true;
    return false;
}

void RedirectGameOutput(bool loggingEnabled)
{
    const char* nullDevice = "NUL";

    auto* log = loggingEnabled ? openPlayerLog("mc2.log", "mc2.prev.log") : nullptr;
    for (auto* stream : {stdout, stderr}) {
        if (!freopen(nullDevice, "w", stream))
            continue;
        // The two descriptors share one file position. NUL covers log open failure.
        if (log && _dup2(_fileno(log), _fileno(stream)) != 0 &&
            !freopen(nullDevice, "w", stream))
            continue;
        setvbuf(stream, nullptr, _IONBF, 0);
    }
    if (log)
        fclose(log);
}

namespace {
bool SDLCALL onDisplayMessage(void* userdata, MSG* event)
{
    if (event->message == WM_DISPLAYCHANGE)
        (*static_cast<void (**)()>(userdata))();
    return true;
}
}

void WatchDisplayChanges(void (*changed)())
{
    static auto callback = changed;
    SDL_SetWindowsMessageHook(onDisplayMessage, &callback);
}
}

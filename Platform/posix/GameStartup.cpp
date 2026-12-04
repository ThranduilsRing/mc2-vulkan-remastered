#include "../GameStartup.hpp"
#include <cstdio>
#include <initializer_list>

namespace mc2::platform {
bool HasNativeStartupArgument(const char*) { return false; }
bool UsePlayerLog() { return false; }

void RedirectGameOutput(bool)
{
    const char* nullDevice = "/dev/null";

    for (auto* stream : {stdout, stderr}) {
        if (!freopen(nullDevice, "w", stream))
            continue;
        setvbuf(stream, nullptr, _IONBF, 0);
    }
}

void WatchDisplayChanges(void (*)()) {}
}

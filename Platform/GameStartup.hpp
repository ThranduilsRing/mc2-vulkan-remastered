#pragma once

namespace mc2::platform {
bool UsePlayerLog();
void RedirectGameOutput(bool loggingEnabled);
void WatchDisplayChanges(void (*changed)());
bool HasNativeStartupArgument(const char* name);
}

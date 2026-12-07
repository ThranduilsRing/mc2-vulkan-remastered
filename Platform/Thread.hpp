#pragma once
#include <cstddef>
#include <cstdint>
namespace mc2::platform {
// Opaque native thread; the caller must join or detach exactly once.
void* StartThread(void (*entry)(), std::size_t stackBytes);
void JoinThread(void* thread);
void DetachThread(void* thread);
void GuardThreadStack();
void BackgroundThread();
void BelowNormalThreadPriority();
void LowestThreadPriority();
std::uint32_t CurrentThreadId();
bool DebuggerAttached();
}

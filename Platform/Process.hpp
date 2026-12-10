#pragma once
#include <cstdint>
#include <optional>
#include <string_view>
namespace mc2::platform {
bool OpenUrl(const char* url);
struct CpuSample { unsigned long long idle = 0, total = 0, self = 0; };
CpuSample SampleCpu();
int ProcessId();
// True while a process with this id exists (a reused id reads as alive). For sweeping state left by a dead owner.
bool ProcessAlive(int pid);
char* const* ProcessEnvironment();
std::optional<int> OtherGameProcesses();
[[noreturn]] void ExitImmediately(std::uint32_t code);
// Opens a folder only for an explicitly interactive crash dialog action.
void OpenFolder(const wchar_t* path);
bool EmitNativeDebugText(const char* text) noexcept;
bool EmitNativeDebugText(std::string_view text) noexcept;
bool IsBogusCallbackAddress(std::uintptr_t address);
bool SupportsShaderHotReload();
}

#include <string>
#include <vector>
namespace mc2::platform {
struct ChildProcess {
#ifdef _WIN32
    // Native launch scratch handles are closed on allocation failure, before ownership reaches a ChildProcess.
    struct Handle {
        void* value;
        explicit Handle(void* handle) noexcept : value(handle) {}
        Handle(const Handle&) = delete;
        Handle& operator=(const Handle&) = delete;
        ~Handle();
        void* release() noexcept { auto handle = value; value = nullptr; return handle; }
    };
#endif
    void* process = nullptr; void* job = nullptr; int errorCode = 0;
};
ChildProcess SpawnBackground(const std::vector<std::string>& args, const char* log, bool idle, bool managed);
std::optional<int> PollProcess(ChildProcess& child, unsigned timeoutMs = 0);
void CancelProcess(ChildProcess& child);
}

namespace mc2::platform {
std::vector<std::string> PythonCommand();
void SetProcessEnvironment(const char* key, const char* value);
}

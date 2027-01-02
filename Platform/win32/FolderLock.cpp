#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "../FolderLock.hpp"

namespace mc2::platform {
FolderLock FolderLock::take(const std::filesystem::path& folder) {
    // Share mode 0: a second open of the file fails while the first handle lives, and the OS closes the handle with the process.
    const std::filesystem::path file = folder / L"running.lock";
    HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle != INVALID_HANDLE_VALUE) return FolderLock(Status::Acquired, static_cast<long long>(reinterpret_cast<intptr_t>(handle)));
    const DWORD error = GetLastError();
    return FolderLock((error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION) ? Status::Busy : Status::Unavailable, kNone);
}
void FolderLock::release() noexcept {
    if (handle_ != kNone) CloseHandle(reinterpret_cast<HANDLE>(static_cast<intptr_t>(handle_)));
    handle_ = kNone;
}
}

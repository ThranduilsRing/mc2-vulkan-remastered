#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include "../FolderLock.hpp"

namespace mc2::platform {
FolderLock FolderLock::take(const std::filesystem::path& folder) {
    const std::filesystem::path file = folder / "running.lock";
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return FolderLock(Status::Unavailable, kNone);
    if (::flock(fd, LOCK_EX | LOCK_NB) == 0) return FolderLock(Status::Acquired, fd);
    const int error = errno;
    ::close(fd);
    return FolderLock(error == EWOULDBLOCK ? Status::Busy : Status::Unavailable, kNone);
}
void FolderLock::release() noexcept {
    if (handle_ != kNone) ::close(static_cast<int>(handle_));   // closing drops the flock
    handle_ = kNone;
}
}

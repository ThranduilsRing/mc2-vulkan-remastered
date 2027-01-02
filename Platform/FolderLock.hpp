#pragma once
#include <filesystem>
#include <utility>

namespace mc2::platform {
// One owner per folder: holds an exclusive OS lock on <folder>/running.lock for as long as the object lives.
// The OS drops the lock when the process ends in any way, so the file itself is never a stale marker and stays in place.
class FolderLock {
public:
    enum class Status {
        Acquired,     // this object holds the lock
        Busy,         // another process (or another FolderLock in this one) holds it
        Unavailable   // the folder is missing or cannot be written: says nothing about another owner
    };
    static FolderLock take(const std::filesystem::path& folder);

    FolderLock() = default;
    FolderLock(FolderLock&& other) noexcept : status_(other.status_), handle_(std::exchange(other.handle_, kNone)) { other.status_ = Status::Unavailable; }
    FolderLock& operator=(FolderLock&& other) noexcept {
        if (this != &other) { release(); status_ = other.status_; handle_ = std::exchange(other.handle_, kNone); other.status_ = Status::Unavailable; }
        return *this;
    }
    FolderLock(const FolderLock&) = delete;
    FolderLock& operator=(const FolderLock&) = delete;
    ~FolderLock() { release(); }

    Status status() const { return status_; }
    bool held() const { return status_ == Status::Acquired; }

private:
    static constexpr long long kNone = -1;
    FolderLock(Status status, long long handle) : status_(status), handle_(handle) {}
    void release() noexcept;
    Status status_ = Status::Unavailable;
    long long handle_ = kNone;   // HANDLE on Windows, file descriptor on posix
};
}

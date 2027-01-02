#pragma once
#include <filesystem>
#include <string>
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

// A folder named in a message or log line: UTF-8 bytes, never the ANSI code page (path::string() throws on Windows for a
// character the code page lacks, and these lines run before the game has a window).
inline std::string folderText(const std::filesystem::path& folder) {
    const auto text = folder.generic_u8string();
    return std::string(text.begin(), text.end());
}
inline std::string folderBusyLine(const std::filesystem::path& folder) {
    return "MechCommander 2 is already running with this user folder. Close the other game first. (" + folderText(folder) + ")";
}
inline std::string folderUnavailableLine(const std::filesystem::path& folder) {
    return "[USER_LOCK] " + folderText(folder) + " cannot be locked (missing or not writable); starting without it";
}
}

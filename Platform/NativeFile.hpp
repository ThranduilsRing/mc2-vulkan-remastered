#pragma once
#include <filesystem>
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <string_view>
#include <span>
#include <string>
#ifndef _WIN32
#include <unistd.h>
#endif

namespace mc2::platform {
int OpenLooseRead(const char* path, bool binary = false);
int OpenLooseOverwrite(const char* path);
int CreateLooseFile(const char* path);
int CloseLooseFile(int fd);
std::int64_t ReadLooseDescriptor(int fd, void* buffer, std::size_t size);
std::int64_t WriteLooseDescriptor(int fd, const void* buffer, std::size_t size);
std::int64_t SeekLooseFile(int fd, long offset, int origin);
long LooseFileLength(int fd);
std::time_t LooseFileMTime(int fd);
std::int64_t LoosePathSize(const char* path);
long LegacyLoosePathSize(const char* path);
bool QueryLoosePath(const char* path, std::time_t* modified = nullptr);
bool CanReadLoosePath(const char* path);
void MakeLooseFileWritable(const char* path, bool readable = false);
void MakeLooseDirectory(const char* path);

// On Windows, recover from a paging I/O error on a mapped file.
bool ReadMappedFile(bool (*read)(void*), void* context);
template<class Read>
bool ReadMappedFile(Read read)
{
    return ReadMappedFile([](void* context) { return (*static_cast<Read*>(context))(); }, &read);
}

class ReadOnlyMapping {
public:
    explicit ReadOnlyMapping(std::string_view path);
    ~ReadOnlyMapping();
    ReadOnlyMapping(const ReadOnlyMapping&) = delete;
    ReadOnlyMapping& operator=(const ReadOnlyMapping&) = delete;

    const std::uint8_t* data = nullptr;
    std::uint64_t size = 0;
private:
    void* file_ = nullptr;
    void* map_ = nullptr;
    int fd_ = -1;
};

class CacheWarmFile {
public:
    explicit CacheWarmFile(const char* path);
    ~CacheWarmFile();
    CacheWarmFile(const CacheWarmFile&) = delete;
    CacheWarmFile& operator=(const CacheWarmFile&) = delete;
    explicit operator bool() const { return handle_ != nullptr; }
    std::uint64_t size() const;
    std::size_t read(std::span<char> buffer);
private:
    void* handle_ = nullptr;
};

bool SupportsStartupCacheWarm();

// Extend long Windows paths for native file streams.
std::filesystem::path StreamPath(const std::filesystem::path& path);
// Exclusively stage, flush, then replace. Returns the failed operation, or nullptr.
std::FILE* OpenTraceFile(const std::filesystem::path& path);
std::string ReadReplaceableFile(const std::filesystem::path& path);
bool ReplaceNativeFile(const std::filesystem::path& source, const std::filesystem::path& destination, bool overwrite = true);
bool ReplaceConfigFile(const std::string& source, const std::string& destination);
const char* WriteStagedFile(const std::filesystem::path& path, std::span<const unsigned char> bytes);

// Where a staged write lands: a link is followed so the scratch file replaces its target, not the link; a write-protected file is
// refused, as opening it for writing would have been.
inline bool ResolveStagedDestination(const std::filesystem::path& requested, std::filesystem::path& destination)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    destination = requested;
    // Link by link, so a link whose target does not exist yet still lands on that target.
    for (int hops = 0; fs::is_symlink(fs::symlink_status(destination, ec)); ++hops) {
        if (hops == 40) return false;
        const fs::path target = fs::read_symlink(destination, ec);
        if (ec) return false;
        destination = target.is_absolute() ? target : destination.parent_path() / target;
    }
    const auto status = fs::status(destination, ec);
    if (!fs::exists(status) || fs::is_directory(status)) return true;
#ifdef _WIN32
    return (status.permissions() & fs::perms::owner_write) != fs::perms::none;
#else
    return access(destination.c_str(), W_OK) == 0;   // the user's own right, not the file's mode bits
#endif
}

// A log file directory/name that nothing outside directory can be reached through. Nothing is removed or emptied by name: the
// folder is opened without following a link or junction and held. Windows opens the file in it without following a link and
// without truncating, sharing no delete (so no link of it can go while it is checked), and keeps and empties through its handle
// only a plain file with one link inside the held folder. POSIX never opens an existing file: it makes a new one exclusively in
// the held folder and renames it over the name. A folder swapped between the two opens can at most leave a new empty file; it
// never reaches the bytes of one that exists. Test seams: betweenOpens runs after the folder is opened and before the file is,
// afterFileOpen right after the file open succeeds.
class ContainedLogFile {
public:
    ContainedLogFile() = default;
    ~ContainedLogFile() { close(); }
    ContainedLogFile(const ContainedLogFile&) = delete;
    ContainedLogFile& operator=(const ContainedLogFile&) = delete;
    bool open(const std::filesystem::path& directory, std::string_view name, void (*betweenOpens)() = nullptr,
        void (*afterFileOpen)() = nullptr);
    bool isOpen() const { return handle_ != nullptr || fd_ >= 0; }
    // A failed write closes the file: the rest of the log is dropped.
    void write(std::string_view text);
    void close();
private:
    void* handle_ = nullptr;
    int fd_ = -1;
};
}

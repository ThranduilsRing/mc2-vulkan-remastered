#pragma once
#include <filesystem>
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <string_view>
#include <span>
#include <string>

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
bool ReplaceNativeFile(const std::filesystem::path& source, const std::filesystem::path& destination);
bool ReplaceConfigFile(const std::string& source, const std::string& destination);
const char* WriteStagedFile(const std::filesystem::path& path, std::span<const unsigned char> bytes);
}

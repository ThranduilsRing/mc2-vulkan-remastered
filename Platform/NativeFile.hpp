#pragma once
#include <filesystem>
#include <cstdio>
#include <cstdint>
#include <string_view>
#include <span>
#include <string>

namespace mc2::platform {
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

// Extend long Windows paths for native file streams.
std::filesystem::path StreamPath(const std::filesystem::path& path);
// Exclusively stage, flush, then replace. Returns the failed operation, or nullptr.
std::FILE* OpenTraceFile(const std::filesystem::path& path);
std::string ReadReplaceableFile(const std::filesystem::path& path);
bool ReplaceNativeFile(const std::filesystem::path& source, const std::filesystem::path& destination);
bool ReplaceConfigFile(const std::string& source, const std::string& destination);
const char* WriteStagedFile(const std::filesystem::path& path, std::span<const unsigned char> bytes);
}

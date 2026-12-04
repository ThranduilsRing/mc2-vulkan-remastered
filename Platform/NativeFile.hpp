#pragma once
#include <filesystem>
#include <span>
#include <string>

namespace mc2::platform {
// Extend long Windows paths for native file streams.
std::filesystem::path StreamPath(const std::filesystem::path& path);
// Exclusively stage, flush, then replace. Returns the failed operation, or nullptr.
std::string ReadReplaceableFile(const std::filesystem::path& path);
bool ReplaceFile(const std::string& source, const std::string& destination);
const char* WriteStagedFile(const std::filesystem::path& path, std::span<const unsigned char> bytes);
}

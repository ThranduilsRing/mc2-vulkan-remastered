#include "platform_stdlib.h"

#if !defined(PLATFORM_WINDOWS)  // Windows: the CRT has its own _splitpath
#include <cstring>
#include <string_view>

namespace {
void copyPathPart(char* output, std::string_view part)
{
    if (output == nullptr) return;
    std::memcpy(output, part.data(), part.size());
    output[part.size()] = '\0';
}
}

void _splitpath(const char* path, char* drive, char* dir, char* name, char* ext)
{
    std::string_view input(path);
    const bool hasDrive = input.size() >= 2 && input[1] == ':';
    const auto driveLength = hasDrive ? 2u : 0u;
    copyPathPart(drive, input.substr(0, driveLength));
    input.remove_prefix(driveLength);

    const auto separator = input.find_last_of("/\\");
    const auto dirLength = separator == std::string_view::npos ? 0 : separator + 1;
    copyPathPart(dir, input.substr(0, dirLength));
    input.remove_prefix(dirLength);

    const auto extension = input.find_last_of('.');
    copyPathPart(name, input.substr(0, extension));
    copyPathPart(ext, input.substr(extension == std::string_view::npos ? input.size() : extension));
}
#endif

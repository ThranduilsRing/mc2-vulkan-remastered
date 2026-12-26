#ifndef PLATFORM_WINDOWS

#include "platform_io.h"
#include "Platform/DataPath.hpp"

#include <cerrno>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

std::string mc2_native_path(std::string_view path)
{
    return mc2::platform::ResolveDataPath(path);
}

int mc2_open(const char* path, int flags, mode_t mode)
{
    if ((flags & O_CREAT) != 0)
        return ::open(mc2_native_path(path).c_str(), flags, mode);

    const int descriptor = ::open(path, flags, mode);
    if (descriptor >= 0 || errno != ENOENT)
        return descriptor;

    return ::open(mc2_native_path(path).c_str(), flags, mode);
}

int mc2_stat(const char* path, struct stat* info)
{
    if (::stat(path, info) == 0)
        return 0;
    if (errno != ENOENT)
        return -1;

    return ::stat(mc2_native_path(path).c_str(), info);
}

long _filelength(int descriptor)
{
    struct stat info;
    if (::fstat(descriptor, &info) != 0)
        return -1;
    return static_cast<long>(info.st_size);
}

#endif

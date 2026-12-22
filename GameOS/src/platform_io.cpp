#if !defined(PLATFORM_WINDOWS)  // before the includes: Windows has no <unistd.h>
#include "platform_io.h"
#include "Platform/DataPath.hpp"

#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>

std::string mc2_native_path(std::string_view input)
{
    // One cached case-insensitive directory index shared with every data reader (Platform/DataPath.hpp).
    return mc2::platform::ResolveDataPath(input);
}

int mc2_open(const char* path, int flags, mode_t mode)
{
    if (!(flags & O_CREAT)) {
        const int fd = ::open(path, flags, mode);
        if (fd >= 0 || errno != ENOENT) return fd;
    }
    return ::open(mc2_native_path(path).c_str(), flags, mode);
}

int mc2_stat(const char* path, struct stat* info)
{
    if (::stat(path, info) == 0) return 0;
    if (errno != ENOENT) return -1;
    return ::stat(mc2_native_path(path).c_str(), info);
}

long _filelength(int fd) {
    struct stat buf;
    fstat(fd, &buf);
    return buf.st_size;
}

#endif // PLATFORM_WINDOWS

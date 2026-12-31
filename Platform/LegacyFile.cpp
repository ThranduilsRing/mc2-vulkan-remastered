#include "NativeFile.hpp"
#include "LegacyIo.hpp"
#include "DataPath.hpp"
#include <fcntl.h>
#include <string_view>

namespace mc2::platform {
int OpenLooseRead(const char* path, bool binary)
{
    if (!path || LoosePathSureAbsent(path)) return -1;
    const int flags = _O_RDONLY | (binary ? _O_BINARY : 0);
#ifdef PLATFORM_WINDOWS
    // The native picker passes UTF-8 absolute paths. Keep the legacy
    // narrow open for relative game assets and ANSI paths.
    const std::string_view name(path);
    if (name.size() > 2 && (name[1] == ':' || name.starts_with("\\") || name.starts_with("//"))) {
        try {
            const auto native = std::filesystem::u8path(name);
            if (native.is_absolute())
                return _wopen(StreamPath(native).c_str(), flags);
        } catch (const std::filesystem::filesystem_error&) {
            // An older caller can still supply a path in the Windows code page.
        }
    }
#endif
    return _open(path, flags);
}

int OpenLooseOverwrite(const char* path)
{
    const int fd = _open(path, _O_CREAT | _O_TRUNC | _O_BINARY | _O_RDWR, _S_IREAD | _S_IWRITE);
    if (fd >= 0) NoteLooseWrite(path);
    return fd;
}

int CreateLooseFile(const char* path)
{
    const int fd = _creat(path, _S_IWRITE);
    if (fd >= 0) NoteLooseWrite(path);
    return fd;
}
int CloseLooseFile(int fd) { return _close(fd); }
std::int64_t ReadLooseDescriptor(int fd, void* buffer, std::size_t size) { return _read(fd, buffer, size); }
std::int64_t WriteLooseDescriptor(int fd, const void* buffer, std::size_t size) { return _write(fd, buffer, size); }
std::int64_t SeekLooseFile(int fd, long offset, int origin) { return _lseek(fd, offset, origin); }
long LooseFileLength(int fd) { return _filelength(fd); }

std::time_t LooseFileMTime(int fd)
{
    struct _stat info;
    return _fstat(fd, &info) == 0 ? info.st_mtime : 0;
}

std::int64_t LoosePathSize(const char* path)
{
    if (LoosePathSureAbsent(path)) return -1;
    struct _stat64 info;
    return _stat64(ResolveDataPath(path).c_str(), &info) == 0 ? info.st_size : -1;
}

long LegacyLoosePathSize(const char* path)
{
    if (LoosePathSureAbsent(path)) return 0;
    struct stat info;
    return stat(ResolveDataPath(path).c_str(), &info) == 0 ? info.st_size : 0;
}

bool QueryLoosePath(const char* path, std::time_t* modified)
{
    if (LoosePathSureAbsent(path))
        return false;
    struct _stat info;
    if (mc2_stat(path, &info) != 0)
        return false;
    if (modified)
        *modified = info.st_mtime;
    return true;
}

void MakeLooseFileWritable(const char* path, bool readable)
{
    _chmod(path, _S_IWRITE | (readable ? _S_IREAD : 0));
}

bool CanReadLoosePath(const char* path) { return !LoosePathSureAbsent(path) && _access(ResolveDataPath(path).c_str(), 4) == 0; }

void MakeLooseDirectory(const char* path)
{
    _mkdir(path);
    NoteLooseWrite(path);
}
}

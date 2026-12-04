#include "NativeFile.hpp"
#include "LegacyIo.hpp"
#include <fcntl.h>

namespace mc2::platform {
int OpenLooseRead(const char* path, bool binary)
{
    return _open(path, _O_RDONLY | (binary ? _O_BINARY : 0));
}

int OpenLooseOverwrite(const char* path)
{
    return _open(path, _O_CREAT | _O_TRUNC | _O_BINARY | _O_RDWR, _S_IREAD | _S_IWRITE);
}

int CreateLooseFile(const char* path) { return _creat(path, _S_IWRITE); }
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
    struct _stat64 info;
    return _stat64(path, &info) == 0 ? info.st_size : -1;
}

long LegacyLoosePathSize(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 ? info.st_size : 0;
}

bool QueryLoosePath(const char* path, std::time_t* modified)
{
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

bool CanReadLoosePath(const char* path) { return _access(path, 4) == 0; }

void MakeLooseDirectory(const char* path) { _mkdir(path); }
}

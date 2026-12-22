// Legacy C-runtime file/descriptor names (_open, _access, _mkdir ...) for code written against the MSVC runtime.
// On Windows the names are the runtime's own; elsewhere they are mapped onto POSIX.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef PLATFORM_WINDOWS

#include <direct.h>
#include <io.h>

#define mc2_stat _stat

// POSIX spellings of runtime calls that exist under an underscore name.
#define access   _access
#define chdir    _chdir
#define dup2     _dup2
#define execve   _execve
#define fileno   _fileno
#define ftruncate _chsize
#define getcwd   _getcwd
#define isatty   _isatty
#define lseek    _lseek
#define unlink   _unlink
// read/write/close stay unmapped on purpose: the Windows versions take file descriptors only, so a mapping
// would silently break code that expects them to work on sockets (use closesocket() there).

#define random  rand
#define srandom srand

// access() mode bits. X_OK has no Windows meaning and is left undefined.
#define F_OK 0
#define W_OK 2
#define R_OK 4

#define ssize_t intptr_t   // pointer-sized signed, as on POSIX

#define STDERR_FILENO 2
#define STDIN_FILENO  0
#define STDOUT_FILENO 1

#else // POSIX host

#include <fcntl.h>
#include <string>
#include <string_view>
#include <unistd.h>

// Case-insensitive path lookup and the open/stat wrappers built on it (GameOS/src/platform_io.cpp).
std::string mc2_native_path(std::string_view path);
int mc2_open(const char* path, int flags, mode_t mode = 0666);
int mc2_stat(const char* path, struct stat* info);

inline int _mkdir(const char* path) { return mkdir(path, 0777); }
inline int _dup2(int from, int to) { return dup2(from, to) < 0 ? -1 : 0; }
long _filelength(int fd);

#define _access  access
#define _dup     dup
#define _fileno  fileno
#define _getpid  getpid
#define _rmdir   rmdir

#define _chmod   ::chmod
#define _close   ::close
#define _creat   ::creat
#define _fstat   ::fstat
#define _lseek   ::lseek
#define _open    mc2_open
#define _read    ::read
#define _stat    ::stat
#define _stat64  stat
#define _write   ::write

#define _O_CREAT  O_CREAT
#define _O_RDONLY O_RDONLY
#define _O_RDWR   O_RDWR
#define _O_TRUNC  O_TRUNC
constexpr auto _O_BINARY = 0;   // POSIX has no text mode

// Windows has no write-only permission: a writable file is readable too.
#define _S_IREAD  S_IREAD
#define _S_IWRITE (S_IWUSR | S_IRUSR | S_IRGRP | S_IROTH)

#endif // PLATFORM_WINDOWS

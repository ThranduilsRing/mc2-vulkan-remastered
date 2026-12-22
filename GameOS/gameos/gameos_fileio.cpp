// GameOS file stream handle and the gos_* file entry points, backed by stdio and std::filesystem.
#include "gameos.hpp"
#include "toolos.hpp"
#include "fileio.hpp"
#include "Platform/DataPath.hpp"
#include "mc2_czstring.h"
#include "platform_io.h"
#include "mc2fmt.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>

namespace {

// fopen mode string for each access level; null when the level is unknown.
const char* modeFor(gosEnum_FileWriteStatus access) {
    if (access == READONLY)
        return "rb";
    if (access == READWRITE) // created or truncated on open (toolos.hpp)
        return "w+b";
    if (access == APPEND)    // existing contents kept, writes land at the end
        return "a+b";
    return nullptr;
}

FILE* openFileStream(mc2::czstring filename, gosEnum_FileWriteStatus access) {
    const char* mode = modeFor(access);
    if (!filename || !mode)
        return nullptr;
    return mc2::platform::OpenData(filename, mode);
}

FILE* asStdio(void* handle) {
    return static_cast<FILE*>(handle);
}

// Entry points the port never implemented all fail the same way.
void notImplemented() {
    STOP(("gos function not implemented"));
}

} // namespace

gosFileStream::gosFileStream(mc2::czstring filename, gosEnum_FileWriteStatus access)
    : m_writeEnabled(access),
      m_hFile(openFileStream(filename, access)),
      m_Filename{},
      pNext(nullptr),
      BytesTransfered(0) {
    if (!filename)
        return;
    // gosASSERT is compiled out in release, so the length is checked before the copy.
    if (std::strlen(filename) >= MAX_PATH)
        STOP(("File name too long"));
    std::snprintf(m_Filename, sizeof m_Filename, "%s", filename);
}

gosFileStream::~gosFileStream() {
    if (m_hFile)
        std::fclose(asStdio(m_hFile));
}

DWORD gosFileStream::Seek(int offset, gosEnum_FileSeekType origin) {
    static const DWORD kFailed = static_cast<DWORD>(-1);
    if (!m_hFile)
        return kFailed;
    int whence = 0;
    if (origin == FROMSTART)
        whence = SEEK_SET;
    else if (origin == FROMCURRENT)
        whence = SEEK_CUR;
    else if (origin == FROMEND)
        whence = SEEK_END;
    else
        return kFailed;
    return static_cast<DWORD>(std::fseek(asStdio(m_hFile), offset, whence));
}

DWORD gosFileStream::Read(void* destination, DWORD size) {
    const bool usable = m_hFile && destination && size != 0;
    return usable ? static_cast<DWORD>(std::fread(destination, 1, size, asStdio(m_hFile))) : 0;
}

DWORD gosFileStream::Write(const void* source, DWORD size) {
    const bool usable = m_hFile && m_writeEnabled != READONLY && source && size != 0;
    return usable ? static_cast<DWORD>(std::fwrite(source, 1, size, asStdio(m_hFile))) : 0;
}

void __stdcall gos_OpenFile(HGOSFILE* out, mc2::czstring path, gosEnum_FileWriteStatus status) {
    gosFileStream* stream = new gosFileStream(path, status);
    *out = stream;
}

void __stdcall gos_CloseFile(HGOSFILE h) {
    delete h;
}

DWORD __stdcall gos_ReadFile(HGOSFILE h, void* dest, DWORD count) {
    return h->Read(dest, count);
}

DWORD __stdcall gos_WriteFile(HGOSFILE h, const void* src, DWORD count) {
    return h->Write(src, count);
}

DWORD __stdcall gos_FileSize(mc2::czstring name) {
    std::error_code failure;
    const std::uintmax_t length = std::filesystem::file_size(name, failure);
    if (failure) {
        STOP(("gos_FileSize failed"));
        return 0;
    }
    return static_cast<DWORD>(length);
}

bool __stdcall gos_FileExists(mc2::czstring name) {
    std::error_code ignored;
    return std::filesystem::exists(name, ignored);
}

__int64 __stdcall gos_FileTimeStamp(mc2::czstring) {
    return 0;
}

void __stdcall gos_GetCurrentPath(char* out, int capacity) {
    gosASSERT(out);
    std::error_code failure;
    const std::string where = std::filesystem::current_path(failure).string();
    const bool fits = capacity > 0 && where.size() < static_cast<size_t>(capacity);
    if (failure || !fits) {
        STOP(("Current path is longer than buffer provided for it"));
        return;
    }
    std::memcpy(out, where.data(), where.size());
    out[where.size()] = '\0';
}

void __stdcall gos_FileSetReadWrite(mc2::czstring) { notImplemented(); }

bool __stdcall gos_DoesFileExist(mc2::czstring) { notImplemented(); return false; }

bool __stdcall gos_CreateDirectory(mc2::czstring) { notImplemented(); return false; }

char* __stdcall gos_FindDirectories(mc2::czstring) { notImplemented(); return nullptr; }

char* __stdcall gos_FindDirectoriesNext() { notImplemented(); return nullptr; }

void __stdcall gos_FindDirectoriesClose() { notImplemented(); }

char* __stdcall gos_FindFiles(mc2::czstring) { notImplemented(); return nullptr; }

char* __stdcall gos_FindFilesNext() { notImplemented(); return nullptr; }

void __stdcall gos_FindFilesClose() { notImplemented(); }

void __stdcall gos_GetFile(mc2::czstring, BYTE**, SIZE_T*) { notImplemented(); }

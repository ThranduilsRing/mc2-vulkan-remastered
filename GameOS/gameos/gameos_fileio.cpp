#include "Platform/DataPath.hpp"
#include "mc2_czstring.h"
#include "gameos.hpp"
#include "toolos.hpp"
#include "fileio.hpp"
#include "platform_io.h"
#include "mc2fmt.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>


namespace {

FILE* openFileStream(mc2::czstring filename, gosEnum_FileWriteStatus access)
{
    if (!filename)
        return nullptr;

    switch (access)
    {
        case READONLY:
            return mc2::platform::OpenData(filename, "rb");
        case READWRITE: // read and write, created or cleared on open (toolos.hpp)
            return mc2::platform::OpenData(filename, "w+b");
        case APPEND:    // read and write, an existing file is kept; writes go to its end
            return mc2::platform::OpenData(filename, "a+b");
    }
    return nullptr;
}

} // namespace

gosFileStream::gosFileStream(mc2::czstring filename, gosEnum_FileWriteStatus access)
    : m_writeEnabled(access),
      m_hFile(openFileStream(filename, access)),
      m_Filename{},
      pNext(nullptr),
      BytesTransfered(0)
{
    // An over-long name must not overrun m_Filename (and gosASSERT is compiled out in release).
    if (filename && strlen(filename) >= MAX_PATH)
        STOP(("File name too long"));
    if (filename)
        std::snprintf(m_Filename, sizeof m_Filename, "%s", filename);
}

DWORD gosFileStream::Seek(int offset, gosEnum_FileSeekType origin)
{
    if (!m_hFile)
        return static_cast<DWORD>(-1);

    int direction;
    switch (origin)
    {
        case FROMSTART:   direction = SEEK_SET; break;
        case FROMCURRENT: direction = SEEK_CUR; break;
        case FROMEND:     direction = SEEK_END; break;
        default: return static_cast<DWORD>(-1);
    }
    return static_cast<DWORD>(std::fseek(static_cast<FILE*>(m_hFile), offset, direction));
}

DWORD gosFileStream::Read(void* destination, DWORD size)
{
    if (!m_hFile || !destination || size == 0)
        return 0;
    return static_cast<DWORD>(std::fread(destination, 1, size, static_cast<FILE*>(m_hFile)));
}

DWORD gosFileStream::Write(const void* source, DWORD size)
{
    if (!m_hFile || m_writeEnabled == READONLY || !source || size == 0)
        return 0;
    return static_cast<DWORD>(std::fwrite(source, 1, size, static_cast<FILE*>(m_hFile)));
}

gosFileStream::~gosFileStream()
{
    if (m_hFile)
        std::fclose(static_cast<FILE*>(m_hFile));
}

namespace {

// The unimplemented GameOS file entry points all report the same way.
void reportUnsupported()
{
    STOP(("gos function not implemented"));
}

} // namespace

void __stdcall gos_FileSetReadWrite(mc2::czstring)
{
    reportUnsupported();
}

DWORD __stdcall gos_FileSize(mc2::czstring FileName)
{
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(FileName, ec);
    if (ec)
    {
        STOP(("gos_FileSize failed"));
        return 0;
    }
    return static_cast<DWORD>(bytes);
}

__int64 __stdcall gos_FileTimeStamp(mc2::czstring)
{
    return 0;
}

void __stdcall gos_OpenFile(HGOSFILE* hfile, mc2::czstring path, gosEnum_FileWriteStatus status)
{
    *hfile = new gosFileStream(path, status);
}

DWORD __stdcall gos_ReadFile(HGOSFILE hfile, void* buffer, DWORD size)
{
    return hfile->Read(buffer, size);
}

DWORD __stdcall gos_WriteFile(HGOSFILE hfile, const void* buffer, DWORD size)
{
    return hfile->Write(buffer, size);
}

void __stdcall gos_CloseFile(HGOSFILE hfile)
{
    delete hfile;
}

bool __stdcall gos_DoesFileExist(mc2::czstring)
{
    reportUnsupported();
    return false;
}

bool __stdcall gos_CreateDirectory(mc2::czstring)
{
    reportUnsupported();
    return false;
}

char* __stdcall gos_FindDirectories(mc2::czstring)
{
    reportUnsupported();
    return nullptr;
}

void __stdcall gos_FindDirectoriesClose()
{
    reportUnsupported();
}

char* __stdcall gos_FindDirectoriesNext()
{
    reportUnsupported();
    return nullptr;
}

char* __stdcall gos_FindFiles(mc2::czstring)
{
    reportUnsupported();
    return nullptr;
}

void __stdcall gos_FindFilesClose()
{
    reportUnsupported();
}

char* __stdcall gos_FindFilesNext()
{
    reportUnsupported();
    return nullptr;
}

void __stdcall gos_GetCurrentPath(char* Buffer, int buf_len)
{
    gosASSERT(Buffer);
    std::error_code ec;
    const std::string cwd = std::filesystem::current_path(ec).string();
    if (ec || buf_len <= 0 || cwd.size() >= static_cast<size_t>(buf_len))
    {
        STOP(("Current path is longer than buffer provided for it"));
        return;
    }
    std::memcpy(Buffer, cwd.c_str(), cwd.size() + 1);
}

void __stdcall gos_GetFile(mc2::czstring, BYTE**, SIZE_T*)
{
    reportUnsupported();
}

bool __stdcall gos_FileExists(mc2::czstring FileName)
{
    std::error_code ec;
    return std::filesystem::exists(FileName, ec);
}

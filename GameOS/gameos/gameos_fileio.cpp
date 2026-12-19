#include "Platform/DataPath.hpp"
#include "mc2_czstring.h"
#include "gameos.hpp"
#include "toolos.hpp"
#include "fileio.hpp"

#include<string.h>

// gos_FileSize
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
//#include <unistd.h> // close()
#include "platform_io.h"
//

#include <cstdio>
#include "platform_io.h"

#include <errno.h>

#include "platform_io.h" // will be removed
#include "mc2fmt.h"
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

void __stdcall gos_FileSetReadWrite(mc2::czstring FileName)
{
    STOP(("gos function not implemented"));
}

DWORD __stdcall gos_FileSize(mc2::czstring FileName)
{
	int fd = _open(FileName, O_RDONLY);
    if(fd == -1) {
        STOP(("gos_FileSize failed"));
        return 0;
    }

    struct stat buf;
    fstat(fd, &buf);
    _close(fd);
    
    return buf.st_size;
}
__int64 __stdcall gos_FileTimeStamp(mc2::czstring FileName)
{
    return 0;
}
// HGOSFILE = gosFileStream*
void __stdcall gos_OpenFile(gosFileStream** out_fstream, mc2::czstring path, gosEnum_FileWriteStatus fwstatus)
{
    *out_fstream = new gosFileStream(path, fwstatus);
}

DWORD __stdcall gos_ReadFile(HGOSFILE hfile, void* buf, DWORD size)
{
    gosFileStream* fstream = hfile;
    return fstream->Read(buf, size);
}

DWORD __stdcall gos_WriteFile(HGOSFILE hfile, void const* buf, DWORD size)
{
    gosFileStream* fstream = hfile;
    return fstream->Write(buf, size);
}

void __stdcall gos_CloseFile(gosFileStream* hfile)
{
    gosFileStream* fstream = hfile;
    delete fstream;
}
////////////////////////////////////////////////////////////////////////////////
bool __stdcall gos_DoesFileExist(mc2::czstring FileName)
{
    STOP(("gos function not implemented"));
    return false;
}
bool __stdcall gos_CreateDirectory(mc2::czstring FileName)
{
    STOP(("gos function not implemented"));
    return false;
}
char* __stdcall gos_FindDirectories(mc2::czstring DirectoryName)
{
    STOP(("gos function not implemented"));
    return nullptr;
}
void __stdcall gos_FindDirectoriesClose()
{
    STOP(("gos function not implemented"));
}
char* __stdcall gos_FindDirectoriesNext()
{
    STOP(("gos function not implemented"));
    return nullptr;
}
char* __stdcall gos_FindFiles(mc2::czstring PathFileName)
{
    STOP(("gos function not implemented"));
    return nullptr;
}
void __stdcall gos_FindFilesClose()
{
    STOP(("gos function not implemented"));
}
char* __stdcall gos_FindFilesNext()
{
    STOP(("gos function not implemented"));
    return nullptr;
}

void __stdcall gos_GetCurrentPath(char* Buffer, int buf_len)
{
    gosASSERT(Buffer);
    if(getcwd(Buffer, buf_len) == nullptr) {
        int last_error = errno;
        STOP(("Current path is longer than buffer provided for it, getwd: %s\n", strerror(last_error)));
    }
}

void __stdcall gos_GetFile(mc2::czstring FileName, BYTE** MemoryImage, SIZE_T* Size)
{
    STOP(("gos function not implemented"));
}

// sebi
bool __stdcall gos_FileExists(mc2::czstring FileName)
{
    if(0 == access(FileName, F_OK))
        return true;
    return false;
}

////////////////////////////////////////////////////////////////////////////////

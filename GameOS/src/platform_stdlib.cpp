#include "platform_stdlib.h"

#ifndef PLATFORM_WINDOWS

#include <cstddef>
#include <cstring>

void _splitpath(const char* path, char* drive, char* dir, char* fname, char* ext)
{
    const char* remainder = path;

    if (path[0] != '\0' && path[1] == ':')
    {
        if (drive)
        {
            drive[0] = path[0];
            drive[1] = ':';
            drive[2] = '\0';
        }
        remainder = path + 2;
    }
    else if (drive)
    {
        drive[0] = '\0';
    }

    const char* last_slash = nullptr;
    for (const char* cursor = remainder; *cursor != '\0'; ++cursor)
    {
        if (*cursor == '/' || *cursor == '\\')
            last_slash = cursor;
    }

    const char* filename = remainder;
    if (last_slash)
    {
        if (dir)
        {
            const std::size_t length = static_cast<std::size_t>(last_slash - remainder) + 1;
            std::memcpy(dir, remainder, length);
            dir[length] = '\0';
        }
        filename = last_slash + 1;
    }
    else if (dir)
    {
        dir[0] = '\0';
    }

    const char* last_dot = nullptr;
    for (const char* cursor = filename; *cursor != '\0'; ++cursor)
    {
        if (*cursor == '.')
            last_dot = cursor;
    }

    if (last_dot)
    {
        if (fname)
        {
            const std::size_t length = static_cast<std::size_t>(last_dot - filename);
            std::memcpy(fname, filename, length);
            fname[length] = '\0';
        }
        if (ext)
            std::strcpy(ext, last_dot);
    }
    else
    {
        if (fname)
            std::strcpy(fname, filename);
        if (ext)
            ext[0] = '\0';
    }
}

#endif

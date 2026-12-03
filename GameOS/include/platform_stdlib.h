#pragma once

#include <stdio.h>
#include <stdlib.h>

#if !defined(PLATFORM_WINDOWS)
#include <errno.h>

#ifdef __cplusplus
extern "C" {
#endif
void _splitpath(const char* path, char* drive, char* dir, char* name, char* ext);
#ifdef __cplusplus
}
#endif

static inline int _putenv_s(const char* name, const char* value)
{
    const int result = *value ? setenv(name, value, 1) : unsetenv(name);
    return result == 0 ? 0 : errno;
}

#define _alloca alloca
#endif

#pragma once  // C string calls with one spelling on every platform
#include <stddef.h>
#include <stdio.h>  // not needed here, but many files get the printf family through this header
#include "../../Platform/LegacyCrt.hpp"
// Not inline: the mission editor and mc2fx define their own versions.
int S_strncmp(const char* left, const char* right, size_t count);
// These two ignore ASCII case; only the sign of the result means anything.
int S_stricmp(const char* left, const char* right);
int S_strnicmp(const char* left, const char* right, size_t count);
// Change the case in place and return the same pointer.
char* S_strlwr(char* text);
char* S_strupr(char* text);
// C99 snprintf: always terminated (unless the capacity is 0), returns the length the whole text would have had.
int S_snprintf(char* buffer, size_t capacity, const char* format, ...);

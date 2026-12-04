#pragma once

#ifdef _WIN32
#include <malloc.h>
#define MC2_STACK_ALLOC(bytes) _alloca(bytes)
#else
#include <alloca.h>
#define MC2_STACK_ALLOC(bytes) alloca(bytes)
#endif

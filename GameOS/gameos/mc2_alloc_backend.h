// Allocator backend behind gos_Malloc/gos_Free and the global operator new/delete (GameOS/gameos/gameos.cpp).
//   * default: mimalloc (3rdparty/mimalloc).
//   * MC2_ASAN (the existing CMake option; also any -fsanitize=address build): the CRT malloc/free, so AddressSanitizer
//     intercepts every engine allocation (red zones, use-after-free, leak reports). Routing through mimalloc would hide
//     the whole engine heap from ASan. Reliable on MSVC and clang alike, unlike mimalloc's MI_TRACK_ASAN, which only
//     poisons inside mimalloc's own arenas and needs the sanitizer interface headers per toolchain.
// Rule: never free() a block from new/gos_Malloc and never delete/gos_Free a malloc'd block (docs/cxx17-coding-rules.md).
// mc2a_check_owned() enforces it in MC2_ALLOC_STATS and non-NDEBUG builds.
#pragma once
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string_view>

// MC2_TSAN (Linux clang -fsanitize=thread build) takes the CRT route too: TSan models happens-before through the malloc/free
// it intercepts, so mimalloc's recycled blocks would show false races.
#if defined(MC2_ASAN) || defined(MC2_TSAN) || defined(__SANITIZE_ADDRESS__)
#include "Platform/Memory.hpp"
#else
#include <mimalloc.h>
#include <mimalloc-stats.h>
#endif

#if defined(MC2_ASAN) || defined(MC2_TSAN) || defined(__SANITIZE_ADDRESS__)
inline void* mc2a_malloc(size_t n) { return std::malloc(n); }
inline void* mc2a_aligned(size_t n, size_t al) { return mc2::platform::AllocateAlignedCrt(n, al); }
inline void  mc2a_free(void* p) { std::free(p); }
inline void  mc2a_aligned_free(void* p) { mc2::platform::FreeAlignedCrt(p); }
inline size_t mc2a_usable(void* p) { return mc2::platform::CrtAllocationSize(p); }
inline bool  mc2a_owns(const void*) { return true; } // ASan itself reports a bad free
inline long long mc2a_committed() { return -1; }   // the CRT does not say
#else
inline void* mc2a_malloc(size_t n) { return mi_malloc(n); }
inline void* mc2a_aligned(size_t n, size_t al) { return mi_malloc_aligned(n, al); }
inline void  mc2a_free(void* p) { mi_free(p); }
inline void  mc2a_aligned_free(void* p) { mi_free(p); }
inline size_t mc2a_usable(void* p) { return mi_usable_size(p); }
inline bool  mc2a_owns(const void* p) { return mi_is_in_heap_region(p); }
inline long long mc2a_committed() { mi_stats_t_decl(stats); return mi_stats_get(&stats) ? static_cast<long long>(stats.committed.current) : -1; }   // bytes the engine heap holds from the system
#endif

#if defined(MC2_ALLOC_STATS) || !defined(NDEBUG)
// Allocator-mismatch guard: a non-null pointer reaching gos_Free/delete must belong to the engine allocator.
inline void mc2a_check_owned(const void* p, std::string_view who)
{
    if (p && !mc2a_owns(p)) {
        std::fprintf(stderr, "allocator mismatch in %.*s: %p is not an engine-allocator block (free()'d/malloc'd memory crossed new/gos_Malloc)\n", static_cast<int>(who.size()), who.data(), p);
        std::fflush(stderr);
        std::abort();
    }
}
#else
inline void mc2a_check_owned(const void*, std::string_view) {}
#endif

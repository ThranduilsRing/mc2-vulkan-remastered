// GameOS process-level services: allocator hooks, clocks, the sim RNG, IME and registry forwarding,
// disk space, and the do-nothing stubs the shipped game still links against.
#include "mc2_czstring.h"
#include <memory>
#include "../../mclib/sim_overlap.h"
#include "gameos.hpp"
#include "toolos.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>
#include "mc2_alloc_backend.h" // mimalloc behind gos_Malloc and the global operator new/delete (CRT under MC2_ASAN)
#include "utils/timing.h"
#include "utils/timing_math.h"

#if !defined(PLATFORM_WINDOWS)
#include <sys/statvfs.h>
#endif  // !PLATFORM_WINDOWS

#include "det_rng.h"          // seedable LCG kernel
#include "diagnostic_trace.h" // optional "RNG" JSONL trace
#include "Gates/gate.h"
#include "WindowInput.hpp"
#include "mc2fmt.h"
#include "FileSystem.hpp"
#include "Platform/Clock.hpp"
#include "clock_text.h"
#include "utils/mc2log.h"
#include <tracy/Tracy.hpp>

// ---- debugger and statistics hooks: accepted and ignored ------------------------------------------------------------
void __stdcall AddDebuggerMenuItem(char const*, bool(__stdcall*)(), void(__stdcall*)(), bool(__stdcall*)(),
                                   DWORD(__stdcall*)(char const*, DWORD))
{
}

void __stdcall AddStatistic(mc2::czstring, mc2::czstring, gosType, void*, DWORD) {}

void __stdcall StatisticFormat(mc2::czstring) {}

void* DecodeJPG(mc2::czstring, BYTE*, DWORD, DWORD*, DWORD*, bool, void*)
{
    return nullptr; // JPEG decoding is not provided here
}

gosEnvironment Environment;

// ---- window mode and exit -------------------------------------------------------------------------------------------
void EnterFullScreenMode(void) { Environment.fullScreen = true; }

void EnterWindowMode(void) { Environment.fullScreen = false; }

// The exit flag and the MC2_TRACE_EXIT caller-stack shim live in Platform/WindowInput.cpp.
void __stdcall ExitGameOS() { mc2::platform::RequestExit("ExitGameOS"); }

bool gosExitGameOS() { return mc2::platform::ExitRequested(); }

float frameRate = 30.0f; // tiny geometry needs a nonzero default

// ---- clocks ---------------------------------------------------------------------------------------------------------
// Raw time stamps for measuring a span: callers subtract two readings, one value alone means nothing.
__int64 __stdcall GetCycles()
{
#if !defined(PLATFORM_WINDOWS)
    return static_cast<__int64>(mc2::platform::Counter()); // nanoseconds
#else
    return static_cast<__int64>(rdtsc()); // processor cycles
#endif  // !PLATFORM_WINDOWS
}

double g_prev_elapsed_time_value = -1.0;

// Seconds, not counted from zero.
double __stdcall gos_GetElapsedTime(int /*RealTime*/)
{
#if !defined(PLATFORM_WINDOWS)
    // The fraction is dropped, so off Windows this value steps once per second.
    const std::uint64_t wholeSeconds = mc2::platform::Counter() / mc2::platform::CounterFrequency();
    const double elapsed = timing_math::advance_elapsed_clamp(g_prev_elapsed_time_value, static_cast<double>(wholeSeconds), Environment.MaxTimeDelta);
    g_prev_elapsed_time_value = elapsed;
    return elapsed;
#else
    // Whole milliseconds; right only after timing::init().
    return static_cast<double>(timing::ticks2ms(timing::gettickcount())) / 1000.0;
#endif  // !PLATFORM_WINDOWS
}

// ---- allocator ------------------------------------------------------------------------------------------------------
#ifdef MC2_ALLOC_STATS
#include "alloc_stats_proof.inc"
#endif

// mimalloc (static, 3rdparty/mimalloc) backs gos_Malloc/gos_Free and every global operator new/delete below, aligned
// and sized forms included. CRT malloc/free stay CRT: never free() a block from new/gos_Malloc, never
// delete/gos_Free a malloc'd block; the guards in gos_Free and the aligned deletes abort on a mismatch.
// The definitions below must agree with the operator delete that gameos.hpp redeclares: noexcept everywhere but on Windows.
#if !defined(PLATFORM_WINDOWS)
#define MC2_DELETE_NOEXCEPT noexcept
#else
#define MC2_DELETE_NOEXCEPT
#endif  // !PLATFORM_WINDOWS

#ifndef MC2_TSAN // the ThreadSanitizer C++ runtime supplies operator new/delete; a second definition fails the link
namespace {
// A replaced operator new must never hand back null, so the throwing forms funnel through here.
void* must_have(void* block)
{
    if (block == nullptr) {
        throw std::bad_alloc{};
    }
    return block;
}
void* plain_block(size_t bytes) { return gos_Malloc(bytes ? bytes : 1); }
void* aligned_block(size_t bytes, std::align_val_t alignment)
{
    return mc2a_aligned(bytes ? bytes : 1, static_cast<size_t>(alignment));
}
void release_aligned(void* block)
{
    mc2a_check_owned(block, "delete");
    mc2a_aligned_free(block);
}
} // namespace

void* operator new(size_t bytes) { return must_have(plain_block(bytes)); }
void* operator new[](size_t bytes) { return must_have(plain_block(bytes)); }
void* operator new(size_t bytes, const std::nothrow_t&) noexcept { return plain_block(bytes); }
void* operator new[](size_t bytes, const std::nothrow_t&) noexcept { return plain_block(bytes); }
void operator delete(void* block) MC2_DELETE_NOEXCEPT { gos_Free(block); }
void operator delete[](void* block) MC2_DELETE_NOEXCEPT { gos_Free(block); }
void operator delete(void* block, const std::nothrow_t&) noexcept { gos_Free(block); }
void operator delete[](void* block, const std::nothrow_t&) noexcept { gos_Free(block); }
void operator delete(void* block, size_t) MC2_DELETE_NOEXCEPT { gos_Free(block); }
void operator delete[](void* block, size_t) MC2_DELETE_NOEXCEPT { gos_Free(block); }

void* operator new(size_t bytes, std::align_val_t al) { return must_have(aligned_block(bytes, al)); }
void* operator new[](size_t bytes, std::align_val_t al) { return must_have(aligned_block(bytes, al)); }
void* operator new(size_t bytes, std::align_val_t al, const std::nothrow_t&) noexcept { return aligned_block(bytes, al); }
void* operator new[](size_t bytes, std::align_val_t al, const std::nothrow_t&) noexcept { return aligned_block(bytes, al); }
void operator delete(void* block, std::align_val_t) MC2_DELETE_NOEXCEPT { release_aligned(block); }
void operator delete[](void* block, std::align_val_t) MC2_DELETE_NOEXCEPT { release_aligned(block); }
void operator delete(void* block, size_t, std::align_val_t) MC2_DELETE_NOEXCEPT { release_aligned(block); }
void operator delete[](void* block, size_t, std::align_val_t) MC2_DELETE_NOEXCEPT { release_aligned(block); }
void operator delete(void* block, std::align_val_t, const std::nothrow_t&) noexcept { release_aligned(block); }
void operator delete[](void* block, std::align_val_t, const std::nothrow_t&) noexcept { release_aligned(block); }
#endif // MC2_TSAN

void* __stdcall gos_Malloc(size_t bytes)
{
    void* block = mc2a_malloc(bytes);
#ifdef MC2_ALLOC_STATS
    if (block && !tl_inTracker) {
        g_allocStatsLive.fetch_add(1, std::memory_order_relaxed);
        g_allocStatsBytes.fetch_add(static_cast<long long>(mc2a_usable(block)), std::memory_order_relaxed);
        trackAlloc(block, bytes);
    }
#endif
    return block;
}

void __stdcall gos_Free(void* block)
{
#ifdef MC2_ALLOC_STATS
    if (block && !tl_inTracker) {
        g_allocStatsLive.fetch_sub(1, std::memory_order_relaxed);
        g_allocStatsBytes.fetch_sub(static_cast<long long>(mc2a_usable(block)), std::memory_order_relaxed);
        trackFree(block);
    }
#endif
    mc2a_check_owned(block, "gos_Free");
    mc2a_free(block);
}

// ---- simulation random numbers --------------------------------------------------------------------------------------
// With MC2_DETERMINISTIC_RNG on (the default) gos_rand draws from a process-wide LCG that save/load can capture and
// restore; with the gate off every call falls through to the CRT generator.
static uint32_t s_lcg_state = 0u;

uint32_t mc2GetSimRngState() { return s_lcg_state; }

void mc2RestoreSimRngState(uint32_t state) { s_lcg_state = state; }

// Read once. A function-local static is initialised under the language's lock, so a worker thread calling gos_rand
// can never observe the flag before its value.
static bool deterministic_rng_on()
{
    static const bool on = mc2::gate::get<"MC2_DETERMINISTIC_RNG">();
    return on;
}

void __stdcall gos_srand(unsigned int seed) {
    if (!deterministic_rng_on()) {
        srand(seed);
        return;
    }
    s_lcg_state = seed;
}

int __stdcall gos_rand() {
    mc2::overlap::assertSimQuiescent("rng::sim");
    if (!deterministic_rng_on())
        return rand() & 0x7FFF; // RAND_MAX is 32767 here, so this equals the old modulo

    const int drawn = static_cast<int>(mc2_det_rng::next15(s_lcg_state));
#ifdef MC2_RNG_TRACE // compile-time define AND the runtime "RNG" tag; default builds pay nothing
    if (mc2_diag::tagEnabled("RNG")) {
        char line[48];
        mc2::fmt::to_buf(line, "{{\"v\":{:d}}}", mc2::fmt::as_i32(drawn));
        mc2_diag::writeEvent("RNG", 1, 0, line);
    }
#endif
    return drawn;
}

// ---- input method editor: forwarded to the platform layer -----------------------------------------------------------
void __stdcall gos_EnableIME(bool on) { mc2::platform::EnableIME(on); }
void _stdcall gos_ToggleIME(bool active) { mc2::platform::ToggleIME(active); }
void _stdcall gos_GetIMEAppearance(gosIME_Appearance* out) { mc2::platform::GetIMEAppearance(out); }
void _stdcall gos_SetIMEAppearance(const gosIME_Appearance* in) { mc2::platform::SetIMEAppearance(in); }
void _stdcall gos_PositionIME(DWORD x, DWORD y) { mc2::platform::PositionIME(x, y); }
void _stdcall gos_SetIMELevel(DWORD level) { mc2::platform::SetIMELevel(level); }
void _stdcall gos_FinalizeStringIME() { mc2::platform::FinalizeStringIME(); }

// ---- joysticks: no device support ----------------------------------------------------------------------------------
float __stdcall gosJoystick_GetAxis(DWORD, GOSJoystickAxis) { gosASSERT(0 && "Not implemented"); return 0.0f; }

DWORD __stdcall gosJoystick_CountJoysticks(bool) { return 0; }

void __stdcall gosJoystick_SetPolling(DWORD, bool, float /*howOften*/)
{
    // No joystick device is supported, so there is nothing to poll.
}

void __stdcall gosJoystick_GetInfo(DWORD, gosJoystick_Info* info) {
    gosASSERT(info);
    std::memset(info, 0, sizeof *info);
}

// ---- formatted date and time ----------------------------------------------------------------------------------------
// The returned string is allocated with new[]; the caller frees it with delete[].
char* __stdcall gos_GetFormattedDate(bool Verbose, WORD Year, WORD Month, WORD Day) {
    if (!Verbose) {
        char* text = new char[16];
        mc2::clock_text::short_date(text, 16, Day, Month, Year);
        return text;
    }

    // Long form: today's UTC broken-down time with the date fields replaced, rendered by ctime.
    const time_t now = time(nullptr);
    tm parts = *gmtime(&now);
    parts.tm_year = static_cast<int>(mc2::clock_text::fit(Year, 9999));
    parts.tm_mon = static_cast<int>(mc2::clock_text::fit(Month, 99));
    parts.tm_mday = static_cast<int>(mc2::clock_text::fit(Day, 99));
    const time_t stamp = mktime(&parts);
    const char* rendered = stamp == static_cast<time_t>(-1) ? nullptr : ctime(&stamp);
    if (!rendered)
        rendered = "";
    char* text = new char[strlen(rendered) + 1];
    std::memcpy(text, rendered, strlen(rendered) + 1);
    return text;
}

char* __stdcall gos_GetFormattedTime(WORD Hour, WORD Minute, WORD Second) {
    char* text = new char[16];
    mc2::clock_text::clock_time(text, 16, Hour, Minute, Second);
    return text;
}

// ---- application, disk, settings, registry --------------------------------------------------------------------------
void __stdcall gos_TerminateApplication() { mc2::platform::TerminateApplication(); }

__int64 __stdcall gos_GetDriveFreeSpace(char* Path) {
#if !defined(PLATFORM_WINDOWS)
    struct statvfs volume;
    if (statvfs(Path, &volume) != 0) {
        const int error = errno; // read before the log call can change it
        MC2_LOG(Core, Debug, "statvfs: {}", mc2::fmt::safe(strerror(error)));
        return 0; // callers treat 0 as a full disk
    }
    return static_cast<__int64>(volume.f_bsize) * static_cast<__int64>(volume.f_bfree);
#else
    // DISK-GUARD-1: query the volume the caller named. If that fails (a file path, a UNC root we cannot query) fall
    // back to the current drive and say so on stderr: SPEW compiles away in shipping builds, and the figure then
    // describes a different volume. When both queries fail return 0 so callers take the out-of-space branch.
    ULARGE_INTEGER room;
    room.QuadPart = 0;
    if (GetDiskFreeSpaceEx(Path, &room, nullptr, nullptr))
        return static_cast<__int64>(room.QuadPart);

    mc2::fmt::print_err("[DISK_GUARD] gos_GetDriveFreeSpace: GetDiskFreeSpaceEx failed for '{}' (err {:d}); falling back to CURRENT DRIVE -- the figure below may describe a different volume\n",
                        mc2::fmt::safe(Path ? Path : "(null)"), mc2::fmt::as_u32(static_cast<unsigned long>(GetLastError())));
    fflush(stderr);
    room.QuadPart = 0;
    if (GetDiskFreeSpaceEx(nullptr, &room, nullptr, nullptr))
        return static_cast<__int64>(room.QuadPart);

    mc2::fmt::print_err("[DISK_GUARD] gos_GetDriveFreeSpace: current-drive fallback also failed (err {:d}); returning 0 so callers take the out-of-space branch\n",
                        mc2::fmt::as_u32(static_cast<unsigned long>(GetLastError())));
    fflush(stderr);
    return 0;
#endif  // !PLATFORM_WINDOWS
}

DWORD __stdcall gos_EnableSetting(gosSetting, DWORD) { return 0; } // settings are not implemented

void __stdcall gos_LoadDataFromRegistry(mc2::czstring keyName, void* data, DWORD* size, bool HKLM) {
    std::uint32_t got = 0;
    mc2::platform::LoadDataFromRegistry(keyName, data, &got, HKLM);
    *size = got;
}

void __stdcall gos_SaveDataToRegistry(mc2::czstring keyName, void* data, DWORD size) {
    mc2::platform::SaveDataToRegistry(keyName, data, size);
}

bool __stdcall gos_GetUserDataDirectory(std::span<char> dest) { return mc2::platform::GetUserDataDirectory(dest); }

// ---- globals --------------------------------------------------------------------------------------------------------
volatile bool mc2IsInDisplayBackBuffer = false;
volatile bool mc2IsInMouseTimer = false;

float ProcessorSpeed = 10595.42f;
float OneOverProcessorSpeed = 1.0f / ProcessorSpeed;

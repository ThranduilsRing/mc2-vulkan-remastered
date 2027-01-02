#include "../Process.hpp"
#include "../Thread.hpp"
#include "steady_ticks.h"
#include <algorithm>
#include "mc2_czstring.h"
#include "mc2_stop_count.h"
#include "vk_render_infra.h"
// gos_crashbundle.cpp
// See gos_crashbundle.h. Implementation notes:
//   * Ring buffer uses a pre-allocated static 64 KiB byte region with a
//     monotonic write cursor. The crash-path flush reads a snapshot of the
//     cursor and writes the wrap-safe linear view via WriteFile directly.
//   * Inside the SEH filter we avoid malloc/new/fprintf. All scratch is on
//     the stack or in pre-allocated static buffers. File writes use WriteFile.
//   * MiniDumpWriteDump is safe per DbgHelp docs even in a corrupted heap.
//   * Dialog uses DialogBoxIndirectParamW with an in-memory template built on
//     the stack — no resource file required.

#include "Platform/Crash.hpp"
#include "Platform/DataPath.hpp"
#include "Platform/FileSystem.hpp"
#include "gos_crashpad.h"
#include "render_backend_select.h"
#include "mclib/sim_overlap.h"
#include <atomic>
#include <cstdint>
#include "crash_content.h"
#ifdef _WIN32
#include "Platform/win32/CrashContentWriter.hpp"
#include "crash_session_sentinel.h"
#endif
#include "Gates/gate.h"
#include "build_identity.h"  // Stable build identity declarations
#include "mc2fmt.h"
#include <filesystem>
#include <vector>
#include <mutex>
#include <string>
#include <string_view>

// Shared mission identity is also used when the native crash writer is absent.
char missionName[1024];


#include <windows.h>
#include <dbghelp.h>
#include <shellapi.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")

// CURSOR-GRAB-FIX-1. Canonical declaration lives in GameOS/gameos/gos_render.h
// (defined in gameos_input.cpp). Forward-declared rather than included so the
// crash-handler TU does not pull in SDL. A rename on the far side is a LINK
// error here, not a silent miss.
// META4-CLOSE-1: the NARROW predicate (MC2_WINDOW_OFFSCREEN / MC2_SMOKE_MODE).
// gos_UnattendedRunRequested() is also true for a bare MC2_NO_CURSOR_GRAB=1,
// which is a documented interactive option, and must not gate user-visible UI.
bool gos_NoUserPresentRequested();

// Ring buffer: gos_crashbundle_ring.cpp.
void crashbundle_ring_write(void* fileHandle);
namespace graphics {
void write_main_phase_history(void* fileHandle);
const char* current_main_phase();
const char* current_loading_phase();
std::uint64_t current_main_phase_ms();
std::uint64_t current_loading_phase_ms();
}

// NS3 boundary: missionName canonical def moved here so gameos_editor (which
// lacks code/mechcmd2.cpp) can link cleanly. All consumers extern-declare it.
// C++ linkage (no extern "C") — matches the old mechcmd2.cpp definition.
extern std::atomic<uint32_t> g_mc2FrameCounter; // mclib/tgl.cpp

// Captured env flags (set once in crashbundle_init)
static struct {
    int destroy_trace;
    int heartbeat;
    int abl_trace;
    int abl_reg_trace;
    int ff_trace;
    int crash_fast_exit; // headless: skip the modal crash dialog + terminate now
    // CURSOR-GRAB-FIX-1: this run has no user watching it (MC2_NO_CURSOR_GRAB /
    // MC2_SMOKE_MODE / MC2_WINDOW_OFFSCREEN). Resolved ONCE at init, in normal
    // program state, so the crash path only reads an int -- this file's own rule
    // is to avoid malloc/new/fprintf inside the SEH filter, and getenv() with a
    // function-local static guard is not something to do in a corrupted process.
    int unattended;
    int initialized;
    char exe_dir[MAX_PATH];
    char exe_path[MAX_PATH];
} g_cfg = {0};

// Folder path for the current crash bundle. Populated inside the filter.
// Wide version for ShellExecuteW. ANSI used for WriteFile paths.
static char  g_crash_folderA[MAX_PATH];
static WCHAR g_crash_folderW[MAX_PATH];
static mc2::crash::ContentWriter g_content;
void crashbundle_content_fd(int fd, std::string_view name, std::string_view owner) { try { g_content.fd(fd, name, owner); } catch (...) {} }
void crashbundle_content_image(std::string_view name, const void* bytes, size_t size) { try { g_content.image(name, bytes, size); } catch (...) {} }
void crashbundle_mod(std::string_view id, int priority) { try { g_content.mod(id, priority); } catch (...) {} }
void crashbundle_save_point(std::string_view op, std::string_view path) { try { g_content.savePoint(op, path); } catch (...) {} }
extern "C" void mc2_log_set_crash_sink(void (*sink)(const char*));
// Full path to crash.txt (for clipboard copy from dialog)
static char  g_crash_txtA[MAX_PATH];

// ---------------------------------------------------------------------------
// Helpers (safe during normal runtime)
// ---------------------------------------------------------------------------
// crashbundle_append and the ring buffer live in gos_crashbundle_ring.cpp (the mc2_core_diag library, which mc2_sim links).

// Where dbghelp finds the pdb: beside the exe. The exe names it without a folder (/PDBALTPATH, CMakeLists.txt), and with no path given dbghelp
// looks only in the current folder.
static const char* symbol_folder() { return g_cfg.exe_dir[0] ? g_cfg.exe_dir : nullptr; }

// ---------------------------------------------------------------------------
// Crash-path helpers — must avoid malloc/new/CRT-heavy paths
// ---------------------------------------------------------------------------

// Append a formatted chunk to a stack buffer at *pos. Uses wvsprintfA
// (user32) which does not allocate.
static void sbuff(char* dst, size_t cap, size_t* pos, const char* fmt, ...)
{
    if (*pos >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    // wvsprintfA has a 1024-byte output cap and does not support %f/%lld,
    // but it doesn't allocate. For our fields, we either pre-format or
    // use _snprintf_s which is CRT but does not heap-alloc for small %d/%s.
    int n = _vsnprintf_s(dst + *pos, cap - *pos, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n > 0) *pos += static_cast<size_t>(n);
}

static BOOL write_file_all(mc2::czstring path, const void* data, DWORD len)
{
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD wrote = 0;
    BOOL ok = WriteFile(h, data, len, &wrote, nullptr) && wrote == len;
    CloseHandle(h);
    return ok;
}

// Returns the folder path used; fills g_crash_folderA/W and g_crash_txtA
static void build_crash_folder(void)
{
    SYSTEMTIME st;
    GetLocalTime(&st);

    // <exe_dir>/crashes
    char crashes_root[MAX_PATH];
    mc2::fmt::to_buf_n(crashes_root, _countof(crashes_root), "{}\\crashes", mc2::fmt::safe(g_cfg.exe_dir));
    CreateDirectoryA(crashes_root, nullptr); // OK if exists

    mc2::fmt::to_buf_n(g_crash_folderA, _countof(g_crash_folderA),
                       "{}\\crash_{:04}-{:02}-{:02}_{:02}{:02}{:02}_{:03}_{}_{}",
                       crashes_root,
                       st.wYear, st.wMonth, st.wDay,
                       st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, GetCurrentProcessId(), mc2::time::ticks64());
    CreateDirectoryA(g_crash_folderA, nullptr);

    MultiByteToWideChar(CP_ACP, 0, g_crash_folderA, -1,
                        g_crash_folderW, MAX_PATH);

    mc2::fmt::to_buf_n(g_crash_txtA, _countof(g_crash_txtA), "{}\\crash.txt", mc2::fmt::safe(g_crash_folderA));
}

// Exactly one dump writer per crash. When the crashpad handler child started, crashpad's unhandled-exception
// filter (installed first, captured by crashbundle_init as the "previous" filter) writes the dump out of process
// into <exe_dir>/crashes/crashpad/pending and this file only records its path. Our in-process MiniDumpWriteDump
// stays as the fallback when the handler is absent or did not start, and for live dumps (no exception).
static LPTOP_LEVEL_EXCEPTION_FILTER g_crashpad_filter = nullptr;
static char g_minidump_path[MAX_PATH];

// crash.txt is the file we ask players for: the dump path is written from the game folder on, so it holds no C:\Users\<name>.
static void append_minidump_note(void)
{
    char line[MAX_PATH + 32];
    const char* shown = g_minidump_path;
    const size_t root = strlen(g_cfg.exe_dir);
    if (root && _strnicmp(shown, g_cfg.exe_dir, root) == 0 && shown[root] == '\\') shown += root + 1;
    const int n = mc2::fmt::to_buf(line, "\nMinidump: {}\n", mc2::fmt::safe(shown));
    if (n <= 0 || n >= static_cast<int>(sizeof line)) return;
    HANDLE h = CreateFileA(g_crash_txtA, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(h, line, static_cast<DWORD>(n), &wrote, nullptr);
    CloseHandle(h);
}

// Writes the minidump
static void write_minidump(EXCEPTION_POINTERS* ep, bool handToCrashpad = false)
{
    g_minidump_path[0] = 0;
    // Crashpad's filter terminates the process: it runs last, after the local report and the dialog, and never for a synthetic fatal.
    if (ep && handToCrashpad && g_crashpad_filter && crashpad_active()) {
        __try { g_crashpad_filter(ep); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (crashpad_newest_dump(g_minidump_path, sizeof g_minidump_path)) {
            append_minidump_note();
            return;
        }
        // The handler did not produce a dump: fall through to the in-process writer.
    }
    char path[MAX_PATH];
    mc2::fmt::to_buf_n(path, _countof(path), "{}\\minidump.dmp", mc2::fmt::safe(g_crash_folderA));
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    mc2::fmt::to_buf_n(g_minidump_path, _countof(g_minidump_path), "{}", mc2::fmt::safe(path));
    MINIDUMP_EXCEPTION_INFORMATION mei;
    mei.ThreadId = GetCurrentThreadId();
    mei.ExceptionPointers = ep;
    mei.ClientPointers = FALSE;
    MINIDUMP_TYPE t = (MINIDUMP_TYPE)(
        MiniDumpNormal | MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(),
                      h, t, ep ? &mei : nullptr, nullptr, nullptr);
    CloseHandle(h);
    append_minidump_note();
}

// Writes the ring buffer snapshot to last_trace.txt
static void write_ring_snapshot(void)
{
    char path[MAX_PATH];
    mc2::fmt::to_buf_n(path, _countof(path), "{}\\last_trace.txt", mc2::fmt::safe(g_crash_folderA));
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    crashbundle_ring_write(h);
    CloseHandle(h);
}

// Safely read missionName without faulting if bad pointer
static void safe_copy_mission_name(char* dst, size_t cap)
{
    __try {
        const char* src = missionName;
        size_t i = 0;
        while (i < cap - 1 && src[i] != '\0' && i < 1024) {
            char c = src[i];
            // strip non-printable to keep JSON valid
            if (c == '"' || c == '\\') { dst[i] = '?'; }
            else if (static_cast<unsigned char>(c) < 32) { dst[i] = ' '; }
            else { dst[i] = c; }
            ++i;
        }
        dst[i] = '\0';
        if (i == 0) { strcpy_s(dst, cap, "unavailable"); }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(dst, cap, "unavailable");
    }
}

static void write_profile_json(void)
{
    char path[MAX_PATH];
    mc2::fmt::to_buf_n(path, _countof(path), "{}\\profile.json", mc2::fmt::safe(g_crash_folderA));

    const char* build = MC2_BUILD_GIT_SHA;

    char mn[256];
    safe_copy_mission_name(mn, sizeof(mn));

    uint32_t frame = 0;
    __try { frame = g_mc2FrameCounter.load(std::memory_order_relaxed); }
    __except(EXCEPTION_EXECUTE_HANDLER) { frame = 0; }

    char buf[2048];
    size_t pos = 0;
    sbuff(buf, sizeof(buf), &pos, "{\n");
    sbuff(buf, sizeof(buf), &pos, "  \"build_hash\": \"%s\",\n", build);
    sbuff(buf, sizeof(buf), &pos, "  \"frame\": %u,\n", frame);
    sbuff(buf, sizeof(buf), &pos, "  \"mission_name\": \"%s\",\n", mn);
    sbuff(buf, sizeof(buf), &pos, "  \"env\": {\n");
    sbuff(buf, sizeof(buf), &pos, "    \"MC2_DESTROY_TRACE\": %s,\n",        g_cfg.destroy_trace  ? "true":"false");
    sbuff(buf, sizeof(buf), &pos, "    \"MC2_HEARTBEAT\": %s,\n",            g_cfg.heartbeat      ? "true":"false");
    sbuff(buf, sizeof(buf), &pos, "    \"MC2_ABL_TRACE\": %s,\n",            g_cfg.abl_trace      ? "true":"false");
    sbuff(buf, sizeof(buf), &pos, "    \"MC2_ABL_REG_TRACE\": %s,\n",        g_cfg.abl_reg_trace  ? "true":"false");
    sbuff(buf, sizeof(buf), &pos, "    \"MC2_FF_TRACE\": %s\n",              g_cfg.ff_trace       ? "true":"false");
    sbuff(buf, sizeof(buf), &pos, "  },\n");
    sbuff(buf, sizeof(buf), &pos, "  \"graphics\": \"unavailable\",\n");
    sbuff(buf, sizeof(buf), &pos, "  \"fps_recent\": \"unavailable\"\n");
    sbuff(buf, sizeof(buf), &pos, "}\n");

    write_file_all(path, buf, static_cast<DWORD>(pos));
}

// ---------------------------------------------------------------------------
// Last Vulkan state: flushed to debug_state/session_<pid>.vk on each change, so a session that dies with no handler still leaves the last
// present result / allocation failure / device-lost flag for the next launch's report. The filter reads the static snapshot, no locks or allocation.
// ---------------------------------------------------------------------------
static char g_vkStateText[768];
static std::mutex g_vkStateMutex;
static std::atomic<bool> g_vkStateClosed{false};
static wchar_t g_sentinelPathW[1024];   // built at session open: the crash filter deletes by these without allocating
static wchar_t g_vkPathW[1024];
static bool g_sentinelOpen = false;   // the frame-loop session is open (see the session sentinel below)

static std::filesystem::path vk_state_path()
{
    return std::filesystem::path(g_cfg.exe_dir) / "debug_state" / ("session_" + std::to_string(GetCurrentProcessId()) + ".vk");
}

static mc2::crash::VkLastState g_vkState;
// The open battle recording. Published whole by crashbundle_note_vk (normal code, root resolved there); the filter only reads it.
static mc2::crash::BattleNote g_battle;     // guarded by g_vkStateMutex
static char g_battleName[72];               // "replays/battle-<k>.mc2replay" or empty
static char g_battleRootA[MAX_PATH];        // the user folder the name lives under
constexpr uint64_t kBattleCopyLimit = 8u << 20;   // the recorder's own file cap (maxV4Bytes, code/command_replay.cpp): a longer file cannot exist
static mc2::crash::SystemNotes g_system;    // guarded by g_vkStateMutex
static char g_systemText[1024];             // what the crash filter prints: no lock and no allocation there

// Caller holds g_vkStateMutex. Notes made before the session opens reach the file when it does.
// The file holds the system notes too, so the next start describes the session that died.
static void flush_vk_state()
{
    if (!g_cfg.initialized || g_vkStateClosed || !g_sentinelOpen) return;
    try {
        const std::string text = mc2::crash::formatVkState(g_vkState) + mc2::crash::formatSystemNotes(g_system) +
                                 mc2::crash::formatBattleNote(g_battle);
        if (FILE* f = _wfopen(vk_state_path().c_str(), L"wb")) { fwrite(text.data(), 1, text.size(), f); fclose(f); }
    } catch (...) {}
}

void crashbundle_note_vk(std::string_view key, std::string_view value)
{
    std::lock_guard<std::mutex> lock(g_vkStateMutex);
    try {
        if (key == "battle_file") {
            // Both an empty value and one that is not the generated name clear the note: nothing outside replays/ is ever copied.
            mc2::crash::BattleNote next;
            char root[MAX_PATH] = {};
            if (mc2::crash::battleNoteValid(value) && mc2::platform::GetUserDataDirectory(root)) {
                next.name = std::string(value);
                next.profile = mc2::crash::profileTag(root);
            }
            if (next.name == g_battle.name && next.profile == g_battle.profile) return;
            g_battle = next;
            g_battleName[0] = '\0';   // the filter sees either nothing or a whole note
            if (!next.name.empty()) {
                memcpy(g_battleRootA, root, sizeof root);
                memcpy(g_battleName, next.name.c_str(), next.name.size() + 1);
            }
            flush_vk_state();
            return;
        }
        if (!mc2::crash::setVkState(g_vkState, key, value.substr(0, 200))) return;
        const std::string text = mc2::crash::formatVkState(g_vkState);
        const size_t n = (std::min)(text.size(), sizeof g_vkStateText - 1);
        memcpy(g_vkStateText, text.data(), n);
        g_vkStateText[n] = '\0';
        flush_vk_state();
    } catch (...) {}
}

void crashbundle_note_system(std::string_view key, std::string_view value)
{
    std::lock_guard<std::mutex> lock(g_vkStateMutex);
    try {
        if (!mc2::crash::setSystemNote(g_system, key, value.substr(0, 300))) return;
        const std::string text = mc2::crash::formatSystemNotes(g_system);
        const size_t n = (std::min)(text.size(), sizeof g_systemText - 1);
        memcpy(g_systemText, text.data(), n);
        g_systemText[n] = '\0';
        flush_vk_state();
    } catch (...) {}
}

// GetVersionEx answers for the manifest, not for the PC.
static void note_windows_version()
{
    using Fn = LONG (WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto get = ntdll ? reinterpret_cast<Fn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof v;
    if (!get || get(&v) != 0) return;
    char text[64];
    const int n = snprintf(text, sizeof text, "%lu.%lu.%lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    if (n > 0) crashbundle_note_system("windows", text);
}

// Wine/Proton exports its version from ntdll; real Windows has no such export, so it leaves no note.
static void note_wine_version()
{
    if (const char* version = mc2::platform::WineVersion()) crashbundle_note_system("wine", version);
}

// ---------------------------------------------------------------------------
// Stack walk into a stack buffer (produces the crash.txt body)
// ---------------------------------------------------------------------------
static char g_fatalReason[512];   // set by crashbundle_fatal before the synthetic exception runs the pipeline

// "Stops before this: <n>" and the kept lines, or nothing when no STOP fired. Stack buffer only: it runs inside the crash filter.
static void format_stops(char* out, size_t cap)
{
    out[0] = 0;
    const unsigned n = mc2::stops::count();
    if (n == 0) return;
    char kept[mc2::stops::kKept * (mc2::stops::kLineMax + 1) + 1];
    const size_t bytes = mc2::stops::last(kept);
    size_t pos = 0;
    sbuff(out, cap, &pos, "Stops before this: %u\n%.*s", n, static_cast<int>(bytes), kept);
}

static size_t format_crash_txt(EXCEPTION_POINTERS* ep, char* out, size_t cap)
{
    size_t pos = 0;
    SYSTEMTIME st; GetLocalTime(&st);
    sbuff(out, cap, &pos, "MC2 Remastered Crash Report\n");
    sbuff(out, cap, &pos, "Time: %04u-%02u-%02u %02u:%02u:%02u\n",
          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    sbuff(out, cap, &pos, "Build: %s\n", MC2_BUILD_GIT_SHA);
    sbuff(out, cap, &pos, "Fingerprint: %s\n", MC2_BUILD_FP_LITERAL);   // also keeps the MC2FP1 literal in the exe
    sbuff(out, cap, &pos, "Code: 0x%08lX  Flags: 0x%08lX  Addr: %p\n",
          ep->ExceptionRecord->ExceptionCode,
          ep->ExceptionRecord->ExceptionFlags,
          ep->ExceptionRecord->ExceptionAddress);
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
        ep->ExceptionRecord->NumberParameters >= 2) {
        const char* kind =
            ep->ExceptionRecord->ExceptionInformation[0] == 0 ? "READ" :
            ep->ExceptionRecord->ExceptionInformation[0] == 1 ? "WRITE" : "EXEC";
        sbuff(out, cap, &pos, "%s violation at 0x%p\n", kind,
              reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[1]));
    }

    uint32_t frame = 0;
    __try { frame = g_mc2FrameCounter.load(std::memory_order_relaxed); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    sbuff(out, cap, &pos, "Frame: %u\n", frame);

    char mn[256];
    safe_copy_mission_name(mn, sizeof(mn));
    sbuff(out, cap, &pos, "Mission: %s\n", mn);
    if (g_systemText[0]) sbuff(out, cap, &pos, "System:\n%s", g_systemText);
    if (g_vkStateText[0]) sbuff(out, cap, &pos, "Last Vulkan state:\n%s", g_vkStateText);
    if (g_fatalReason[0]) sbuff(out, cap, &pos, "Reason: %s\n", g_fatalReason);
    char stopsText[mc2::stops::kKept * (mc2::stops::kLineMax + 1) + 64];
    format_stops(stopsText, sizeof stopsText);
    if (stopsText[0]) sbuff(out, cap, &pos, "%s", stopsText);
    sbuff(out, cap, &pos, "\nStack:\n");

    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
    // SymInitialize may have already been called; that's fine — it's
    // idempotent with Invade=TRUE returning FALSE on second call.
    SymInitialize(proc, symbol_folder(), TRUE);

    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 frame_rec; ZeroMemory(&frame_rec, sizeof(frame_rec));
#if defined(_M_X64) || defined(_M_AMD64)
    frame_rec.AddrPC.Offset = ctx.Rip;
    frame_rec.AddrFrame.Offset = ctx.Rbp;
    frame_rec.AddrStack.Offset = ctx.Rsp;
    DWORD machine = IMAGE_FILE_MACHINE_AMD64;
#else
    frame_rec.AddrPC.Offset = ctx.Eip;
    frame_rec.AddrFrame.Offset = ctx.Ebp;
    frame_rec.AddrStack.Offset = ctx.Esp;
    DWORD machine = IMAGE_FILE_MACHINE_I386;
#endif
    frame_rec.AddrPC.Mode = AddrModeFlat;
    frame_rec.AddrFrame.Mode = AddrModeFlat;
    frame_rec.AddrStack.Mode = AddrModeFlat;

#if defined(_M_X64) || defined(_M_AMD64)
    // EXEC violation at 0x0 = a CALL through a null function pointer (null vtable
    // / freed object / uninitialised callback). RIP is 0, so StackWalk64 cannot
    // seed the first frame and the stack comes out EMPTY. The return address the
    // bad CALL pushed is at [RSP] -> use it to recover the caller chain so the
    // crash is actually attributable. (Common with the soak's mission teardown.)
    if (frame_rec.AddrPC.Offset == 0 && frame_rec.AddrStack.Offset != 0 &&
        !IsBadReadPtr(reinterpret_cast<void*>(static_cast<uintptr_t>(frame_rec.AddrStack.Offset)), sizeof(DWORD64)))
    {
        sbuff(out, cap, &pos, "  #-- 0x0000000000000000  <null call (jmp/call to 0)>\n");
        DWORD64 retAddr = *reinterpret_cast<DWORD64*>(static_cast<uintptr_t>(frame_rec.AddrStack.Offset));
        ctx.Rip = retAddr;
        ctx.Rsp += sizeof(DWORD64);
        frame_rec.AddrPC.Offset = ctx.Rip;
        frame_rec.AddrStack.Offset = ctx.Rsp;
    }
#endif

    for (int i = 0; i < 48; ++i) {
        if (!StackWalk64(machine, proc, GetCurrentThread(), &frame_rec, &ctx,
                          nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr))
            break;
        if (frame_rec.AddrPC.Offset == 0) break;

        char symBuf[sizeof(SYMBOL_INFO) + 512];
        SYMBOL_INFO* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 512;
        DWORD64 disp64 = 0;
        IMAGEHLP_LINE64 line; ZeroMemory(&line, sizeof(line));
        line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD dispL = 0;

        const char* symName = "?";
        const char* fileName = "?";
        DWORD lineNum = 0;
        if (SymFromAddr(proc, frame_rec.AddrPC.Offset, &disp64, sym))
            symName = sym->Name;
        if (SymGetLineFromAddr64(proc, frame_rec.AddrPC.Offset, &dispL, &line)) {
            fileName = line.FileName;
            lineNum = line.LineNumber;
        }
        sbuff(out, cap, &pos, "  #%02d 0x%016llX  %s  (%s:%u)\n",
              i, static_cast<unsigned long long>(frame_rec.AddrPC.Offset),
              symName, fileName, lineNum);
    }
    // Intentionally do NOT SymCleanup; other code or the OS may still use it.
    return pos;
}

// ---------------------------------------------------------------------------
// Dialog (modal, in-memory template)
// ---------------------------------------------------------------------------

inline constexpr int IDC_COPY_BTN   = 1001;
inline constexpr int IDC_OPEN_BTN   = 1002;
inline constexpr int IDC_CLOSE_BTN  = IDCANCEL; // let ESC dismiss
inline constexpr int IDC_BODY_TEXT  = 1004;
inline constexpr int IDC_REPORT_BTN = 1005;
// Opened with OpenFolder (ShellExecuteW "open" takes an address too); OpenUrl is SDL_OpenURL and allocates, which the crash path must not.
static constexpr wchar_t kReportPage[] = L"https://github.com/ThranduilsRing/mc2-vulkan-remastered/issues/new/choose";

// The crash.txt path for clipboard-copy from the dialog callback
static const char* dialog_crash_txt_path = nullptr;
static const WCHAR* dialog_folder_path   = nullptr;

static void copy_file_to_clipboard(mc2::czstring path)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD sz = GetFileSize(h, nullptr);
    if (sz == INVALID_FILE_SIZE || sz == 0) { CloseHandle(h); return; }
    sz = std::min<DWORD>(sz, 1024 * 1024); // sanity cap

    // allocate via GlobalAlloc — clipboard owns it after SetClipboardData
    HGLOBAL hMemA = GlobalAlloc(GMEM_MOVEABLE, sz + 1);
    if (!hMemA) { CloseHandle(h); return; }
    char* bufA = static_cast<char*>(GlobalLock(hMemA));
    DWORD got = 0;
    ReadFile(h, bufA, sz, &got, nullptr);
    bufA[got] = '\0';
    CloseHandle(h);

    // Convert to UTF-16 for CF_UNICODETEXT
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bufA, -1, nullptr, 0);
    if (wlen <= 0) {
        // fallback: treat as ACP
        wlen = MultiByteToWideChar(CP_ACP, 0, bufA, -1, nullptr, 0);
    }
    HGLOBAL hMemW = GlobalAlloc(GMEM_MOVEABLE, static_cast<size_t>(wlen) * sizeof(WCHAR));
    if (hMemW) {
        WCHAR* bufW = static_cast<WCHAR*>(GlobalLock(hMemW));
        int ok = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bufA, -1, bufW, wlen);
        if (ok <= 0) MultiByteToWideChar(CP_ACP, 0, bufA, -1, bufW, wlen);
        GlobalUnlock(hMemW);
    }
    GlobalUnlock(hMemA);
    GlobalFree(hMemA); // we didn't end up giving this to clipboard

    if (hMemW && OpenClipboard(nullptr)) {
        EmptyClipboard();
        if (!SetClipboardData(CF_UNICODETEXT, hMemW)) GlobalFree(hMemW);
        CloseClipboard();
        // Only a successful SetClipboardData transfers ownership.
    } else if (hMemW) {
        GlobalFree(hMemW);
    }
}

static INT_PTR CALLBACK dlg_proc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM /*lParam*/)
{
    switch (msg) {
    case WM_INITDIALOG:
        // Center on screen
        {
            RECT r; GetWindowRect(hDlg, &r);
            int w = r.right - r.left, h = r.bottom - r.top;
            int sw = GetSystemMetrics(SM_CXSCREEN);
            int sh = GetSystemMetrics(SM_CYSCREEN);
            SetWindowPos(hDlg, HWND_TOPMOST, (sw - w)/2, (sh - h)/2,
                         0, 0, SWP_NOSIZE);
        }
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_COPY_BTN:
            if (dialog_crash_txt_path)
                copy_file_to_clipboard(dialog_crash_txt_path);
            // feedback: flash button text? — minimal, stay closed-source simple
            return TRUE;
        case IDC_OPEN_BTN:
            if (dialog_folder_path)
                mc2::platform::OpenFolder(dialog_folder_path);
            return TRUE;
        case IDC_REPORT_BTN:
            mc2::platform::OpenFolder(kReportPage);
            return TRUE;
        case IDCANCEL:
        case IDOK:
            EndDialog(hDlg, 0);
            return TRUE;
        }
        break;
    case WM_CLOSE:
        EndDialog(hDlg, 0);
        return TRUE;
    }
    return FALSE;
}

// Construct a DLGTEMPLATEEX-ish in-memory template using the classic
// DLGTEMPLATE form (simpler, sufficient for 3 buttons + static text).
// Layout:
//   DLGTEMPLATE + menu(0) + class(0) + title(unicode)
//   per-item: align DWORD, DLGITEMTEMPLATE + class(atom) + title + 0
static void align_dword(BYTE** p)
{
    ULONG_PTR v = (ULONG_PTR)*p;
    v = (v + 3) & ~((ULONG_PTR)3);
    *p = reinterpret_cast<BYTE*>(v);
}
static BYTE* write_word(BYTE* p, WORD v) { *reinterpret_cast<WORD*>(p) = v; return p + 2; }
static BYTE* write_dword(BYTE* p, DWORD v){ *reinterpret_cast<DWORD*>(p) = v; return p + 4; }
static BYTE* write_wstr(BYTE* p, const WCHAR* s)
{
    if (!s) { *reinterpret_cast<WORD*>(p) = 0; return p + 2; }
    while (*s) { *reinterpret_cast<WORD*>(p) = static_cast<WORD>(*s); p += 2; ++s; }
    *reinterpret_cast<WORD*>(p) = 0;
    return p + 2;
}

// A fatal backend exit (device lost) writes the bundle without this dialog: fatalBackendFailure hides the fullscreen game
// window, shows its own bounded message and terminates, so the process never sits on a modal box behind an exclusive window.
static volatile LONG g_suppress_dialog = 0;

static void show_crash_dialog(mc2::czstring crash_txt_path,
                              const WCHAR* folder_path_w,
                              const char* /*folder_path_a*/)
{
    // CURSOR-GRAB-FIX-1: a window nobody is watching must not seize the user's
    // attention either. dlg_proc() below forces this dialog HWND_TOPMOST and
    // centres it on the primary display, and DialogBoxIndirectParamW is MODAL --
    // so an unattended run that crashed used to plant a focus-stealing,
    // input-eating box in the middle of whatever the user was doing, and hang
    // there until he clicked it. Second, independent guard: the call site also
    // takes the fast-exit branch (crashbundle_init sets crash_fast_exit for an
    // unattended run), and either one alone is sufficient.
    if (g_suppress_dialog) return;
    if (g_cfg.unattended) {
        static const char kMsg[] = "[CRASH] dialog suppressed (unattended run)\n";
        fwrite(kMsg, 1, sizeof(kMsg) - 1, stderr);
        fflush(stderr);
        return;
    }

    dialog_crash_txt_path = crash_txt_path;
    dialog_folder_path    = folder_path_w;

    // Dialog units: 4 DLU horizontal = 1 baseX pt; keep it simple.
    // Size: 260 x 134 DLU
    static BYTE tmpl[2048];
    memset(tmpl, 0, sizeof(tmpl));
    BYTE* p = tmpl;

    // DLGTEMPLATE
    DLGTEMPLATE dt;
    dt.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME |
               DS_SETFONT | DS_CENTER | WS_VISIBLE;
    dt.dwExtendedStyle = 0;
    dt.cdit = 5; // static body + 4 buttons
    dt.x = 0; dt.y = 0; dt.cx = 260; dt.cy = 134;
    memcpy(p, &dt, sizeof(dt)); p += sizeof(dt);
    p = write_word(p, 0); // no menu
    p = write_word(p, 0); // default dialog class

    // title
    p = write_wstr(p, L"MC2 Remastered crashed");
    // font: 8pt MS Shell Dlg (DS_SETFONT)
    p = write_word(p, 8);
    p = write_wstr(p, L"MS Shell Dlg");

    // Body text: wide, so a folder with other letters stays readable. 512 characters hold a 260-character folder and the text.
    WCHAR body[512];
    _snwprintf_s(body, _countof(body), _TRUNCATE,
                 L"MC2 Remastered crashed.\n\nReport saved to:\n%ls\n\nTo help us fix it, press Report page and drag crash.txt from the folder into the page. "
                 L"Nothing is sent by itself.",
                 folder_path_w ? folder_path_w : L"(unknown)");

    // --- Static text --- (SS_EDITCONTROL: a long path without spaces wraps)
    align_dword(&p);
    DLGITEMTEMPLATE it;
    it.style = WS_CHILD | WS_VISIBLE | SS_LEFT | SS_EDITCONTROL | SS_NOPREFIX;
    it.dwExtendedStyle = 0;
    it.x = 8; it.y = 8; it.cx = 244; it.cy = 94;
    it.id = IDC_BODY_TEXT;
    memcpy(p, &it, sizeof(it)); p += sizeof(it);
    p = write_word(p, 0xFFFF); p = write_word(p, 0x0082); // static class atom
    p = write_wstr(p, body);
    p = write_word(p, 0); // 0 creation-data length

    // --- Copy crash report ---
    align_dword(&p);
    it.style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON;
    it.x = 8;  it.y = 112; it.cx = 80; it.cy = 16;
    it.id = IDC_COPY_BTN;
    memcpy(p, &it, sizeof(it)); p += sizeof(it);
    p = write_word(p, 0xFFFF); p = write_word(p, 0x0080); // button class atom
    p = write_wstr(p, L"Copy crash report");
    p = write_word(p, 0);

    // --- Open folder ---
    align_dword(&p);
    it.style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON;
    it.x = 92; it.y = 112; it.cx = 56; it.cy = 16;
    it.id = IDC_OPEN_BTN;
    memcpy(p, &it, sizeof(it)); p += sizeof(it);
    p = write_word(p, 0xFFFF); p = write_word(p, 0x0080);
    p = write_wstr(p, L"Open folder");
    p = write_word(p, 0);

    // --- Report page (the issue page in the browser; the game sends nothing) ---
    align_dword(&p);
    it.style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON;
    it.x = 152; it.y = 112; it.cx = 56; it.cy = 16;
    it.id = IDC_REPORT_BTN;
    memcpy(p, &it, sizeof(it)); p += sizeof(it);
    p = write_word(p, 0xFFFF); p = write_word(p, 0x0080);
    p = write_wstr(p, L"Report page");
    p = write_word(p, 0);

    // --- Close (default) ---
    align_dword(&p);
    it.style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON;
    it.x = 212; it.y = 112; it.cx = 40; it.cy = 16;
    it.id = IDCANCEL;
    memcpy(p, &it, sizeof(it)); p += sizeof(it);
    p = write_word(p, 0xFFFF); p = write_word(p, 0x0080);
    p = write_wstr(p, L"Close");
    p = write_word(p, 0);

    DialogBoxIndirectParamW(GetModuleHandleW(nullptr),
                            (LPCDLGTEMPLATEW)tmpl,
                            nullptr, dlg_proc, 0);
}

// ---------------------------------------------------------------------------
// The SEH filter
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Session sentinel (crash_session_sentinel.h): no exit without a record
// ---------------------------------------------------------------------------
static std::filesystem::path g_sentinel;

static uint64_t process_created(HANDLE process)
{
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
    return (static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

// A crash folder holding crash.txt = header + `body`, plus the ring; `ep` adds the stack of the caller.
static bool write_exit_record(std::string_view body, EXCEPTION_POINTERS* ep,
                              const std::filesystem::path& trace = {})
{
    build_crash_folder();
    static char txt[32 * 1024];
    size_t n = 0;
    if (ep) n = format_crash_txt(ep, txt, sizeof txt);
    else sbuff(txt, sizeof txt, &n, "MC2 Remastered Crash Report\nFingerprint: %s\n", MC2_BUILD_FP_LITERAL);
    sbuff(txt, sizeof txt, &n, "%.*s\n", static_cast<int>(body.size()), body.data());
    if (!trace.empty()) {
        std::error_code ec;
        const auto copy = std::filesystem::path(g_crash_folderW) / "diagnostic_trace.jsonl";
        if (std::filesystem::copy_file(trace, copy, ec))
            sbuff(txt, sizeof txt, &n, "Last events: diagnostic_trace.jsonl in this folder (GitHub takes it only inside a .zip)\n");
    }
    const bool written = write_file_all(g_crash_txtA, txt, static_cast<DWORD>(n)) != FALSE;
    if (ep) write_ring_snapshot();   // the ring is this process's: it belongs only to an exit seen live
    mc2::fmt::print_err("[CRASHBUNDLE] {} bundle={}\n", body.substr(0, body.find('\n')), mc2::fmt::safe(g_crash_folderA));
    fflush(stderr);
    return written;
}

static void append_battle_line(const char* status, int64_t steps);
static bool g_previousHasBattle = false;   // the report folder holds battle.mc2replay
static std::wstring g_previousReport;   // the report made at this start for a session that ended without closing

// Once per dead session (its record is gone after this start), only with a person in front of the PC.
static void show_previous_session_notice()
{
    if (g_previousReport.empty() || g_cfg.unattended || g_cfg.crash_fast_exit) return;
    // Harness starts in a visible window: the same list as fatalBackendFailure (render_backend_select.cpp).
    if (mc2::gate::isSet<"MC2_SMOKE_MODE">() || mc2::gate::isSet<"MC2_NO_LAUNCHER">() ||
        mc2::gate::isSet<"MC2_SMOKE_SEED">() || mc2::gate::isSet<"MC2_HEARTBEAT">()) return;
    const std::wstring text = L"The game did not close properly last time: it froze, it was ended from outside, or the PC went off.\n\n"
        L"A report is in:\n" + g_previousReport +
        L"\n\nIf it froze or crashed, please send us crash.txt from that folder. Nothing is sent by itself."
        + (g_previousHasBattle ? std::wstring(L"\n\nThe folder also holds battle.mc2replay: the orders you gave in that battle, so that we can play it again.") : std::wstring())
        + L"\n\nOpen the folder and the report page now?";
    if (MessageBoxW(nullptr, text.c_str(), L"MC2 Remastered", MB_YESNO | MB_DEFBUTTON2 | MB_ICONINFORMATION | MB_SETFOREGROUND) != IDYES) return;
    mc2::platform::OpenFolder(g_previousReport.c_str());
    mc2::platform::OpenFolder(kReportPage);
}

// Previous sessions of this install whose process is gone without closing their sentinel died silently: record each once.
static void record_orphaned_sessions(const std::filesystem::path& dir)
{
    std::error_code ec;
    // Snapshot first: the loop deletes entries of the directory it would otherwise still be walking.
    std::vector<std::filesystem::path> entries;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
        entries.push_back(entry.path());
    for (const auto& path : entries) {
        if (path.extension() != ".open") continue;
        std::string text;
        if (FILE* f = _wfopen(path.c_str(), L"rb")) {
            char buf[512];
            text.assign(buf, fread(buf, 1, sizeof buf, f));
            fclose(f);
        }
        const auto s = mc2::crash::parseSentinel(text);
        auto marker = path;
        marker.replace_extension(".stopped");
        auto vkPath = path;
        vkPath.replace_extension(".vk");
        bool alive = false;
        uint64_t created = 0;
        if (s) {
            if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, s->pid)) {
                DWORD code = 0;
                alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
                created = process_created(h);
                CloseHandle(h);
            }
            if (!mc2::crash::sentinelOrphaned(*s, alive, created)) continue;
            std::string stopped;
            if (FILE* f = _wfopen(marker.c_str(), L"rb")) {
                char buf[512];
                stopped.assign(buf, fread(buf, 1, sizeof buf, f));
                fclose(f);
            }
            std::string vkState;   // the dead session's last Vulkan state and system notes (crashbundle_note_vk / _system)
            if (FILE* f = _wfopen(vkPath.c_str(), L"rb")) {
                char buf[2048];
                vkState.assign(buf, fread(buf, 1, sizeof buf, f));
                fclose(f);
            }
            const std::string body = "Reason: unclean exit: session pid " + std::to_string(s->pid) +
                " ended with no exit record and no crash bundle (no handler ran: external kill, stack overflow inside the handler, "
                "or fast-fail)\nSession build: " + s->build +
                (vkState.empty() ? std::string() : "\nLast state of that session:\n" + mc2::crash::reportedVkState(vkState));
            if (!mc2::crash::retireOrphanedSentinel(*s, mc2::crash::parseSentinel(stopped), [&] {
                    g_previousHasBattle = false;   // the notice names this report's folder only
                    const bool ok = write_exit_record(body, nullptr, dir / "diagnostic_trace.jsonl");
                    if (!ok) return false;
                    // The dead session's battle file, only under the profile that made it, copied before the report is announced.
                    const auto battle = mc2::crash::parseBattleNote(vkState);
                    char root[MAX_PATH] = {};
                    if (!battle.name.empty() && mc2::platform::GetUserDataDirectory(root) &&
                        mc2::crash::profileTag(root) == battle.profile) {
                        const auto copy = std::filesystem::path(g_crash_folderW) / "battle.mc2replay";
                        const auto result = mc2::crash::copyBattleFile(root, battle.name, copy, kBattleCopyLimit);
                        if (result == "too large") append_battle_line("too large", -1);
                        else if (result == "copied") {
                            std::string tail(64 * 1024, ' ');
                            const bool partial = std::filesystem::file_size(copy, ec) > tail.size();
                            bool midRow = false;
                            if (FILE* f = _wfopen(copy.c_str(), L"rb")) {
                                if (partial) {   // the byte before the window says whether the window starts inside a row
                                    fseek(f, -static_cast<long>(tail.size() + 1), SEEK_END);
                                    midRow = fgetc(f) != '\n';
                                }
                                tail.resize(fread(tail.data(), 1, tail.size(), f));
                                fclose(f);
                            } else tail.clear();
                            if (midRow) {
                                const auto nl = tail.find('\n');
                                tail.erase(0, nl == std::string::npos ? tail.size() : nl + 1);
                            }
                            append_battle_line(nullptr, mc2::crash::lastCheckpointStep(tail));
                            g_previousHasBattle = true;
                        }
                    }
                    g_previousReport = g_crash_folderW;
                    return true;
                })) continue;
        }
        std::filesystem::remove(path, ec);
        std::filesystem::remove(marker, ec);
        std::filesystem::remove(vkPath, ec);
    }
}

// exit() while the frame loop still runs bypasses the loop's EXIT_REASON: record it with the caller's stack.
static void session_exit_check()
{
    if (!g_sentinelOpen) return;
    CONTEXT ctx;
    RtlCaptureContext(&ctx);
    EXCEPTION_RECORD rec{};
    rec.ExceptionCode = 0xE0004D45u;   // private "MC2 exit" code
#if defined(_M_X64)
    rec.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Rip);
#endif
    EXCEPTION_POINTERS ep{&rec, &ctx};
    write_exit_record("Reason: exit() called while the frame loop was running (no EXIT_REASON)", &ep);
    crashbundle_session_close();
}

void crashbundle_session_open()
{
    if (!g_cfg.initialized || g_sentinelOpen) return;
    try {
        g_sentinel = std::filesystem::path(g_cfg.exe_dir) / "debug_state" / ("session_" + std::to_string(GetCurrentProcessId()) + ".open");
        wcsncpy_s(g_sentinelPathW, g_sentinel.c_str(), _TRUNCATE);
        wcsncpy_s(g_vkPathW, vk_state_path().c_str(), _TRUNCATE);
        const std::string text = mc2::crash::formatSentinel({GetCurrentProcessId(), process_created(GetCurrentProcess()), MC2_BUILD_FP_LITERAL});
        if (FILE* f = _wfopen(g_sentinel.c_str(), L"wb")) {
            g_sentinelOpen = fwrite(text.data(), 1, text.size(), f) == text.size();
            fclose(f);
        }
        std::lock_guard<std::mutex> lock(g_vkStateMutex);
        flush_vk_state();
    } catch (...) { return; }
    static const bool registered = (std::atexit(session_exit_check), at_quick_exit(session_exit_check), true);
    (void)registered;
}

// crash.txt gains the attachment line only after the copy succeeded (or said "too large"). No allocation: the filter calls it.
static void append_battle_line(const char* status, int64_t steps)
{
    char line[160];
    int n;
    if (status) {
        n = mc2::fmt::to_buf(line, "\nbattle file: {}\n", mc2::fmt::safe(status));
    } else if (steps >= 0) {
        n = mc2::fmt::to_buf(line, "\nbattle file: battle.mc2replay steps={} (the orders of this battle, no names, no paths)\n", steps);
    } else {
        n = mc2::fmt::to_buf(line, "\nbattle file: battle.mc2replay steps=unknown (the orders of this battle, no names, no paths)\n");
    }
    if (n <= 0 || n >= static_cast<int>(sizeof line)) return;
    HANDLE h = CreateFileA(g_crash_txtA, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(h, line, static_cast<DWORD>(n), &wrote, nullptr);
    CloseHandle(h);
}

static bool is_link_or_missing(const char* path)
{
    const DWORD a = GetFileAttributesA(path);
    return a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

// The crash filter's copy of the open battle file into the crash folder: Win32 calls and static buffers only, no lock, no allocation.
// A partial destination is deleted. The recorder's unflushed last row is not in the file: lost by design.
static void copy_battle_in_filter()
{
    static char buf[64 * 1024];
    char name[sizeof g_battleName];
    memcpy(name, g_battleName, sizeof name);
    name[sizeof name - 1] = '\0';
    if (!mc2::crash::battleNoteValid(name) || !g_battleRootA[0]) return;
    char dir[MAX_PATH], src[MAX_PATH], dst[MAX_PATH];
    mc2::fmt::to_buf_n(dir, _countof(dir), "{}\\replays", mc2::fmt::safe(g_battleRootA));
    mc2::fmt::to_buf_n(src, _countof(src), "{}\\replays\\{}", mc2::fmt::safe(g_battleRootA), mc2::fmt::safe(name + 8));
    mc2::fmt::to_buf_n(dst, _countof(dst), "{}\\battle.mc2replay", mc2::fmt::safe(g_crash_folderA));
    if (is_link_or_missing(dir) || is_link_or_missing(src)) return;
    HANDLE in = CreateFileA(src, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (in == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(in, &size)) { CloseHandle(in); return; }
    if (static_cast<uint64_t>(size.QuadPart) > kBattleCopyLimit) { CloseHandle(in); append_battle_line("too large", -1); return; }
    HANDLE out = CreateFileA(dst, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) { CloseHandle(in); return; }
    uint64_t total = 0;
    bool ok = true;
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(in, buf, sizeof buf, &got, nullptr)) { ok = false; break; }
        if (got == 0) break;
        total += got;
        DWORD wrote = 0;
        if (total > kBattleCopyLimit || !WriteFile(out, buf, got, &wrote, nullptr) || wrote != got) { ok = false; break; }
    }
    CloseHandle(out);
    if (!ok) { CloseHandle(in); DeleteFileA(dst); return; }
    // The last whole checkpoint row is in the file's tail; a tail that starts mid-row drops its first line.
    const uint64_t tailAt = total > sizeof buf ? total - sizeof buf : 0;
    LARGE_INTEGER to;
    to.QuadPart = static_cast<LONGLONG>(tailAt);
    DWORD got = 0;
    int64_t steps = -1;
    bool midRow = tailAt != 0;   // the byte before the window says whether the window starts inside a row
    if (tailAt) {
        char prev = 0;
        LARGE_INTEGER before;
        before.QuadPart = to.QuadPart - 1;
        midRow = !(SetFilePointerEx(in, before, nullptr, FILE_BEGIN) && ReadFile(in, &prev, 1, &got, nullptr) && got == 1 && prev == '\n');
    }
    if (SetFilePointerEx(in, to, nullptr, FILE_BEGIN) && ReadFile(in, buf, sizeof buf, &got, nullptr)) {
        std::string_view tail(buf, got);
        if (midRow) tail.remove_prefix((std::min)(tail.size(), tail.find('\n') == std::string_view::npos ? tail.size() : tail.find('\n') + 1));
        steps = mc2::crash::lastCheckpointStep(tail);
    }
    CloseHandle(in);
    append_battle_line(nullptr, steps);
}

// The session has its record (clean end or bundle): no later note may leave a stray .vk. The filter path never blocks or allocates.
static void session_close(bool mayBlock)
{
    if (!g_sentinelOpen) return;
    g_sentinelOpen = false;
    _wremove(g_sentinelPathW);
    mc2::crash::closeVkRecord(g_vkStateMutex, g_vkStateClosed, mayBlock, [] { _wremove(g_vkPathW); });
}

void crashbundle_session_close() { session_close(true); }

void crashbundle_guard_thread_stack()
{
    // A stack overflow runs the filter on what is left of the stack; without a reserve the filter faults and the process dies silently.
    mc2::platform::GuardThreadStack();
}

static volatile LONG g_in_filter = 0;

static LONG WINAPI crashbundle_filter(EXCEPTION_POINTERS* ep)
{
    // Re-entrancy guard: if we fault inside the filter, fall through.
    if (InterlockedCompareExchange(&g_in_filter, 1, 0) != 0)
        return EXCEPTION_CONTINUE_SEARCH;

    bool viaCrashpad = false;
    __try {
        build_crash_folder();

        // Preserve the dump before any best-effort diagnostics can fault on damaged heap/stack state.
        const DWORD code = ep->ExceptionRecord->ExceptionCode;
        const bool synthetic = code == 0xE0004D45u || code == 0xE0004D46u;
        viaCrashpad = !synthetic && g_crashpad_filter && crashpad_active();
        if (!viaCrashpad) write_minidump(ep);

        // 1) Build crash.txt content (also printed to stderr)
        static char crashtxt[32 * 1024];
        size_t n = format_crash_txt(ep, crashtxt, sizeof(crashtxt));

        // Keep the historical stderr trace the existing filter produced —
        // operators watching the console still see what they expect.
        fwrite(crashtxt, 1, n, stderr);
        fflush(stderr);

        // 2) Write crash.txt
        write_file_all(g_crash_txtA, crashtxt, static_cast<DWORD>(n));
        copy_battle_in_filter();   // before session_close: that is the last moment the note is certain to be whole
        session_close(false);   // this bundle is the session's record

        // 3) Write last_trace.txt
        write_ring_snapshot();
        g_content.snapshot(g_crash_folderA);
        __try { mc2vk::infra::crashSnapshot(g_crash_folderA); }
        __except(EXCEPTION_EXECUTE_HANDLER) { /* A damaged mapping must not prevent the CPU bundle. */ }

        // 4) Write profile.json
        write_profile_json();

        // 6) Either terminate now (headless soak/harness) or show the dialog.
        if (g_cfg.crash_fast_exit) {
            if (viaCrashpad) write_minidump(ep, true);   // terminates when the handler takes the dump
            // Loud, single-line, parseable marker to stderr (always live) so the
            // watching harness/MCP detects the crash + bundle path immediately,
            // then exit WITHOUT the modal dialog (no WaitForExit-timeout wait).
            char mk[MAX_PATH + 64];
            int mn = mc2::fmt::to_buf(mk, "\n[CRASH] FAST-EXIT code=0x{:08X} bundle={}\n",
                                      ep->ExceptionRecord->ExceptionCode, g_crash_folderA);
            if (mn >= static_cast<int>(sizeof(mk))) mn = static_cast<int>(sizeof(mk)) - 1;
            if (mn > 0) { fwrite(mk, 1, static_cast<size_t>(mn), stderr); fflush(stderr); }
            char dm[MAX_PATH + 32];
            int dn = mc2::fmt::to_buf(dm, "[CRASH] minidump={}\n", mc2::fmt::safe(g_minidump_path));
            if (dn >= static_cast<int>(sizeof(dm))) dn = static_cast<int>(sizeof(dm)) - 1;
            if (dn > 0) { fwrite(dm, 1, static_cast<size_t>(dn), stderr); fflush(stderr); }
            TerminateProcess(GetCurrentProcess(),
                             ep->ExceptionRecord->ExceptionCode);
        }
        // Modal dialog — blocks until user dismisses (interactive runs only).
        show_crash_dialog(g_crash_txtA, g_crash_folderW, g_crash_folderA);
    }
    __except(EXCEPTION_EXECUTE_HANDLER) {
        // swallow any fault inside the filter; the OS still owns the crash.
    }
    // A fault in the local diagnostics must not cost the dump: the handler still gets the original exception.
    if (viaCrashpad) {
        __try { write_minidump(ep, true); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // Let the OS do its default thing (WER, JIT debugger, etc.) after us.
    return EXCEPTION_CONTINUE_SEARCH;
}

// The Windows heap ends the process on a corrupted block without running the unhandled-exception
// filter, so a heap-corruption crash would leave no bundle. The vectored handler is the one
// in-process hook that still sees STATUS_HEAP_CORRUPTION, and the process dies right after it.
static LONG WINAPI crashbundle_heap_corruption_handler(EXCEPTION_POINTERS* ep)
{
    constexpr DWORD kStatusHeapCorruption = 0xC0000374;
    if (ep->ExceptionRecord->ExceptionCode != kStatusHeapCorruption)
        return EXCEPTION_CONTINUE_SEARCH;
    return crashbundle_filter(ep);
}

// Keep the exact image and PDB: a later incremental link invalidates the dump's unwind data and symbol age.
static void archive_hang_symbols()
{
    if (!g_cfg.exe_path[0]) return;
    std::filesystem::path image(g_cfg.exe_path), folder(g_crash_folderA);
    std::string status;
    for (int i = 0; i < 2; ++i) {
        std::error_code error;
        std::filesystem::copy_file(image, folder / image.filename(), std::filesystem::copy_options::overwrite_existing, error);
        status += std::format("{}: {}\n", image.filename().string(), error ? error.message() : "copied");
        image.replace_extension(".pdb");
    }
    const auto path = (folder / "symbols.txt").string();
    write_file_all(path.c_str(), status.data(), static_cast<DWORD>(status.size()));
}

// Main-thread stall: the watchdog thread writes a live-process bundle (all thread stacks in the minidump) so a hang that the
// user or Windows later kills leaves evidence. The session stays open: the process is still running.
static void hang_dump_body(std::string_view why)
{
    build_crash_folder();
    const char* const loadStep = graphics::current_loading_phase();
    const char* const mainPhase = graphics::current_main_phase();
    const bool inLoad = loadStep && loadStep[0];
    const std::uint64_t phaseMs = inLoad ? graphics::current_loading_phase_ms() : graphics::current_main_phase_ms();
    const auto seconds = static_cast<unsigned long long>(phaseMs / 1000);
    const auto phaseName = mc2::fmt::safe(inLoad ? loadStep : "none");
    const auto mainName = mc2::fmt::safe(mainPhase && mainPhase[0] ? mainPhase : "none");
    char phaseText[768];
    if (inLoad)
        mc2::fmt::to_buf(phaseText, "Load step: {} for {} s, main phase: {}", phaseName, seconds, mainName);
    else
        mc2::fmt::to_buf(phaseText, "Load step: {}, main phase: {} for {} s", phaseName, mainName, seconds);
    char reason[4096];
    char stopsText[mc2::stops::kKept * (mc2::stops::kLineMax + 1) + 64];
    format_stops(stopsText, sizeof stopsText);
    const int bytes = mc2::fmt::to_buf(reason,
        "Reason: main-thread hang watchdog: {}\n{}\nFingerprint: {}\n{}Last Vulkan state:\n{}\nSystem:\n{}",
        why, mc2::fmt::safe(phaseText),
        mc2::fmt::safe(MC2_BUILD_FP_LITERAL), mc2::fmt::safe(stopsText), mc2::fmt::safe(g_vkStateText), mc2::fmt::safe(g_systemText));
    if (bytes > 0) write_file_all(g_crash_txtA, reason, DWORD(bytes));
    write_ring_snapshot();
    const auto path = (std::filesystem::path(g_crash_folderA) / "frame_phases.txt").string();
    HANDLE phases = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (phases != INVALID_HANDLE_VALUE) {
        graphics::write_main_phase_history(phases);
        CloseHandle(phases);
    }
    write_minidump(nullptr);
    archive_hang_symbols();
}

void crashbundle_hang_dump(std::string_view why)
{
    static volatile LONG s_dumps = 0;
    if (s_dumps >= 3) return;
    if (InterlockedCompareExchange(&g_in_filter, 1, 0) != 0) return;
    InterlockedIncrement(&s_dumps);
    char text[128];
    const size_t n = why.size() < sizeof text - 1 ? why.size() : sizeof text - 1;
    memcpy(text, why.data(), n);
    text[n] = 0;
    __try { hang_dump_body({text, n}); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    InterlockedExchange(&g_in_filter, 0);
}

extern "C" void crashbundle_device_lost(void)
{
    if (InterlockedCompareExchange(&g_in_filter, 1, 0) != 0) return;
    build_crash_folder();
    char reason[4096];
    char stopsText[mc2::stops::kKept * (mc2::stops::kLineMax + 1) + 64];
    format_stops(stopsText, sizeof stopsText);
    const int bytes = mc2::fmt::to_buf(reason, "Reason: Vulkan device lost\nFingerprint: {}\n{}Last Vulkan state:\n{}\nSystem:\n{}", mc2::fmt::safe(MC2_BUILD_FP_LITERAL),
                                       mc2::fmt::safe(stopsText), mc2::fmt::safe(g_vkStateText), mc2::fmt::safe(g_systemText));
    if (bytes > 0) write_file_all(g_crash_txtA, reason, DWORD(bytes));
    session_close(false);
    write_ring_snapshot();
    g_content.snapshot(g_crash_folderA);
    write_profile_json();
    write_minidump(nullptr); // Live-process dump: there is no CPU exception for device loss.
    mc2vk::infra::crashSnapshot(g_crash_folderA);
    mc2::fmt::print_err("[CRASHBUNDLE] device_lost bundle={}\n", g_crash_folderA);
    InterlockedExchange(&g_in_filter, 0);
}

// ---------------------------------------------------------------------------
// Public init + test trigger
// ---------------------------------------------------------------------------
// Fatal-path entry for handlers that run outside SEH (SIGABRT, the CRT invalid-parameter handler, the overlap audit abort).
// Builds a synthetic exception from the current context and runs the same pipeline as the unhandled-exception filter, so the
// bundle holds crash.txt, last_trace.txt and a minidump whose stack runs through the caller. Output goes through WriteFile.
void crashbundle_fatal(std::string_view what)
{
    char ring[512];
    const size_t rn = what.size() < sizeof ring - 1 ? what.size() : sizeof ring - 1;
    memcpy(ring, what.data(), rn);
    ring[rn] = 0;
    memcpy(g_fatalReason, ring, rn + 1);
    crashbundle_append(ring);
    CONTEXT ctx;
    RtlCaptureContext(&ctx);
    EXCEPTION_RECORD rec;
    memset(&rec, 0, sizeof rec);
    rec.ExceptionCode = 0xE0004D46u;  // private "MC2 fatal" code
    rec.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
#if defined(_M_X64)
    rec.ExceptionAddress = reinterpret_cast<PVOID>(ctx.Rip);
#endif
    EXCEPTION_POINTERS ep;
    ep.ExceptionRecord = &rec;
    ep.ContextRecord = &ctx;
    crashbundle_filter(&ep);
}

extern "C" void crashbundle_init(void)
{
    if (g_cfg.initialized) return;
    g_cfg.initialized = 1;

    g_cfg.destroy_trace = mc2::gate::get<"MC2_DESTROY_TRACE">() ? 1 : 0;
    g_cfg.heartbeat = mc2::gate::get<"MC2_HEARTBEAT">() ? 1 : 0;
    g_cfg.abl_trace = mc2::gate::get<"MC2_ABL_TRACE">() ? 1 : 0;
    g_cfg.abl_reg_trace = mc2::gate::get<"MC2_ABL_REG_TRACE">() ? 1 : 0;
    g_cfg.ff_trace = mc2::gate::get<"MC2_FF_TRACE">() ? 1 : 0;
    // Headless crash fast-exit: write the bundle, then terminate WITHOUT the
    // modal dialog so an automated soak/harness process exits immediately on
    // crash (the watcher sees it now, not at the WaitForExit timeout). Auto-on
    // under the crash-soak; also settable directly.
    g_cfg.crash_fast_exit = mc2::gate::get<"MC2_CRASH_FAST_EXIT">() ? 1 : 0;
    { int soak = 0; soak = mc2::gate::get<"MC2_SOAK_AUTOWIN">() ? 1 : 0; if (soak) g_cfg.crash_fast_exit = 1; }

    // CURSOR-GRAB-FIX-1: an unattended run implies fast-exit. Declared here
    // rather than by adding another gate read per variable so this
    // file agrees with the engine's ONE definition of "no user is watching"
    // (gos_render.h / gameos_input.cpp) instead of re-deriving it and drifting.
    //
    // META4-CLOSE-1: that definition is gos_NoUserPresentRequested(), not the
    // wider gos_UnattendedRunRequested(). The wide one is true for a bare
    // MC2_NO_CURSOR_GRAB=1 -- a documented INTERACTIVE option -- so a player
    // who set it lost the crash dialog and got a forced fast-exit instead. A
    // crash dialog is exactly the user-visible UI that may only be suppressed
    // when there is provably no user to see it.
    g_cfg.unattended = gos_NoUserPresentRequested() ? 1 : 0;
    if (g_cfg.unattended)
        g_cfg.crash_fast_exit = 1;

    auto& exe_path = g_cfg.exe_path;
    DWORD got = GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
    if (got >= MAX_PATH) exe_path[0] = '\0';
    // No exception may leave this extern "C" function, and a path near MAX_PATH must not reach the CRT invalid-parameter handler.
    g_cfg.exe_dir[0] = '.'; g_cfg.exe_dir[1] = '\0';
    try {
        if (got > 0 && got < MAX_PATH) {
            const std::string exeDir = std::filesystem::path(exe_path).parent_path().string();
            if (!exeDir.empty() && exeDir.size() < sizeof(g_cfg.exe_dir)) memcpy(g_cfg.exe_dir, exeDir.c_str(), exeDir.size() + 1);
        }
        note_windows_version();
        note_wine_version();
        const auto journalDir = std::filesystem::path(g_cfg.exe_dir) / "debug_state";
        std::error_code journalEc;
        std::filesystem::create_directories(journalDir, journalEc);
        const auto journal = "crash_content_" + std::to_string(GetCurrentProcessId()) + ".jsonl";
        if (g_content.init((journalDir / journal).string()))
            g_content.mod("base", -1);
        record_orphaned_sessions(journalDir);
    } catch (...) {}
    crashbundle_guard_thread_stack();
    mc2_log_set_crash_sink(crashbundle_append);
    // Order matters: crashpad installs its unhandled-exception filter first, ours goes on top and calls it
    // (write_minidump) for the out-of-process dump, so the two never compete for the same exception.
    crashpad_start();
    {
        LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(crashbundle_filter);
        if (crashpad_active() && prev != crashbundle_filter) g_crashpad_filter = prev;
    }
    AddVectoredExceptionHandler(1, crashbundle_heap_corruption_handler);
    mc2::overlap::installFatalHandlers(crashbundle_fatal);
    mc2::setFatalBackendSink([](std::string_view why) {
        char line[480];
        const int n = mc2::fmt::to_buf(line, "fatal backend exit 3: {}", why);
        InterlockedExchange(&g_suppress_dialog, 1);
        crashbundle_fatal(std::string_view(line, n > 0 ? std::min<size_t>(static_cast<size_t>(n), sizeof line - 1) : 0));
    });
    // Last: every handler is installed and no game window exists yet.
    try { show_previous_session_notice(); } catch (...) {}
}

extern "C" void crashbundle_trigger_test_crash(void)
{
    mc2::fmt::print_err("[CRASHBUNDLE] RAlt+Shift+C test crash triggered\n");
    fflush(stderr);
    crashbundle_append("[CRASHBUNDLE] test crash triggered via RAlt+Shift+C");
    volatile int* p = static_cast<volatile int*>(nullptr);
    *p = 0xDEADC0DE; // null write → SEH
}


// Retain the predecessor diagnostic filter behind the native crash seam.
[[maybe_unused]] static LONG WINAPI mc2_unhandled_exception_filter(EXCEPTION_POINTERS* ep)
{
    fprintf(stderr, "\n========================================\n");
    fprintf(stderr, "[CRASH] code=0x%08lX flags=0x%08lX addr=%p\n",
        ep->ExceptionRecord->ExceptionCode,
        ep->ExceptionRecord->ExceptionFlags,
        ep->ExceptionRecord->ExceptionAddress);
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
        ep->ExceptionRecord->NumberParameters >= 2) {
        fprintf(stderr, "[CRASH] %s violation at 0x%p\n",
            ep->ExceptionRecord->ExceptionInformation[0] == 0 ? "READ" :
            ep->ExceptionRecord->ExceptionInformation[0] == 1 ? "WRITE" : "EXEC",
            reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[1]));
    }

    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
    SymInitialize(proc, symbol_folder(), TRUE);

    // Walk back from the faulting context rather than capturing current stack â€”
    // CaptureStackBackTrace would start from this filter function and miss the
    // pre-exception frames we actually care about.
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 frame{};
#if defined(_M_X64) || defined(_M_AMD64)
    frame.AddrPC.Offset = ctx.Rip;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrStack.Offset = ctx.Rsp;
    DWORD machine = IMAGE_FILE_MACHINE_AMD64;
#else
    frame.AddrPC.Offset = ctx.Eip;
    frame.AddrFrame.Offset = ctx.Ebp;
    frame.AddrStack.Offset = ctx.Esp;
    DWORD machine = IMAGE_FILE_MACHINE_I386;
#endif
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Mode = AddrModeFlat;

    fprintf(stderr, "[CRASH] stack:\n");
    for (int i = 0; i < 32; ++i) {
        if (!StackWalk64(machine, proc, GetCurrentThread(), &frame, &ctx,
                          nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr))
            break;
        if (frame.AddrPC.Offset == 0) break;

        char symBuf[sizeof(SYMBOL_INFO) + 512];
        SYMBOL_INFO* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 512;
        DWORD64 disp64 = 0;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD dispL = 0;

        const char* symName = "?";
        const char* fileName = "?";
        DWORD lineNum = 0;
        if (SymFromAddr(proc, frame.AddrPC.Offset, &disp64, sym))
            symName = sym->Name;
        if (SymGetLineFromAddr64(proc, frame.AddrPC.Offset, &dispL, &line)) {
            fileName = line.FileName;
            lineNum = line.LineNumber;
        }
        fprintf(stderr, "  #%02d 0x%016llX  %s  (%s:%u)\n",
            i, static_cast<unsigned long long>(frame.AddrPC.Offset), symName, fileName, lineNum);
    }
    fflush(stderr);
    SymCleanup(proc);

    // EXCEPTION_EXECUTE_HANDLER would swallow the crash; we want to keep the
    // debugger-catch / crash-dialog behavior. Returning EXCEPTION_CONTINUE_SEARCH
    // lets the OS do whatever it would have (watson, just-in-time debugger, etc.)
    // after we've printed our trace.
    return EXCEPTION_CONTINUE_SEARCH;
}

#include <tracy/Tracy.hpp>
namespace mc2::platform {
void TraceExitCaller(const char* fn)
{
    static const bool s_trace = mc2::gate::get<"MC2_TRACE_EXIT">();
    static bool s_once = false;
    if (!s_trace) {
        if (!s_once) mc2::fmt::print_err("[EXIT] {} called\n", mc2::fmt::safe(fn));
        s_once = true;
        return;
    }
    s_once = true;

    ZoneScopedN("Shutdown.ExitStack");
    mc2::fmt::print_err("[EXIT] {} called. Stack:\n", mc2::fmt::safe(fn));
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
    static bool s_sym_initialized = false;
    if (!s_sym_initialized) { SymInitialize(proc, symbol_folder(), TRUE); s_sym_initialized = true; }

    void* frames[32];
    USHORT n = CaptureStackBackTrace(1, 32, frames, nullptr);
    for (USHORT i = 0; i < n; ++i) {
        char symBuf[sizeof(SYMBOL_INFO) + 512];
        SYMBOL_INFO* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 512;
        DWORD64 disp64 = 0;
        const char* symName = "?";
        IMAGEHLP_LINE64 line{}; line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD dispL = 0;
        const char* fileName = "?"; DWORD lineNum = 0;
        if (SymFromAddr(proc, (DWORD64)frames[i], &disp64, sym))
            symName = sym->Name;
        if (SymGetLineFromAddr64(proc, (DWORD64)frames[i], &dispL, &line)) {
            fileName = line.FileName; lineNum = line.LineNumber;
        }
        mc2::fmt::print_err("  #{:02d}  {}  ({}:{:d})\n", mc2::fmt::as_i32(i), mc2::fmt::safe(symName), mc2::fmt::safe(fileName), mc2::fmt::as_u32(lineNum));
    }
    fflush(stderr);
}
}

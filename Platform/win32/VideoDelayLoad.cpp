#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <delayimp.h>
#include <string_view>

void videoDelayLoadFailed(std::string_view dll, unsigned notification);
void videoProbeFailed(std::string_view dll, unsigned error);
void videoProbePassed();

// Delay-load failure hook. Defense-in-depth: flags unavailability if a
// delayed import ever triggers post-probe. Returns a sentinel so the
// loader's internal dispatch does not terminate the process at the
// import site. The PRIMARY mechanism is ffmpegProbeAvailability()
// below — the hook is only reached if we slip a call past the gate.
static FARPROC WINAPI Mc2VideoDelayLoadFailureHook(unsigned dliNotify,
                                                    PDelayLoadInfo pdli)
{
    if (dliNotify == dliFailLoadLib || dliNotify == dliFailGetProc) {
        videoDelayLoadFailed(pdli && pdli->szDll ? pdli->szDll : "<unknown>", dliNotify);
        return (FARPROC)0;
    }
    return 0;
}

extern "C" const PfnDliHook __pfnDliFailureHook2 = Mc2VideoDelayLoadFailureHook;

// Plain LoadLibraryA probe. Catches the only case that matters for the
// startup gate: "DLL is not present / cannot be found on disk". We do
// NOT use __HrLoadAllImportsForDll here because it additionally
// resolves every delay-loaded symbol against the DLL, which is
// over-strict — a single symbol mismatch (e.g., cross-build symbol
// churn) would falsely disable playback even though the DLL is
// functional for our real call set. If any symbol genuinely cannot be
// resolved at first use, the delay-load failure hook above still
// catches it and flips g_ffmpegAvailable then.
static bool tryLoadOne(const char* dllName)
{
    __try {
        HMODULE h = LoadLibraryA(dllName);
        if (!h) return false;
        // Keep the DLL loaded for the process lifetime. Not calling
        // FreeLibrary avoids a reload churn when real call sites hit.
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// mc2video_dlls.h is CMake-generated. It defines MC2_VIDEO_DLL_LIST as
// a static const char* const[] of the runtime DLL filenames. Single
// source of truth: the 3rdparty/ffmpeg-lgpl-win64/bin/ directory.
#include "mc2video_dlls.h"

void ffmpegProbeAvailability()
{
    // Bumping FFmpeg updates one place (the vendored tree); CMake
    // regenerates this header automatically.
    for (const char* d : MC2_VIDEO_DLL_LIST) {
        if (!tryLoadOne(d)) {
            videoProbeFailed(d, GetLastError());
            return;
        }
    }
    videoProbePassed();
}

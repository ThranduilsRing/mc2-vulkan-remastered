#include "Platform/Process.hpp"
// render_backend_select.cpp
//
// MC2_RENDER_BACKEND: the engine renders on Vulkan only; the variable is read once to report an ignored value.
// No Vulkan headers (this TU also serves the unit tests).

#include "render_backend_select.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // str<>()

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "Platform/Dialog.hpp"
#include <atomic>
#include <chrono>
#include <thread>
#include "mc2fmt.h"

namespace mc2 {

BackendRequest backendRequestFromText(const char* text) {
    if (!text || text[0] == '\0') return BackendRequest::None;
    if (std::strcmp(text, "gl") == 0 || std::strcmp(text, "GL") == 0) return BackendRequest::RemovedGl;
    if (std::strcmp(text, "vulkan") == 0 || std::strcmp(text, "VULKAN") == 0 || std::strcmp(text, "vk") == 0) return BackendRequest::None;
    return BackendRequest::Unrecognized;
}

void noteBackendEnv() {
    if (!mc2::gate::get<"MC2_VK_SHARED_GBUFFER">()) {
        mc2::fmt::print_out("[RENDER_BACKEND] MC2_VK_SHARED_GBUFFER=0 ignored: the Vulkan scene path is unconditional.\n");
        std::fflush(stdout);
    }
    const std::string envText = mc2::gate::str<"MC2_RENDER_BACKEND">();   // "" when unset or empty
    switch (backendRequestFromText(envText.c_str())) {
    case BackendRequest::RemovedGl:
        mc2::fmt::print_out("[RENDER_BACKEND] MC2_RENDER_BACKEND={} ignored: the OpenGL backend was removed; running on Vulkan.\n", mc2::fmt::safe(envText.c_str()));
        break;
    case BackendRequest::Unrecognized:
        mc2::fmt::print_out("[RENDER_BACKEND] MC2_RENDER_BACKEND={} unrecognized; running on Vulkan.\n", mc2::fmt::safe(envText.c_str()));
        break;
    case BackendRequest::None:
        return;
    }
    std::fflush(stdout);
}

namespace {
void (*g_fatalSink)(std::string_view) = nullptr;
// The first caller of either fatal exit owns it; a second (another thread) parks for good.
void enterFatal() {
    static std::atomic_flag entered = ATOMIC_FLAG_INIT;
    if (entered.test_and_set()) { for (;;) std::this_thread::sleep_for(std::chrono::hours(24)); }
}
// Shows `text` (logged only when the run is automated), writes the crash bundle and ends the process with exit code 3.
[[noreturn]] void fatalExit(const char* why, const std::string& text) {
    std::fflush(stdout);
    std::fflush(stderr);
    // stdout/stderr are NUL in normal play and the exit leaves no WER entry: this bundle is the only durable record of the exit.
    // Automated runs (smoke, crash fast-exit) must not block on a modal box.
    const bool automated = mc2::gate::isSet<"MC2_SMOKE_MODE">() || mc2::gate::isSet<"MC2_NO_LAUNCHER">() ||
                           mc2::gate::isSet<"MC2_SMOKE_SEED">() || mc2::gate::isSet<"MC2_HEARTBEAT">() ||
                           mc2::gate::get<"MC2_CRASH_FAST_EXIT">();
    // An unattended crash sink can terminate immediately: log the dialog before entering it.
    if (automated) mc2::platform::ShowFatalDialog(text.c_str(), true);
    if (auto* sink = g_fatalSink) { g_fatalSink = nullptr; sink(why); }
    if (!automated) mc2::platform::ShowFatalDialog(text.c_str(), false);
    std::fflush(stdout);
    std::fflush(stderr);
    // TerminateProcess, not exit: ExitProcess runs DLL detach, and a graphics driver detaching from a lost device can block forever.
    mc2::platform::ExitImmediately(3);
}
}
void setFatalBackendSink(void (*sink)(std::string_view)) { g_fatalSink = sink; }


void fatalBackendFailure(const char* reason) {
    enterFatal();
    const char* why = reason && reason[0] ? reason : "(unspecified)";
    mc2::fmt::print_out("[RENDER_BACKEND] FATAL: Vulkan could not be started: {}. There is no OpenGL fallback; exiting.\n", mc2::fmt::safe(why));
    static std::string text;
    text = "MechCommander 2 could not start the Vulkan renderer:\n\n";
    text += why;
    text += "\n\nUpdate your graphics driver and make sure the GPU supports the Vulkan 1.2 device profile.";
    fatalExit(why, text);
}

void fatalPlainFailure(const char* reason, const char* message) {
    enterFatal();
    const char* why = reason && reason[0] ? reason : "(unspecified)";
    mc2::fmt::print_out("[RENDER_BACKEND] FATAL: {}; exiting.\n", mc2::fmt::safe(why));
    static std::string text;
    text = message && message[0] ? message : why;
    fatalExit(why, text);
}

}  // namespace mc2

#include "Platform/Crash.hpp"
#include "gos_crashpad.h"

char missionName[1024];

// Linux: crashpad installs the fatal-signal handlers and its handler child writes the minidump into
// <exe_dir>/crashes/crashpad/pending; there is no in-process bundle writer on this platform.
extern "C" void crashbundle_init(void) { crashpad_start(); }
void crashbundle_content_fd(int, std::string_view, std::string_view) {}
void crashbundle_content_image(std::string_view, const void*, size_t) {}
void crashbundle_mod(std::string_view, int) {}
void crashbundle_save_point(std::string_view, std::string_view) {}
extern "C" void crashbundle_device_lost(void) {}
void crashbundle_note_vk(std::string_view, std::string_view) {}
void crashbundle_note_system(std::string_view, std::string_view) {}
void crashbundle_fatal(std::string_view) {}
void crashbundle_hang_dump(std::string_view) {}
void crashbundle_session_open() {}
void crashbundle_session_close() {}
void crashbundle_guard_thread_stack() {}
extern "C" void crashbundle_trigger_test_crash(void) {
    volatile int* p = nullptr;
    *p = 0xDEADC0DE;
}
namespace mc2::platform { void TraceExitCaller(const char*) {} }

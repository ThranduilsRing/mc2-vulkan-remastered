#include "../CrashpadHost.hpp"
#include <sentry.h>
#include <limits.h>
#include <unistd.h>
#include <cstdio>
#ifdef __APPLE__
#include <SDL3/SDL_filesystem.h>
#endif

namespace mc2::platform {
namespace {
char g_crash_line[PATH_MAX + 96];
size_t g_crash_line_len = 0;

// Runs in the faulting process's signal handler: only write(2) of a prebuilt line. The event is returned
// unchanged so crashpad goes on to write the dump.
sentry_value_t on_crash(const sentry_ucontext_t*, sentry_value_t event, sentry_hint_t*, void*)
{
    const ssize_t r = write(2, g_crash_line, g_crash_line_len);
    (void)r;
    return event;
}
}

const char* CrashpadHandlerName() { return "crashpad_handler"; }

std::filesystem::path CrashpadExecutableDir()
{
#ifdef __APPLE__
    const char* base = SDL_GetBasePath();
    return base ? std::filesystem::path(base) : std::filesystem::path{};
#else
    char p[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
    if (n <= 0) return {};
    p[n] = 0;
    return std::filesystem::path(p).parent_path();
#endif
}

void ConfigureCrashpad(sentry_options_t* o, const std::filesystem::path& handler, const std::filesystem::path& db)
{
    sentry_options_set_handler_path(o, handler.c_str());
    sentry_options_set_database_path(o, db.c_str());
    g_crash_line_len = static_cast<size_t>(std::snprintf(g_crash_line, sizeof g_crash_line,
        "\n[CRASH] crashpad minidump pending in %s/pending\n", db.c_str()));
    if (g_crash_line_len >= sizeof g_crash_line) g_crash_line_len = sizeof g_crash_line - 1;
    sentry_options_set_on_crash(o, on_crash, nullptr);
}

void WriteCrashPhaseLine(void*, const char*, unsigned) {}
}

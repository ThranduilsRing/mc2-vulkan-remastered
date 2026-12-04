#include "../CrashpadHost.hpp"
#include <sentry.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace mc2::platform {

const char* CrashpadHandlerName() { return "crashpad_handler.exe"; }

std::filesystem::path CrashpadExecutableDir()
{
    if (!_wpgmptr) return {};
    return std::filesystem::path(_wpgmptr).parent_path();
}

void ConfigureCrashpad(sentry_options_t* o, const std::filesystem::path& handler, const std::filesystem::path& db)
{
    sentry_options_set_handler_pathw(o, handler.c_str());
    sentry_options_set_database_pathw(o, db.c_str());
}

void WriteCrashPhaseLine(void* file, const char* line, unsigned length)
{
    DWORD written = 0;
    WriteFile(static_cast<HANDLE>(file), line, length, &written, nullptr);
}
}

#pragma once
#include <filesystem>

struct sentry_options_s;
namespace mc2::platform {
const char* CrashpadHandlerName();
std::filesystem::path CrashpadExecutableDir();
void ConfigureCrashpad(sentry_options_s* options, const std::filesystem::path& handler,
                       const std::filesystem::path& db);
void WriteCrashPhaseLine(void* file, const char* line, unsigned length);
}

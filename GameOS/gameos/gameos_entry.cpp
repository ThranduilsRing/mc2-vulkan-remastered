// Keep the process entry point separate from engine helpers used by tests.
#include <SDL3/SDL_main.h>
#ifdef _WIN32
#include <windows.h>
#include <filesystem>
#endif

#ifndef DISABLE_GAMEOS_MAIN
int gameos_main(int argc, char** argv);
int main(int argc, char** argv)
{
#ifdef _WIN32
    wchar_t executable[32768];
    const DWORD length = GetModuleFileNameW(nullptr, executable, 32768);
    if (!length || length == 32768 ||
        !SetCurrentDirectoryW(std::filesystem::path(executable).parent_path().c_str()))
        return 1;
#endif
    return gameos_main(argc, argv);
}
#endif

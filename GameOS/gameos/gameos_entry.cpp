// Keep the process entry point separate from engine helpers used by tests.
#include <SDL3/SDL_main.h>
#ifdef _WIN32
#include <SDL3/SDL_filesystem.h>
#include <filesystem>
#endif

#ifndef DISABLE_GAMEOS_MAIN
int gameos_main(int argc, char** argv);
int main(int argc, char** argv)
{
#ifdef _WIN32
    const char* directory = SDL_GetBasePath();
    if (!directory)
        return 1;
    std::error_code error;
    std::filesystem::current_path(std::filesystem::u8path(directory), error);
    if (error)
        return 1;
#endif
    return gameos_main(argc, argv);
}
#endif

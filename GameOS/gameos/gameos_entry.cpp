// Keep the process entry point separate from engine helpers used by tests.
#include <SDL3/SDL_main.h>

#ifndef DISABLE_GAMEOS_MAIN
int gameos_main(int argc, char** argv);
int main(int argc, char** argv) { return gameos_main(argc, argv); }
#endif

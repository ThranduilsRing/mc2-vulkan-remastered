/* The .app's main program: hands over to Contents/Resources/launch.sh. A Mach-O file, because the signature of a script
   lives in extended attributes that a zip loses, and macOS then calls the app damaged.
   "launcher --exchange A B" swaps the names A and B in one step (the updater uses it so that an app never goes missing). */
#include <libgen.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc == 4 && strcmp(argv[1], "--exchange") == 0) return renamex_np(argv[2], argv[3], RENAME_SWAP) == 0 ? 0 : 1;
    char raw[PATH_MAX], path[PATH_MAX], script[PATH_MAX + 32];
    uint32_t size = sizeof raw;
    if (_NSGetExecutablePath(raw, &size) != 0 || !realpath(raw, path)) return 1;
    snprintf(script, sizeof script, "%s/../Resources/launch.sh", dirname(path));
    execl("/bin/sh", "sh", script, (char *)NULL);
    return 1;
}

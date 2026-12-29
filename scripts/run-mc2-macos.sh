#!/bin/sh
# Starts MechCommander 2 from the folder this script sits in; needs no Python and no Homebrew.
set -eu
here=$(cd -- "$(dirname -- "$0")" && pwd)
cd -- "$here"
# An update that was interrupted after its files were copied is finished first (install.sh puts each file in place by rename).
if [ -f .mc2-new/.ready ] || [ "$(sed -n 1p .mc2-update/state.txt 2>/dev/null)" = applying ]; then
    finisher=.mc2-new/install.sh; [ -f "$finisher" ] || finisher=install.sh
    if ! sh "$finisher" --finish --game "$PWD" >/dev/null 2>&1; then
        echo "run-mc2: the interrupted update could not be finished, so the game was not started." >&2
        exit 1
    fi
fi
if [ ! -x ./mc2 ]; then
    echo "run-mc2: ./mc2 is missing or not executable (extract the whole tarball with tar and keep its permissions)." >&2
    exit 1
fi
# The game is Vulkan only. The bundled Vulkan loader and KosmicKrisp (Vulkan on Metal) driver sit beside it;
# VK_DRIVER_FILES / SDL_VULKAN_LIBRARY set beforehand still win, for anyone testing another driver.
export DYLD_LIBRARY_PATH="$here/lib${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
export VK_DRIVER_FILES="${VK_DRIVER_FILES:-$here/vulkan/icd.d/libkosmickrisp_icd.json}"
export SDL_VULKAN_LIBRARY="${SDL_VULKAN_LIBRARY:-$here/lib/libvulkan.1.dylib}"
exec ./mc2 "$@"

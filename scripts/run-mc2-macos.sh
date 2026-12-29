#!/bin/sh
# Starts MechCommander 2 from the folder this script sits in; needs no Python and no Homebrew.
set -eu
here=$(cd -- "$(dirname -- "$0")" && pwd)
cd -- "$here"
# An update that was interrupted after its files were copied is finished first (install.sh puts each file in place by rename).
if [ -f .mc2-new/.ready ] || [ "$(sed -n 1p .mc2-update/state.txt 2>/dev/null)" = applying ]; then
    # A helper that is still at work on the update is waited for (a note after 5 s, MC2_UPDATE_WAIT seconds at most, 600 by default): the
    # game never starts, nor is a file put in place, under a living helper. A helper that has died leaves no wait.
    waited=0
    while :; do
        live=
        for hp in $(cat .mc2-update/helper.pid 2>/dev/null); do
            case $hp in ""|*[!0-9]*) continue ;; esac
            if kill -0 "$hp" 2>/dev/null; then live=1; fi
        done
        [ -n "$live" ] || break
        if [ "$waited" -ge "${MC2_UPDATE_WAIT:-600}" ]; then
            echo "run-mc2: the update is still running, so the game was not started. Start it again when the update has finished." >&2
            exit 1
        fi
        [ "$waited" -ne 5 ] || echo "run-mc2: the update is still running; waiting for it to finish." >&2
        sleep 1; waited=$((waited + 1))
    done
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

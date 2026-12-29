#!/bin/sh
# Starts MechCommander 2 from the folder this script sits in; needs no Python and no Homebrew.
set -eu
here=$(cd -- "$(dirname -- "$0")" && pwd)
cd -- "$here"
# A start while the update helper is at work waits for it (a note after 5 s, MC2_UPDATE_WAIT seconds at most, 600 by default): no file is
# put in place under a running game, and no second installer starts. A helper that has died leaves no wait: its pid counts only when
# helper.pid is under a day old (the pid may name a stranger later) and the process is an update script.
if :; then
    waited=0
    while :; do
        live=
        if [ -n "$(find .mc2-update/helper.pid -mmin -1440 2>/dev/null)" ]; then
            for hp in $(cat .mc2-update/helper.pid 2>/dev/null); do
                case $hp in ""|*[!0-9]*) continue ;; esac
                kill -0 "$hp" 2>/dev/null || continue
                hargs=$(ps -o args= -p "$hp" 2>/dev/null || true)
                case $hargs in
                    *apply_update*|*install.sh*) live=1 ;;
                    "") live=1 ;;   # no answer from ps: the pid is taken for the helper
                esac
            done
        fi
        [ -n "$live" ] || break
        if [ "$waited" -ge "${MC2_UPDATE_WAIT:-600}" ]; then
            echo "run-mc2: the update is still running, so the game was not started. Start it again when the update has finished." >&2
            exit 1
        fi
        [ "$waited" -ne 5 ] || echo "run-mc2: the update is still running; waiting for it to finish." >&2
        sleep 1; waited=$((waited + 1))
    done
    [ -f .mc2-new/.ready ] || rm -rf .mc2-new   # a killed unpacking left only a partial .mc2-new
fi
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

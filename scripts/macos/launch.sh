#!/bin/sh
# Runs inside "MechCommander 2.app". First start and first start after an update: put the game data in place, then play.
set -u
engine=$(cd -- "$(dirname -- "$0")" && pwd -P)/engine
game="${MC2_GAME_DIR:-$HOME/Games/MC2-Remastered}"
log="${TMPDIR:-/tmp}/mechcommander2-install.log"

ask() {   # text, buttons separated by commas (the last one is the default); prints the chosen button
    osascript - "$1" "$2" <<'EOF' 2>/dev/null
on run argv
    set AppleScript's text item delimiters to ","
    set choices to text items of (item 2 of argv)
    return button returned of (display dialog (item 1 of argv) with title "MechCommander 2" buttons choices default button (count choices))
end run
EOF
}
folder() {
    osascript <<'EOF' 2>/dev/null
return POSIX path of (choose folder with prompt "Choose the folder with the mc2 zip files" default location (path to downloads folder))
EOF
}

note() {   # a notification that does not wait for a click; no dialog, no security setting
    osascript - "$1" <<'EOF' >/dev/null 2>&1 || true
on run argv
    display notification (item 1 of argv) with title "MechCommander 2"
end run
EOF
}

zips="${MC2_ZIPS_DIR:-$HOME/Downloads}"
# A start while the update helper is at work waits for it (a note after 5 s, MC2_UPDATE_WAIT seconds at most, 600 by default): no file is
# put in place under a running game, and no second installer starts. A helper that has died leaves no wait: its pid counts only when
# helper.pid is under a day old (the pid may name a stranger later) and the process is an update script.
if :; then
    waited=0
    while :; do
        live=
        if [ -n "$(find "$game"/.mc2-update/helper.pid -mmin -1440 2>/dev/null)" ]; then
            for hp in $(cat "$game"/.mc2-update/helper.pid 2>/dev/null); do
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
            echo "launch: the update is still running, so the game was not started. Start it again when the update has finished." >&2
            note "The update is still running, so the game was not started. Start it again when the update has finished."
            exit 1
        fi
        # a start from the Finder has no terminal: a note says why nothing opens
        [ "$waited" -ne 5 ] || { echo "launch: the update is still running; waiting for it to finish." >&2; note "The update is still running. The game starts when it has finished."; }
        sleep 1; waited=$((waited + 1))
    done
fi
# An update that stopped after the new app was in place left its data zip in .mc2-update: use it, the player need not find it again.
if [ -z "${MC2_ZIPS_DIR:-}" ]; then
    want=$(sed -n 's/^update=//p' "$engine/PACKAGE.txt" 2>/dev/null)
    for d in "$game"/.mc2-update/*/zips; do
        if [ -n "$want" ] && [ -e "$d/$want.zip" ]; then zips=$d; break; fi
    done
fi
# An update that was interrupted after its files were copied is finished first (install.sh puts each file in place by rename).
if [ -f "$game/.mc2-new/.ready" ]; then   # the state is not settled here: the install loop below may still run; the game settles "applying" after it
    finisher="$game/.mc2-new/install.sh"; [ -f "$finisher" ] || finisher="$engine/install.sh"
    if ! sh "$finisher" --finish --game "$game" >/dev/null 2>&1; then
        echo "launch: the interrupted update could not be finished, so the game was not started." >&2
        exit 1
    fi
fi
while :; do
    text=$(sh "$engine/install.sh" --check --game "$game" --zips "$zips" 2>&1)
    case $? in
        0) break ;;
        3)  choice=$(ask "The game needs its data files once.

$text

Download them from the release page, then choose their folder." "Quit,Choose Folder") || exit 0
            [ "$choice" = "Choose Folder" ] || exit 0
            zips=$(folder) || exit 0
            zips=${zips%/}
            continue ;;
    esac
    choice=$(ask "MechCommander 2 will now be installed or updated in

$game

This takes a few minutes. You get a message when it is done." "Quit,Install") || exit 0
    [ "$choice" = "Install" ] || exit 0
    if ! sh "$engine/install.sh" --game "$game" --zips "$zips" >"$log" 2>&1; then
        ask "The installation failed.

$(tail -n 4 "$log")" "Quit" >/dev/null
        exit 1
    fi
    choice=$(ask "The installation is complete. The first start builds caches and can take a few minutes." "Quit,Play") || exit 0
    [ "$choice" = "Play" ] || exit 0
    break
done
# A dead update (its helper gone, the folder clean) leaves state.txt at "applying": settled here, after the install loop, as run-mc2 does
# (install.sh --finish). Without an update the file is not there and nothing runs; a failed finish does not start a half replaced game.
if [ "$(sed -n 1p "$game/.mc2-update/state.txt" 2>/dev/null)" = applying ]; then
    if ! sh "$engine/install.sh" --finish --game "$game" >/dev/null 2>&1; then
        echo "launch: the interrupted update could not be finished, so the game was not started." >&2
        exit 1
    fi
fi

# The old app that apply_update.sh kept beside this one goes only when this one has run for a minute (it reached its menu); a new
# app that dies at once leaves the old one to go back to. The program replaces this shell by exec, so $$ stays the game's pid.
app=${engine%/Contents/Resources/engine}
prev="$(dirname -- "$app")/.$(basename -- "$app").previous"
me=$$
if [ -d "$prev" ]; then
    ( n=0; while [ "$n" -lt 60 ] && kill -0 "$me" 2>/dev/null; do sleep 1; n=$((n + 1)); done
      ! kill -0 "$me" 2>/dev/null || rm -rf "$prev" ) >/dev/null 2>&1 &
fi
# Program and libraries run from the app, which macOS has approved as a whole; the working folder is the game folder.
cd -- "$game" || exit 1
export DYLD_LIBRARY_PATH="$engine/lib"
export VK_DRIVER_FILES="$engine/vulkan/icd.d/libkosmickrisp_icd.json"
export SDL_VULKAN_LIBRARY="$engine/lib/libvulkan.1.dylib"
exec "$engine/mc2" "$@"

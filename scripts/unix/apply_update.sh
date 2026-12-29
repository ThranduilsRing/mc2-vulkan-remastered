#!/bin/sh
# Installs a downloaded MechCommander 2 update on Linux and macOS. The game starts it from a COPY inside <game>/.mc2-update/<version>/
# and quits; this waits for the game to end, unpacks the package, checks it and runs its install.sh (which keeps the player's files).
#   apply_update.sh --game DIR --package FILE --update FILE --version X.Y.Z --wait-pid N [--app PATH]
# The caller has checked --package and --update against SHA256SUMS.txt (the game does, code/update_check.cpp); this script checks no list,
# only that the package unpacks and holds install.sh and PACKAGE.txt.
# --app (macOS only) is the running "MechCommander 2.app". Writes <game>/.mc2-update/state.txt (ready, applying, done, rolledback or
# failed, then a reason line) and update.log. Never asks for administrator rights. Exit: 0 done, 1 failed or rolled back, 2 wrong use.
set -u
game= package= update= version= pid= app=
while [ $# -gt 0 ]; do
    case $1 in
        --game) game=${2:-}; shift 2 || break ;;
        --package) package=${2:-}; shift 2 || break ;;
        --update) update=${2:-}; shift 2 || break ;;
        --version) version=${2:-}; shift 2 || break ;;
        --wait-pid) pid=${2:-}; shift 2 || break ;;
        --app) app=${2:-}; shift 2 || break ;;
        *) break ;;
    esac
done
usage="usage: apply_update.sh --game DIR --package FILE --update FILE --version X.Y.Z --wait-pid N [--app PATH]"
case $version in ""|*[!0-9.]*) echo "$usage" >&2; exit 2 ;; esac
case $pid in ""|*[!0-9]*) echo "$usage" >&2; exit 2 ;; esac
[ -n "$game" ] && [ -n "$package" ] && [ -n "$update" ] && [ $# -eq 0 ] || { echo "$usage" >&2; exit 2; }
mac=; [ "$(uname -s)" = Darwin ] && mac=1
[ -z "$mac" ] || [ -n "$app" ] || { echo "$usage" >&2; exit 2; }

release_page="https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest"
notify_cmd=${MC2_NOTIFY_SEND:-notify-send}
state_dir="$game/.mc2-update"
work="$state_dir/$version"
log="$state_dir/update.log"
mkdir -p "$state_dir" 2>/dev/null

note() { printf '%s %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >> "$log" 2>/dev/null; return 0; }
final=
state() {   # word, reason: replaced by rename, so a reader sees the old or the new file
    case $1 in done|failed|rolledback) final=1 ;; esac
    { printf '%s\n' "$1"; [ -z "${2:-}" ] || printf '%s\n' "$2"; } > "$state_dir/state.tmp" 2>/dev/null \
        && mv -f "$state_dir/state.tmp" "$state_dir/state.txt" 2>/dev/null
    note "state $1 ${2:-}"
    return 0
}
tell() {
    if [ -n "$mac" ]; then
        osascript - "$1" <<'EOF' >/dev/null 2>&1 || true
on run argv
    display notification (item 1 of argv) with title "MechCommander 2"
end run
EOF
    elif command -v "${notify_cmd%% *}" >/dev/null 2>&1; then
        $notify_cmd "MechCommander 2" "$1" >/dev/null 2>&1 || true
    fi
    printf 'apply_update: %s\n' "$1" >&2
}
open_page() {
    if [ -n "$mac" ]; then open "$release_page" >/dev/null 2>&1 || true
    elif command -v xdg-open >/dev/null 2>&1; then xdg-open "$release_page" >/dev/null 2>&1 &
    fi
    return 0
}
fail() {   # reason
    state failed "$1"
    tell "The update failed: $1"
    exit 1
}
installer=
# The installer is stopped first: it runs in the background, and the game must not find "failed" (and clear the folder) under it.
trap '[ -n "$final" ] || state failed "the update stopped unexpectedly"' EXIT
trap 'if [ -n "$installer" ]; then kill "$installer" 2>/dev/null; wait "$installer" 2>/dev/null; fi; state failed "the update was stopped"; exit 1' INT TERM HUP

# Checks that change nothing.
if ! : > "$state_dir/.write-test" 2>/dev/null; then
    tell "The game folder cannot be written, so the update cannot be installed. Download the new version from the release page."
    open_page
    exit 1
fi
rm -f "$state_dir/.write-test"
note "update $version, game $game, package $package"
[ -f "$package" ] || fail "the package file is missing: download the update again."
[ -f "$update" ] || fail "the update data file is missing: download the update again."
# The file names must carry exactly this version (0.2.2 is not 0.2.21 nor 10.2.2).
named() { printf '%s\n' "${1##*/}" | grep -Eq "(^|[^0-9.])$(printf '%s' "$version" | sed 's/\./\\./g')(\.?[^0-9.]|\$)"; }
named "$update" || fail "the update file is not named for version $version: download the update for this version."
if [ -n "$mac" ]; then
    case $app in
        *.app|*.app/) app=${app%/} ;;
        *) fail "move the app to Applications" ;;
    esac
    case $app in */AppTranslocation/*) fail "move the app to Applications" ;; esac
    appdir=$(dirname -- "$app")
    [ -d "$app" ] && [ -w "$appdir" ] && [ -w "$app" ] || fail "move the app to Applications"
    command -v ditto >/dev/null 2>&1 || fail "the program ditto is missing."
    command -v codesign >/dev/null 2>&1 || fail "the program codesign is missing."
else
    command -v tar >/dev/null 2>&1 || fail "the program tar is missing; install the package tar with your package manager."
fi
command -v unzip >/dev/null 2>&1 || fail "the program unzip is missing; install it with your package manager (the package is called unzip), then update again: $(basename -- "$package")"

# A start of the game waits for this process from here on, also while it waits for the old game to close.
echo "$$" > "$state_dir/helper.pid" 2>/dev/null   # the game settles an "applying" that nobody finished only when this process is gone
# The game must be gone before a file is touched.
waited=0
while kill -0 "$pid" 2>/dev/null; do
    [ "$waited" -lt 120 ] || fail "the game did not close; close it and update again."
    sleep 1; waited=$((waited + 1))
done

state applying
rm -rf "$work/pkg" "$work/zips"
mkdir -p "$work/pkg" "$work/zips" || fail "the working folder cannot be written."
# Say plainly when the disk is full: check the room the unpacked package needs, and also catch an unpack that runs out of space.
if [ -n "$mac" ]; then
    need_kb=$(unzip -l "$package" 2>/dev/null | awk 'END {print $1}')
else
    need_kb=$(LC_ALL=C tar -tzvf "$package" 2>/dev/null | awk '{ for (i = 2; i < NF; i++) if ($(i + 1) ~ /^[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]$/ || $(i + 1) ~ /^(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)$/) { if ($i ~ /^[0-9]+$/) s += $i; break } } END { print s }')
fi
case $need_kb in ''|*[!0-9]*) need_kb= ;; esac
free_kb=$(df -Pk "$work" 2>/dev/null | awk 'NR == 2 {print $4}')
case $free_kb in ''|*[!0-9]*) free_kb= ;; esac
full="the disk is full: the update needs more free space."
[ -z "$need_kb" ] || full="the disk is full: the update needs $(( (need_kb + 1048575) / 1048576 )) MB free."
if [ -n "$need_kb" ] && [ -n "$free_kb" ] && [ "$need_kb" -gt $((free_kb * 1024)) ]; then fail "$full"; fi
if [ -n "$mac" ]; then
    unpack_err=$(ditto -x -k "$package" "$work/pkg" 2>&1) || { printf '%s\n' "$unpack_err" >> "$log" 2>/dev/null; case $unpack_err in *[Nn]o\ space*|*not\ enough\ space*) fail "$full" ;; esac; fail "the package could not be unpacked: download the update again."; }
else
    unpack_err=$(tar -xzf "$package" -C "$work/pkg" 2>&1) || { printf '%s\n' "$unpack_err" >> "$log" 2>/dev/null; case $unpack_err in *[Nn]o\ space*|*not\ enough\ space*) fail "$full" ;; esac; fail "the package could not be unpacked: download the update again."; }
fi
[ -z "$unpack_err" ] || printf '%s\n' "$unpack_err" >> "$log" 2>/dev/null

if [ -n "$mac" ]; then
    newapp=$(find "$work/pkg" -maxdepth 2 -name '*.app' -type d | head -n 1)
    [ -n "$newapp" ] || fail "the package holds no app: download the update again."
    engine="$newapp/Contents/Resources/engine"
else
    engine="$work/pkg"
fi
[ -f "$engine/install.sh" ] && [ -f "$engine/PACKAGE.txt" ] || fail "the package is damaged: download the update again."
[ "$(sed -n 's/^version=//p' "$engine/PACKAGE.txt")" = "$version" ] || fail "the package is not version $version: download the update again."
[ -z "$mac" ] || codesign --verify --deep --strict "$newapp" >> "$log" 2>&1 || fail "the new app failed its signature check: download the update again."

# The data zip is found by the name PACKAGE.txt gives it.
zipname=$(sed -n 's/^update=//p' "$engine/PACKAGE.txt")
[ -n "$zipname" ] || fail "the package is damaged: download the update again."
named "$zipname.zip" || fail "the package asks for $zipname.zip, which is not version $version: download the update again."
ln -s "$update" "$work/zips/$zipname.zip" 2>/dev/null || cp "$update" "$work/zips/$zipname.zip" || fail "the working folder cannot be written."

if [ -n "$mac" ]; then
    # The app comes first: the new one is copied beside the old and checked there, then swapped in. The folder is updated after it,
    # and an app that finds its folder not updated (a stop here) installs it at its next start (launch.sh). The old app is kept
    # as .previous until the new one has been running for a while (launch.sh removes it).
    base=$(basename -- "$app")
    side="$appdir/.$base.new"
    prev="$appdir/.$base.previous"
    rm -rf "$side" "$prev"
    ditto "$newapp" "$side" >> "$log" 2>&1 || { rm -rf "$side"; fail "the new app could not be copied: is there room beside it?"; }
    codesign --verify --deep --strict "$side" >> "$log" 2>&1 || { rm -rf "$side"; fail "the new app failed its signature check: download the update again."; }
    # One exchange of the two names (the new app's launcher asks the system for it) never leaves the name empty; without it, two renames.
    swapper=$(find "$side/Contents/MacOS" -type f -perm -u+x 2>/dev/null | head -n 1)
    if [ -n "$swapper" ] && "$swapper" --exchange "$side" "$app" >> "$log" 2>&1; then mv "$side" "$prev" || true
    else
        trap '' INT TERM HUP
        mv "$app" "$prev" || { rm -rf "$side"; fail "move the app to Applications"; }
        if ! mv "$side" "$app"; then
            mv "$prev" "$app"; rm -rf "$side"
            state rolledback "the old app is back; the new one could not be put in place."
            tell "The update could not be installed; the old version is back."
            exit 1
        fi
        trap 'if [ -n "$installer" ]; then kill "$installer" 2>/dev/null; wait "$installer" 2>/dev/null; fi; state failed "the update was stopped"; exit 1' INT TERM HUP
    fi
fi

# install.sh copies the program and data beside the old ones and puts them in place by rename (mc2 last); a stop leaves a game
# that starts, or one that the next start finishes.
rc=0
# Its pid goes into helper.pid too: it keeps running when only this script is killed, and the game must not settle under it.
sh "$engine/install.sh" --game "$game" --zips "$work/zips" --no-menu >> "$log" 2>&1 &
installer=$!
echo "$installer" >> "$state_dir/helper.pid" 2>/dev/null
wait "$installer" || rc=$?
# A failed step that the finisher then completes is a success: the swap is gone and both stamps are the package's.
if [ "$rc" -ne 0 ] && [ -f "$game/.mc2-new/.ready" ]; then
    if sh "$engine/install.sh" --finish --game "$game" >> "$log" 2>&1 && [ ! -e "$game/.mc2-new/.ready" ] && cmp -s "$engine/PACKAGE.txt" "$game/.mc2-engine" && [ "$(sed -n 1p "$game/.mc2-data" 2>/dev/null)" = "$zipname" ]; then rc=0; note "the finisher completed the update after a failed step"; fi
fi
if [ "$rc" -ne 0 ]; then
    why="$(tail -n 1 "$log" | sed 's/^install: //')"; [ "$rc" -ne 3 ] || why="the update data is missing: download the update again."
    if [ -n "$mac" ] && [ ! -e "$game/.mc2-new/.ready" ] && ! cmp -s "$engine/PACKAGE.txt" "$game/.mc2-engine"; then
        # The folder is still the old one: the old app goes back, so that app and folder belong together.
        if rm -rf "$side.bad"; mv "$app" "$side.bad" && { mv "$prev" "$app" || { mv "$side.bad" "$app"; false; }; }; then rm -rf "$side.bad"; state rolledback "$why"; tell "The update failed; the old version is back."; exit 1; fi
    fi
    fail "$why"
fi

if [ -n "$mac" ]; then
    opened=
    if [ -n "${MC2_GAME_DIR:-}" ]; then open --env "MC2_GAME_DIR=$MC2_GAME_DIR" "$app" >> "$log" 2>&1 && opened=1; fi
    [ -n "$opened" ] || open "$app" >> "$log" 2>&1 || fail "the new app would not open; start it by hand, it finishes the update itself."
else
    [ -x "$game/run-mc2" ] || fail "run-mc2 is missing in the game folder."
    ( cd -- "$game" && if command -v setsid >/dev/null 2>&1; then setsid "$game/run-mc2" >/dev/null 2>&1 < /dev/null & else nohup "$game/run-mc2" >/dev/null 2>&1 < /dev/null & fi )
fi
rm -rf "$work/pkg" "$work/zips"
state done
exit 0

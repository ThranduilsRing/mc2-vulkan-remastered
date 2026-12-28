#!/bin/sh
# Installs a downloaded MechCommander 2 update on Linux and macOS. The game starts it from a COPY inside <game>/.mc2-update/<version>/
# and quits; this waits for the game to end, unpacks the package, checks it and runs its install.sh (which keeps the player's files).
#   apply_update.sh --game DIR --package FILE --update FILE --version X.Y.Z --wait-pid N [--app PATH]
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
state() {   # word, reason: replaced by rename, so a reader sees the old or the new file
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

# The game must be gone before a file is touched.
waited=0
while kill -0 "$pid" 2>/dev/null; do
    [ "$waited" -lt 120 ] || fail "the game did not close; close it and update again."
    sleep 1; waited=$((waited + 1))
done

echo "$$" > "$state_dir/helper.pid" 2>/dev/null   # the game settles an "applying" that nobody finished only when this process is gone
state applying
rm -rf "$work/pkg" "$work/zips"
mkdir -p "$work/pkg" "$work/zips" || fail "the working folder cannot be written."
if [ -n "$mac" ]; then ditto -x -k "$package" "$work/pkg" >> "$log" 2>&1 || fail "the package could not be unpacked: download the update again."
else tar -xzf "$package" -C "$work/pkg" >> "$log" 2>&1 || fail "the package could not be unpacked: download the update again."
fi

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
ln -s "$update" "$work/zips/$zipname.zip" 2>/dev/null || cp "$update" "$work/zips/$zipname.zip" || fail "the working folder cannot be written."

# install.sh copies the program beside the old one and puts it in place by rename (mc2 last); a stop leaves a program that starts.
rc=0
# Its pid goes into helper.pid too: it keeps running when only this script is killed, and the game must not settle under it.
sh "$engine/install.sh" --game "$game" --zips "$work/zips" --no-menu >> "$log" 2>&1 &
installer=$!
echo "$installer" >> "$state_dir/helper.pid" 2>/dev/null
wait "$installer" || rc=$?
if [ "$rc" -ne 0 ]; then
    if [ -f "$game/.mc2-new/.ready" ]; then sh "$engine/install.sh" --finish --game "$game" >> "$log" 2>&1; fi
    if [ "$rc" -eq 3 ]; then fail "the update data is missing: download the update again."; fi
    fail "$(tail -n 1 "$log" | sed 's/^install: //')"
fi

if [ -n "$mac" ]; then
    # The new app is copied beside the old one, checked there, then swapped in by rename; the old one stays until the new one has
    # started once (launch.sh removes it), so a new app that cannot start can be undone.
    base=$(basename -- "$app")
    side="$appdir/.$base.new"
    prev="$appdir/.$base.previous"
    rm -rf "$side" "$prev"
    ditto "$newapp" "$side" >> "$log" 2>&1 || { rm -rf "$side"; fail "the new app could not be copied: is there room beside it?"; }
    codesign --verify --deep --strict "$side" >> "$log" 2>&1 || { rm -rf "$side"; fail "the new app failed its signature check: download the update again."; }
    mv "$app" "$prev" || { rm -rf "$side"; fail "move the app to Applications"; }
    if ! mv "$side" "$app"; then
        mv "$prev" "$app"
        rm -rf "$side"
        state rolledback "the old app is back; the new one could not be put in place."
        tell "The update could not be installed; the old version is back."
        exit 1
    fi
    opened=
    if [ -n "${MC2_GAME_DIR:-}" ]; then open --env "MC2_GAME_DIR=$MC2_GAME_DIR" "$app" >> "$log" 2>&1 && opened=1; fi
    [ -n "$opened" ] || open "$app" >> "$log" 2>&1 && opened=1
    if [ -z "$opened" ]; then
        rm -rf "$side.bad"; mv "$app" "$side.bad" && mv "$prev" "$app" && rm -rf "$side.bad"
        state rolledback "the new app would not open; the old one is back."
        tell "The update could not be started; the old version is back."
        exit 1
    fi
else
    [ -x "$game/run-mc2" ] || fail "run-mc2 is missing in the game folder."
    ( cd -- "$game" && if command -v setsid >/dev/null 2>&1; then setsid "$game/run-mc2" >/dev/null 2>&1 < /dev/null & else nohup "$game/run-mc2" >/dev/null 2>&1 < /dev/null & fi )
fi
rm -rf "$work/pkg" "$work/zips"
state done
exit 0

#!/bin/sh
# Installs a downloaded update on Linux and macOS (1561). The game (1559) starts it from its copy in <game>/.mc2-update/<version>/:
#   apply_update.sh --game DIR --package FILE --update FILE --version X.Y.Z --wait-pid N [--app PATH]
# --package: mc2-linux-x86_64.tar.gz (Linux) or mc2-macos-arm64.zip (Mac); --update: mc2-update-X.Y.Z.zip; --app: the running
# "MechCommander 2.app" (Mac). The package's own install.sh does the installing and keeps the player's files; this script waits for the
# game, unpacks and checks the package, swaps the Mac app and starts the game again. It writes <game>/.mc2-update/state.txt (one word:
# ready, applying, done, rolledback, failed, then a reason line) and update.log. Never asks for administrator rights, never touches a
# quarantine mark or a security setting.
# Exit: 0 done, 1 failed or rolled back, 2 wrong use.
set -u
game= package= update= version= pid= app=
usage() { echo "usage: apply_update.sh --game DIR --package FILE --update FILE --version X.Y.Z --wait-pid N [--app PATH]" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
        --game) [ $# -ge 2 ] || usage; game=$2; shift 2 ;;
        --package) [ $# -ge 2 ] || usage; package=$2; shift 2 ;;
        --update) [ $# -ge 2 ] || usage; update=$2; shift 2 ;;
        --version) [ $# -ge 2 ] || usage; version=$2; shift 2 ;;
        --wait-pid) [ $# -ge 2 ] || usage; pid=$2; shift 2 ;;
        --app) [ $# -ge 2 ] || usage; app=$2; shift 2 ;;
        *) usage ;;
    esac
done
[ -n "$game" ] && [ -n "$package" ] && [ -n "$update" ] && [ -n "$version" ] && [ -n "$pid" ] || usage
case $version in ''|*[!0-9.]*) usage ;; esac
case $pid in ''|*[!0-9]*) usage ;; esac
[ -d "$game" ] || usage
game=$(cd -- "$game" && pwd -P)

system=${MC2_SYSTEM:-$(uname -s)}   # MC2_SYSTEM: tests only
root="$game/.mc2-update"
work="$root/$version"
page="https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases"
notify_cmd=${MC2_NOTIFY_SEND:-notify-send}
mkdir -p "$work" 2>/dev/null || true

log() { printf '%s %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >> "$root/update.log" 2>/dev/null || true; }
state() {
    printf '%s\n%s\n' "$1" "$2" > "$root/state.tmp" 2>/dev/null && mv -f "$root/state.tmp" "$root/state.txt"
    log "state $1: $2"
}
# One short message, as run-mc2 (notify-send) and launch.sh (osascript) give them.
tell() {
    if [ "$system" = Darwin ]; then
        osascript - "$1" <<'EOF' >/dev/null 2>&1 || true
on run argv
    display dialog (item 1 of argv) with title "MechCommander 2" buttons {"OK"} default button 1
end run
EOF
    elif command -v "${notify_cmd%% *}" >/dev/null 2>&1; then
        $notify_cmd "MechCommander 2" "$1" >/dev/null 2>&1 || true
    fi
}
open_page() {
    if [ "$system" = Darwin ]; then open "$page" >/dev/null 2>&1 || true
    elif command -v xdg-open >/dev/null 2>&1; then xdg-open "$page" >/dev/null 2>&1 || true; fi
}
restart() {
    if [ -n "${MC2_RESTART:-}" ]; then $MC2_RESTART; return 0; fi   # tests only
    if [ "$system" = Darwin ]; then
        [ -z "$app" ] || open "$app" >/dev/null 2>&1 || true
    elif [ -x "$game/run-mc2" ]; then
        if command -v setsid >/dev/null 2>&1; then (cd -- "$game" && setsid ./run-mc2 </dev/null >/dev/null 2>&1 &)
        else (cd -- "$game" && nohup ./run-mc2 </dev/null >/dev/null 2>&1 &); fi
    fi
}
# Before the game folder changed: say so, start the game as it was, stop.
refuse() {
    state failed "$1"
    tell "The update was not installed: $1."
    [ -n "${2:-}" ] || restart
    exit 1
}

# 1. Wait for the game to end (its process number; a number that now belongs to another program counts as ended).
is_game() {
    kill -0 "$pid" 2>/dev/null || return 1
    if [ -r "/proc/$pid/exe" ] || [ -L "/proc/$pid/exe" ]; then
        exe=$(readlink "/proc/$pid/exe" 2>/dev/null || true)
        case $exe in ''|*/mc2|*/mc2\ \(deleted\)) return 0 ;; *) return 1 ;; esac
    fi
    comm=$(ps -p "$pid" -o comm= 2>/dev/null || true)
    case $comm in mc2|*/mc2) return 0 ;; '') return 1 ;; *) return 1 ;; esac
}
log "start version $version"
waited=0
while is_game; do
    sleep 1
    waited=$((waited + 1))
    [ "$waited" -ne 60 ] || tell "MechCommander 2 is still running. Close it so the update can go on."
    [ "$waited" -lt 900 ] || refuse "the game was not closed" norestart
done

# Nothing changes when the game folder (or, on the Mac, the app's folder) cannot be written.
probe="$game/.mc2-write-probe"
if ! : > "$probe" 2>/dev/null; then
    open_page
    refuse "the game folder cannot be written"
fi
rm -f "$probe"
if [ "$system" = Darwin ]; then
    [ -n "$app" ] && [ -d "$app" ] || refuse "the running app was not found"
    case $app in */AppTranslocation/*) refuse "move the app to Applications" ;; esac
    parent=$(dirname -- "$app")
    if ! : > "$parent/.mc2-write-probe" 2>/dev/null; then refuse "move the app to Applications"; fi
    rm -f "$parent/.mc2-write-probe"
else
    # 3. Linux: install.sh unpacks the update zip with unzip; a missing unzip is said before anything changes.
    command -v "${MC2_UNZIP:-unzip}" >/dev/null 2>&1 || refuse "the program unzip is missing; install the package unzip with your package manager"
fi

# 1. Unpack the package into the working folder (tar on Linux, ditto on the Mac) and check that it is the wanted version.
rm -rf -- "$work/pkg"
mkdir -p "$work/pkg" || refuse "the game folder cannot be written"
if [ "$system" = Darwin ]; then
    ditto -x -k "$package" "$work/pkg" >>"$root/update.log" 2>&1 || refuse "the package could not be unpacked"
    newapp=$(find "$work/pkg" -maxdepth 2 -type d -name 'MechCommander 2.app' | head -n 1)
    [ -n "$newapp" ] || refuse "the package holds no MechCommander 2.app"
    engine="$newapp/Contents/Resources/engine"
else
    tar -xzf "$package" -C "$work/pkg" >>"$root/update.log" 2>&1 || refuse "the package could not be unpacked"
    engine="$work/pkg"
fi
[ -f "$engine/PACKAGE.txt" ] && [ -f "$engine/install.sh" ] || refuse "the package is damaged"
[ "$(sed -n 's/^version=//p' "$engine/PACKAGE.txt")" = "$version" ] || refuse "the package is not version $version"
[ "$(sed -n 's/^update=//p' "$engine/PACKAGE.txt").zip" = "$(basename -- "$update")" ] || refuse "the update zip does not belong to the package"
[ -f "$update" ] || refuse "the update zip is missing"

state applying "version $version"

# 4. Mac: the new app beside the running one, checked, swapped by rename; the old one stays as "MechCommander 2 (previous).app" until the
# new one has started once (launch.sh removes it).
if [ "$system" = Darwin ]; then
    codesign --verify --deep --strict "$newapp" >>"$root/update.log" 2>&1 || refuse "the new app does not pass its signature check"
    beside="$parent/MechCommander 2 (new).app"
    previous="$parent/MechCommander 2 (previous).app"
    rm -rf -- "$beside" "$previous"
    ditto "$newapp" "$beside" >>"$root/update.log" 2>&1 || { rm -rf -- "$beside"; refuse "the new app could not be put beside the old one"; }
    codesign --verify --deep --strict "$beside" >>"$root/update.log" 2>&1 || { rm -rf -- "$beside"; refuse "the new app does not pass its signature check"; }
    if ! mv -- "$app" "$previous"; then rm -rf -- "$beside"; refuse "the app could not be replaced"; fi
    if ! mv -- "$beside" "$app"; then
        mv -- "$previous" "$app" 2>/dev/null || true
        rm -rf -- "$beside"
        state rolledback "the new app could not be put in place"
        tell "The update was undone. The game is as before."
        restart
        exit 1
    fi
    engine="$app/Contents/Resources/engine"
fi

# 1. The package's install.sh updates the game folder and keeps the player's files (its program swap is safe on its own, see install.sh).
rc=0
sh "$engine/install.sh" --game "$game" --zips "$(dirname -- "$update")" >>"$root/update.log" 2>&1 || rc=$?
rm -rf -- "$work/pkg"
if [ "$rc" -eq 0 ]; then
    state done "updated to $version"
else
    state failed "the installer stopped with error $rc; see .mc2-update/update.log"
    tell "The update did not finish. The game starts as it is; see .mc2-update/update.log."
fi
# 3./4. Start the game again: run-mc2 on Linux, the app on the Mac.
restart
[ "$rc" -eq 0 ]

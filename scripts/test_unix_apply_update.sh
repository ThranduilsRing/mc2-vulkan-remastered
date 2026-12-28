#!/bin/sh
# 1561: install.sh's program swap with a stop after every rename (the old or the new program complete each time, after the next start
# finished it), the player's files unchanged by checksum, and apply_update.sh on Linux: refusals before anything changes, a whole update.
# Packages are folders and a fake unzip, so no network and no real game are needed. Not run here: a real Linux or Mac (see the brief).
set -eu
repo=$(cd -- "$(dirname -- "$0")" && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
code=0
fail() { echo "FAIL $*"; code=1; }

for s in unix/apply_update.sh unix/install.sh macos/launch.sh run-mc2-linux.sh; do sh -n "$repo/$s" || fail "sh -n $s"; done
if command -v shellcheck >/dev/null 2>&1; then
    shellcheck -s sh -S warning "$repo/unix/apply_update.sh" "$repo/unix/install.sh" "$repo/macos/launch.sh" || fail "shellcheck"
fi

package() {   # name update-version mc2-text -> an unpacked package folder like the release tarball
    eng="$work/$1"
    mkdir -p "$eng/lib" "$eng/shaders/vulkan"
    cp "$repo/unix/install.sh" "$repo/unix/apply_update.sh" "$eng/"
    printf 'version=%s\nupdate=mc2-update-%s\n' "$2" "$2" > "$eng/PACKAGE.txt"
    printf '%s\n' "$3" > "$eng/mc2"
    printf '#!/bin/sh\necho started > "$(dirname -- "$0")/.started"\n' > "$eng/run-mc2"
    chmod +x "$eng/mc2" "$eng/run-mc2"
    printf 'crash-%s\n' "$2" > "$eng/crashpad_handler"
    printf 'lib-%s\n' "$2" > "$eng/lib/lib$2.so"
    printf 'spv-%s\n' "$2" > "$eng/shaders/vulkan/a.spv"
    printf 'spv-only-%s\n' "$2" > "$eng/shaders/vulkan/only-$2.spv"
    printf 'factory-%s\n' "$2" > "$eng/system.cfg"
    printf 'factory-%s\n' "$2" > "$eng/hiprefs.cfg"
}
zips() {   # versions... -> the update data "zips" as folders (install.sh accepts both)
    for v in "$@"; do mkdir -p "$work/zips/mc2-update-$v/paks"; printf '%s\n' "$v" > "$work/zips/mc2-update-$v/paks/update-$v.txt"; done
}
sums() { (cd -- "$1" && for f in options.cfg prefs.cfg saves/s1 mods/mypack/x system.cfg; do cksum "$f"; done); }
# old / new / mixed: the whole program of one version, or not
program() {
    g=$1
    if [ "$(cat "$g/mc2")" = exe-0.2.1 ] && [ "$(cat "$g/crashpad_handler")" = crash-0.2.1 ] && [ -f "$g/lib/lib0.2.1.so" ] && [ ! -e "$g/lib/lib0.2.2.so" ] \
        && [ "$(cat "$g/shaders/vulkan/a.spv")" = spv-0.2.1 ] && [ ! -e "$g/shaders/vulkan/only-0.2.2.spv" ]; then echo old
    elif [ "$(cat "$g/mc2")" = exe-0.2.2 ] && [ "$(cat "$g/crashpad_handler")" = crash-0.2.2 ] && [ -f "$g/lib/lib0.2.2.so" ] && [ ! -e "$g/lib/lib0.2.1.so" ] \
        && [ "$(cat "$g/shaders/vulkan/a.spv")" = spv-0.2.2 ] && [ ! -e "$g/shaders/vulkan/only-0.2.1.spv" ] && [ ! -e "$g/.mc2-engine-new" ]; then echo new
    else echo mixed; fi
}

package old 0.2.1 exe-0.2.1
package new 0.2.2 exe-0.2.2
mkdir -p "$work/zips/mc2-base-pt1/paks" "$work/home"
printf 'pak\n' > "$work/zips/mc2-base-pt1/paks/stock.mc2pak"
mkdir -p "$work/zips/mc2-base-pt2/paks"
zips 0.2.1 0.2.2
base="$work/base"
HOME="$work/home" sh "$work/old/install.sh" --game "$base" --zips "$work/zips" --no-menu >/dev/null || fail "first install"
printf 'player options\n' > "$base/options.cfg"
printf 'player prefs\n' > "$base/prefs.cfg"
printf 'edited by player\n' > "$base/system.cfg"
mkdir -p "$base/saves" "$base/mods/mypack"
printf 'save\n' > "$base/saves/s1"
printf 'own mod\n' > "$base/mods/mypack/x"
before=$(sums "$base")
[ "$(program "$base")" = old ] || fail "the first install is not the old program: $(program "$base")"

# A stop after every rename of the swap: the next start (run-mc2 calls install.sh --finish) gives the complete new program.
renames=$(( $(cd -- "$work/new" && find . ! -type d | wc -l) ))
n=1
while [ "$n" -le $((renames + 1)) ]; do
    game="$work/game-$n"
    rm -rf "$game"
    cp -R "$base" "$game"
    rc=0
    HOME="$work/home" MC2_SWAP_STOP_AFTER=$n sh "$work/new/install.sh" --game "$game" --zips "$work/zips" --no-menu >/dev/null 2>&1 || rc=$?
    [ "$rc" -eq 9 ] || [ "$rc" -eq 0 ] || fail "stop $n: exit $rc"
    [ -f "$game/mc2" ] || fail "stop $n: no mc2 at all"
    case $(cat "$game/mc2") in exe-0.2.1|exe-0.2.2) ;; *) fail "stop $n: mc2 is half written" ;; esac
    [ -f "$game/run-mc2" ] || fail "stop $n: no run-mc2 to start the game with"
    if [ -f "$game/.mc2-engine-new/.mc2-swap/complete" ]; then
        installer="$game/install.sh"
        [ ! -f "$game/.mc2-engine-new/install.sh" ] || installer="$game/.mc2-engine-new/install.sh"
        sh "$installer" --finish --game "$game" || fail "stop $n: --finish"
    fi
    [ "$(program "$game")" = new ] || fail "stop $n: after the next start the program is $(program "$game")"
    [ "$(sums "$game")" = "$before" ] || fail "stop $n: a player file changed"
    rm -rf "$game"
    n=$((n + 1))
done

# A copy cut off before the swap began: no complete marker, the old program stays whole and --finish changes nothing.
game="$work/game-copy"
cp -R "$base" "$game"
mkdir -p "$game/.mc2-engine-new/.mc2-swap"
printf 'half\n' > "$game/.mc2-engine-new/mc2"
sh "$work/new/install.sh" --finish --game "$game" || fail "--finish on a cut-off copy"
[ "$(program "$game")" = old ] || fail "a cut-off copy changed the program: $(program "$game")"
HOME="$work/home" sh "$work/new/install.sh" --game "$game" --zips "$work/zips" --no-menu >/dev/null || fail "install after a cut-off copy"
[ "$(program "$game")" = new ] || fail "the install after a cut-off copy: $(program "$game")"
[ "$(sums "$game")" = "$before" ] || fail "a player file changed after a cut-off copy"

# apply_update.sh on Linux, from a tarball and an update "zip" (the fake unzip leaves the data as it is).
if command -v tar >/dev/null 2>&1; then
    mkdir -p "$work/bin"
    printf '#!/bin/sh\nexit 0\n' > "$work/bin/unzip"
    chmod +x "$work/bin/unzip"
    tar -czf "$work/pkg-0.2.2.tar.gz" -C "$work/new" .
    sh -c 'exit 0' &
    gone=$!
    wait "$gone" || true
    run_apply() {   # game version unzip-command
        g=$1
        mkdir -p "$g/.mc2-update/$2"
        cp "$work/pkg-0.2.2.tar.gz" "$g/.mc2-update/$2/mc2-linux-x86_64.tar.gz"
        printf 'zip\n' > "$g/.mc2-update/$2/mc2-update-$2.zip"
        cp "$repo/unix/apply_update.sh" "$g/.mc2-update/$2/apply_update.sh"
        HOME="$work/home" PATH="$work/bin:$PATH" MC2_SYSTEM=Linux MC2_UNZIP=$3 MC2_NOTIFY_SEND=true MC2_RESTART="touch $g/.restarted" \
            sh "$g/.mc2-update/$2/apply_update.sh" --game "$g" --package "$g/.mc2-update/$2/mc2-linux-x86_64.tar.gz" \
            --update "$g/.mc2-update/$2/mc2-update-$2.zip" --version "$2" --wait-pid "$gone" >/dev/null 2>&1
    }
    game="$work/game-apply"
    cp -R "$base" "$game"
    if run_apply "$game" 0.2.2 no-such-unzip; then fail "apply without unzip succeeded"; fi
    [ "$(sed -n 1p "$game/.mc2-update/state.txt")" = failed ] || fail "no failed state without unzip"
    grep -q unzip "$game/.mc2-update/state.txt" || fail "the missing unzip is not named"
    [ "$(program "$game")" = old ] || fail "a missing unzip changed the program"
    if run_apply "$game" 0.2.3 unzip; then fail "a package of another version was installed"; fi
    grep -q "not version 0.2.3" "$game/.mc2-update/state.txt" || fail "the wrong version is not named: $(cat "$game/.mc2-update/state.txt")"
    [ "$(program "$game")" = old ] || fail "a wrong package changed the program"
    rm -f "$game/.restarted"
    run_apply "$game" 0.2.2 unzip || fail "apply_update.sh: $(cat "$game/.mc2-update/state.txt")"
    [ "$(sed -n 1p "$game/.mc2-update/state.txt")" = done ] || fail "no done state"
    [ "$(program "$game")" = new ] || fail "apply_update.sh left the program $(program "$game")"
    [ "$(sums "$game")" = "$before" ] || fail "apply_update.sh changed a player file"
    [ -f "$game/system.cfg.new" ] || fail "the changed system.cfg got no .new beside it"
    [ -f "$game/.restarted" ] || fail "the game was not started again"
    [ -f "$game/apply_update.sh" ] || fail "the package did not bring apply_update.sh"
else
    echo "SKIP apply_update.sh flow: no tar"
fi
[ "$code" -ne 0 ] || echo "PASS test_unix_apply_update"
exit $code

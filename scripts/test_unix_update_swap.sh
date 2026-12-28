#!/bin/sh
# Checks install.sh's program swap and apply_update.sh: a stop after every step of the swap leaves a whole old or new program,
# the next start finishes it, the player's files never change, and a wrong package changes nothing.
set -eu
repo=$(cd -- "$(dirname -- "$0")" && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
for f in unix/install.sh unix/apply_update.sh macos/launch.sh run-mc2-linux.sh; do sh -n "$repo/$f"; done
if command -v shellcheck >/dev/null 2>&1; then shellcheck -S error "$repo/unix/install.sh" "$repo/unix/apply_update.sh" || exit 1; fi
grep -q -- '--finish' "$repo/run-mc2-linux.sh" && grep -q -- '--finish' "$repo/macos/launch.sh" || { echo "FAIL a launcher does not finish an interrupted swap"; exit 1; }
code=0
bad() { echo "FAIL $*"; code=1; }

pkg=$work/pkg
mkdir -p "$pkg/shaders/vulkan" "$pkg/lib"
cp "$repo/unix/install.sh" "$repo/unix/apply_update.sh" "$pkg/"
printf 'version=2.0.0\nupdate=mc2-update-2.0.0\nmc2=x\n' > "$pkg/PACKAGE.txt"
printf '#!/bin/sh\nexit 0\n' > "$pkg/run-mc2"; chmod +x "$pkg/run-mc2"
printf '#!/bin/sh\n# new\n' > "$pkg/mc2"; chmod +x "$pkg/mc2"
printf 'new\n' > "$pkg/shaders/vulkan/a.spv"; printf 'new\n' > "$pkg/lib/libnew.so"; printf 'factory new\n' > "$pkg/system.cfg"
printf 'player new\n' > "$pkg/options.cfg"

mkgame() {   # a 0.2.1 game folder with the player's files
    rm -rf "$1"; mkdir -p "$1/shaders/vulkan" "$1/lib" "$1/paks" "$1/saves" "$1/.mc2-factory"
    : > "$1/paks/stock.mc2pak"; printf 'mc2-update-2.0.0\n' > "$1/.mc2-data"; printf 'version=1.0.0\n' > "$1/.mc2-engine"
    printf '#!/bin/sh\nexit 0\n' > "$1/run-mc2"; chmod +x "$1/run-mc2"; printf '#!/bin/sh\n# old\n' > "$1/mc2"; chmod +x "$1/mc2"
    printf 'old\n' > "$1/shaders/vulkan/a.spv"; printf 'old\n' > "$1/shaders/vulkan/gone.spv"; printf 'old\n' > "$1/lib/libold.so"
    printf 'factory old\n' > "$1/system.cfg"; printf 'factory old\n' > "$1/.mc2-factory/system.cfg"
    printf 'mine\n' > "$1/options.cfg"; printf 'save\n' > "$1/saves/s1.sav"
}
mine() { cat "$1/options.cfg" "$1/saves/s1.sav"; }
whole() {   # old or new program, complete
    case $(tail -n 1 "$1/mc2") in "# old") ;; "# new") ;; *) return 1 ;; esac
    [ -x "$1/mc2" ] && [ -x "$1/run-mc2" ] && [ -f "$1/shaders/vulkan/a.spv" ]
}

# A stop (a failing mv) after N steps of the swap, for every N.
mkdir "$work/bin"
cat > "$work/bin/mv" <<'EOF'
#!/bin/sh
n=$(cat "$STOP_COUNT" 2>/dev/null || echo 0); n=$((n + 1)); echo "$n" > "$STOP_COUNT"
[ "$n" -le "$STOP_AFTER" ] || exit 1
exec /bin/mv "$@"
EOF
chmod +x "$work/bin/mv"
before=$(mkgame "$work/ref"; mine "$work/ref")
n=0; done_clean=
while [ "$n" -le 40 ] && [ -z "$done_clean" ]; do
    g=$work/game; mkgame "$g"; : > "$work/count"
    rc=0
    env PATH="$work/bin:$PATH" STOP_COUNT="$work/count" STOP_AFTER=$n sh "$pkg/install.sh" --game "$g" --no-menu >/dev/null 2>&1 || rc=$?
    whole "$g" || bad "stop $n: the program is not whole"
    [ "$(mine "$g")" = "$before" ] || bad "stop $n: a player file changed"
    if [ "$rc" -eq 0 ]; then done_clean=1
    elif [ -f "$g/.mc2-new/.ready" ]; then   # as run-mc2 does: the staged install.sh, or the one already in place
        f=$g/.mc2-new/install.sh; [ -f "$f" ] || f=$g/install.sh
        sh "$f" --finish --game "$g" || bad "stop $n: finish failed"
    else sh "$pkg/install.sh" --game "$g" --no-menu >/dev/null 2>&1 || bad "stop $n: a new run failed"; fi
    [ "$(tail -n 1 "$g/mc2")" = "# new" ] && [ ! -e "$g/shaders/vulkan/gone.spv" ] && [ ! -e "$g/lib/libold.so" ] && [ -f "$g/lib/libnew.so" ] \
        && [ ! -e "$g/.mc2-new" ] && cmp -s "$pkg/PACKAGE.txt" "$g/.mc2-engine" || bad "stop $n: the update is not complete afterwards"
    [ "$(mine "$g")" = "$before" ] || bad "stop $n: a player file changed afterwards"
    n=$((n + 1))
done
[ -n "$done_clean" ] || bad "the swap never ran to its end"

# apply_update.sh: the whole path, and a wrong package changes nothing.
tar -czf "$work/pkg.tar.gz" -C "$pkg" .
: > "$work/update.zip"
g=$work/game2; mkgame "$g"
sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg.tar.gz" --update "$work/update.zip" --version 2.0.0 --wait-pid 999999 >/dev/null 2>&1 || bad "apply_update failed: $(cat "$g/.mc2-update/state.txt")"
[ "$(sed -n 1p "$g/.mc2-update/state.txt")" = done ] && [ "$(tail -n 1 "$g/mc2")" = "# new" ] || bad "apply_update did not finish"
[ "$(mine "$g")" = "$before" ] || bad "apply_update changed a player file"
[ "$(grep -c '^[0-9][0-9]*$' "$g/.mc2-update/helper.pid" 2>/dev/null)" = 2 ] || bad "helper.pid must name the helper and its install.sh, one pid per line"
g=$work/game3; mkgame "$g"
sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg.tar.gz" --update "$work/update.zip" --version 2.0.1 --wait-pid 999999 >/dev/null 2>&1 && bad "a wrong version was installed"
[ "$(sed -n 1p "$g/.mc2-update/state.txt")" = failed ] && [ "$(tail -n 1 "$g/mc2")" = "# old" ] || bad "a wrong version changed the game or no failed state"
# A stop (SIGTERM) of the helper stops its install.sh too, before "failed" is written.
g=$work/game4; mkgame "$g"; pkg2=$work/pkg2; cp -R "$pkg" "$pkg2"
printf '#!/bin/sh\nexec sleep 30\n' > "$pkg2/install.sh"; tar -czf "$work/pkg2.tar.gz" -C "$pkg2" .
sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg2.tar.gz" --update "$work/update.zip" --version 2.0.0 --wait-pid 999999 >/dev/null 2>&1 &
helper=$!; n=0
while [ "$(grep -c '^[0-9]' "$g/.mc2-update/helper.pid" 2>/dev/null || echo 0)" -lt 2 ] && [ $n -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
inst=$(sed -n 2p "$g/.mc2-update/helper.pid" 2>/dev/null); kill -TERM "$helper"; wait "$helper" 2>/dev/null || true
case $inst in ""|*[!0-9]*) bad "the stop test never saw the installer start" ;; *) ! kill -0 "$inst" 2>/dev/null || { kill "$inst" 2>/dev/null; bad "a stopped helper left its install.sh running"; } ;; esac
[ "$(sed -n 1p "$g/.mc2-update/state.txt")" = failed ] || bad "a stopped helper left no failed state"
exit $code

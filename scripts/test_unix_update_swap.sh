#!/bin/sh
# Checks install.sh's swap of program and data (a real zip is unpacked) and apply_update.sh: a stop after every step leaves a whole old
# or new game, the next start finishes it, two finishers at once lose nothing, a bad list or a linked lib deletes nothing, the player's
# files never change, a wrong package changes nothing, and the Mac app is swapped before the folder.
set -eu
repo=$(cd -- "$(dirname -- "$0")" && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
for f in unix/install.sh unix/apply_update.sh macos/launch.sh run-mc2-linux.sh run-mc2-macos.sh; do sh -n "$repo/$f"; done
if command -v shellcheck >/dev/null 2>&1; then shellcheck -S error "$repo/unix/install.sh" "$repo/unix/apply_update.sh" || exit 1; fi
grep -q -- '--finish' "$repo/run-mc2-linux.sh" && grep -q -- '--finish' "$repo/macos/launch.sh" && grep -q -- '--finish' "$repo/run-mc2-macos.sh" || { echo "FAIL a launcher does not finish an interrupted swap"; exit 1; }
code=0
bad() { echo "FAIL $*"; code=1; }
# On a Mac the Linux cases must see Linux: a uname stub first on PATH (the Mac cases below put their own Darwin stub before it).
if [ "$(uname -s)" = Darwin ]; then mkdir "$work/lx"; printf '#!/bin/sh\necho Linux\n' > "$work/lx/uname"; chmod +x "$work/lx/uname"; PATH=$work/lx:$PATH; export PATH; fi

pkg=$work/pkg
mkdir -p "$pkg/shaders/vulkan" "$pkg/lib"
cp "$repo/unix/install.sh" "$repo/unix/apply_update.sh" "$pkg/"
printf 'version=2.0.0\nupdate=mc2-update-2.0.0\nmc2=x\n' > "$pkg/PACKAGE.txt"
printf '#!/bin/sh\nexit 0\n' > "$pkg/run-mc2"; chmod +x "$pkg/run-mc2"
printf '#!/bin/sh\n# new\n' > "$pkg/mc2"; chmod +x "$pkg/mc2"
printf 'new\n' > "$pkg/shaders/vulkan/a.spv"; printf 'new\n' > "$pkg/lib/libnew.so"; printf 'factory new\n' > "$pkg/system.cfg"
printf 'player new\n' > "$pkg/options.cfg"
# the data zip: x.txt and the pak are new, bad.txt lies outside the four folders and must stay out
mkdir -p "$work/z/data" "$work/z/paks" "$work/zips"; printf 'new\n' > "$work/z/data/x.txt"; printf 'new\n' > "$work/z/paks/new.mc2pak"; printf 'x\n' > "$work/z/paks/extras.mc2pak"; : > "$work/z/bad.txt"
zipf=$work/zips/mc2-update-2.0.0.zip
( cd "$work/z" && { zip -qr "$zipf" . 2>/dev/null || python3 -m zipfile -c "$zipf" data paks bad.txt 2>/dev/null || python -m zipfile -c "$zipf" data paks bad.txt; } ) || { echo "FAIL no zip or python to make a data zip"; exit 1; }
n=0; while [ $n -lt 6 ]; do printf 'new\n' > "$pkg/shaders/vulkan/s$n.spv"; n=$((n + 1)); done

mkgame() {   # a 0.2.1 game folder with the player's files
    rm -rf "$1"; mkdir -p "$1/shaders/vulkan" "$1/lib" "$1/paks" "$1/saves" "$1/.mc2-factory"
    : > "$1/paks/stock.mc2pak"; : > "$1/paks/loose.mc2pak"; : > "$1/paks/sound.mc2pak"; printf 'x\n' > "$1/paks/extras.mc2pak"; printf 'mc2-update-1.0.0\n' > "$1/.mc2-data"; mkdir "$1/data"; printf 'old\n' > "$1/data/x.txt"; printf 'version=1.0.0\n' > "$1/.mc2-engine"
    printf '#!/bin/sh\nexit 0\n' > "$1/run-mc2"; chmod +x "$1/run-mc2"; printf '#!/bin/sh\n# old\n' > "$1/mc2"; chmod +x "$1/mc2"
    printf 'old\n' > "$1/shaders/vulkan/a.spv"; printf 'old\n' > "$1/shaders/vulkan/gone.spv"; printf 'old\n' > "$1/lib/libold.so"
    printf 'factory old\n' > "$1/system.cfg"; printf 'factory old\n' > "$1/.mc2-factory/system.cfg"
    printf 'mine\n' > "$1/options.cfg"; printf 'save\n' > "$1/saves/s1.sav"
}
mine() { cat "$1/options.cfg" "$1/saves/s1.sav"; }
whole() {   # old or new program, complete
    case $(tail -n 1 "$1/mc2") in "# old") ;; "# new") ;; *) return 1 ;; esac
    [ -x "$1/mc2" ] && [ -x "$1/run-mc2" ] && [ -f "$1/shaders/vulkan/a.spv" ] || return 1
    # data and program of one generation, unless a swap is pending (the next start finishes it)
    [ -f "$1/.mc2-new/.ready" ] || { { [ "$(tail -n 1 "$1/mc2")" = "# new" ] && [ -f "$1/paks/new.mc2pak" ]; } || { [ "$(tail -n 1 "$1/mc2")" = "# old" ] && [ ! -e "$1/paks/new.mc2pak" ]; }; }
}
tree() { (cd "$1" && find . -type f | LC_ALL=C sort | while read -r f; do cksum "$f"; done); }   # a whole folder by hash

# the Mac start script refuses to start a mixed folder when finishing the interrupted update fails
mg=$work/mstart; mkgame "$mg"; cp "$repo/run-mc2-macos.sh" "$mg/run-mc2"
printf '#!/bin/sh\ntouch started\n' > "$mg/mc2"; chmod +x "$mg/mc2"
mkdir -p "$mg/.mc2-new"; printf '#!/bin/sh\nexit 1\n' > "$mg/.mc2-new/install.sh"; : > "$mg/.mc2-new/.ready"
rc=0; sh "$mg/run-mc2" >/dev/null 2>"$work/mstart.err" || rc=$?
[ "$rc" = 1 ] && [ -s "$work/mstart.err" ] && [ ! -e "$mg/started" ] || bad "mac start did not refuse a failed finish"

# a start while the update helper lives waits for it, whatever the files say, and never finishes under it; a dead or stranger pid leaves no wait
stand() {   # a living stand-in for the helper: its command line names $3 (apply_update.sh by default)
    printf '#!/bin/sh\nsleep %s\n' "$2" > "$1/${3:-apply_update.sh}"; ( trap - EXIT; exec sh "$1/${3:-apply_update.sh}" ) >/dev/null 2>&1 & stand_pid=$!   # no copy of the test's cleanup trap in the stand-in
}
for s in run-mc2-macos.sh run-mc2-linux.sh launch; do
    wg=$work/wait-$s; mkgame "$wg"; mkdir -p "$wg/.mc2-new" "$wg/.mc2-update"; echo applying > "$wg/.mc2-update/state.txt"
    printf '#!/bin/sh\ntouch started\n' > "$wg/mc2"; chmod +x "$wg/mc2"; printf '#!/bin/sh\ntouch finished\n' > "$wg/.mc2-new/install.sh"
    case $s in launch) cp "$repo/macos/launch.sh" "$wg/run-mc2" ;; *) cp "$repo/$s" "$wg/run-mc2" ;; esac
    mkdir -p "$wg/lib"; for so in avcodec.so.63 avformat.so.63 avutil.so.61 swresample.so.7 swscale.so.10; do echo x > "$wg/lib/lib$so"; done   # the Linux start asks for them
    go() { MC2_GAME_DIR=$wg MC2_LDD=true MC2_UPDATE_WAIT=$1 sh "$wg/run-mc2" >/dev/null 2>"$work/wait.err"; }
    mkdir -p "$work/scr"; stand "$work/scr" 30; echo "$stand_pid" > "$wg/.mc2-update/helper.pid"
    rc=0; go 2 || rc=$?   # no .ready yet (the helper still unpacks): the start still waits and stops
    [ "$rc" = 1 ] && [ -s "$work/wait.err" ] && [ ! -e "$wg/started" ] && [ ! -e "$wg/finished" ] || bad "$s: a living helper did not stop the start"
    : > "$wg/.mc2-new/.ready"; stand "$work/scr" 2; echo "$stand_pid" > "$wg/.mc2-update/helper.pid"
    if [ "$s" != launch ]; then   # the helper ends while the start waits: then the swap is finished and the game starts
        rc=0; go 20 || rc=$?
        [ "$rc" = 0 ] && [ -e "$wg/started" ] && [ -e "$wg/finished" ] || bad "$s: the start did not wait for the helper to end"
    fi
    kill "$stand_pid" 2>/dev/null || true
    # a pid that is no update script (a stranger that got the old pid) and a helper.pid over a day old leave no wait
    rm -f "$wg/started" "$wg/finished"; : > "$wg/.mc2-new/.ready"; stand "$work/scr" 30 stranger.sh; other=$stand_pid; echo "$other" > "$wg/.mc2-update/helper.pid"
    stand "$work/scr" 30; old=$stand_pid; ps -o args= -p $$ > "$work/ps.out" 2>/dev/null || true; [ -s "$work/ps.out" ] || continue   # the stranger rows need a ps that prints the command line
    if [ "$s" != launch ]; then rc=0; go 2 || rc=$?; [ "$rc" = 0 ] && [ -e "$wg/finished" ] || bad "$s: a stranger's pid made the start wait"; fi
    echo "$old" > "$wg/.mc2-update/helper.pid"; touch -t 200001010000 "$wg/.mc2-update/helper.pid"; : > "$wg/.mc2-new/.ready"; rm -f "$wg/finished"
    if [ "$s" != launch ]; then rc=0; go 2 || rc=$?; [ "$rc" = 0 ] && [ -e "$wg/finished" ] || bad "$s: an old helper.pid made the start wait"; fi
    kill "$other" "$old" 2>/dev/null || true
done

# Mac start: a dead update leaves state.txt at applying, launch.sh settles it (install.sh --finish) after its install loop; no update, no finish;
# a failed finish refuses the start; a start that waits longer than 5 s says so in a note
lm=$work/lm; mkdir -p "$lm/engine" "$lm/game/.mc2-update" "$lm/bin"; cp "$repo/macos/launch.sh" "$lm/launch"
printf '#!/bin/sh\ntouch "%s/started"\n' "$lm" > "$lm/engine/mc2"; chmod +x "$lm/engine/mc2"
printf '#!/bin/sh\ncase $1 in --finish) echo x >> "%s/finish.log"; exit "${FINRC:-0}" ;; *) exit 0 ;; esac\n' "$lm" > "$lm/engine/install.sh"
printf '#!/bin/sh\necho "$*" >> "%s/osa.log"\n' "$lm" > "$lm/bin/osascript"; chmod +x "$lm/bin/osascript"
lgo() { rm -f "$lm/started" "$lm/finish.log"; MC2_GAME_DIR=$lm/game MC2_ZIPS_DIR=$work/zips PATH=$lm/bin:$PATH "$@" sh "$lm/launch" >/dev/null 2>&1; }
lgo env; [ -e "$lm/started" ] && [ ! -e "$lm/finish.log" ] || bad "launch.sh: a start without an update ran a finish"
echo applying > "$lm/game/.mc2-update/state.txt"
lgo env; [ -e "$lm/started" ] && [ -s "$lm/finish.log" ] || bad "launch.sh: a dead update's applying was not settled"
lgo env FINRC=1 || true; [ ! -e "$lm/started" ] || bad "launch.sh: a failed finish still started the game"
stand "$work/scr" 30; echo "$stand_pid" > "$lm/game/.mc2-update/helper.pid"; rm -f "$lm/osa.log"
lgo env MC2_UPDATE_WAIT=7 || true; kill "$stand_pid" 2>/dev/null || true
[ ! -e "$lm/started" ] && [ "$(grep -c "still running" "$lm/osa.log" 2>/dev/null || true)" -ge 2 ] || bad "launch.sh: a wait over 5 s and the limit gave no note"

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
    env PATH="$work/bin:$PATH" STOP_COUNT="$work/count" STOP_AFTER=$n sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 || rc=$?
    whole "$g" || bad "stop $n: the program is not whole"
    [ "$(mine "$g")" = "$before" ] || bad "stop $n: a player file changed"
    if [ "$rc" -eq 0 ]; then done_clean=1
    elif [ -f "$g/.mc2-new/.ready" ]; then   # as run-mc2 does: the staged install.sh, or the one already in place
        f=$g/.mc2-new/install.sh; [ -f "$f" ] || f=$g/install.sh
        sh "$f" --finish --game "$g" || bad "stop $n: finish failed"
    else sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 || bad "stop $n: a new run failed"; fi
    [ "$(tail -n 1 "$g/mc2")" = "# new" ] && [ ! -e "$g/shaders/vulkan/gone.spv" ] && [ ! -e "$g/lib/libold.so" ] && [ -f "$g/lib/libnew.so" ] \
        && [ ! -e "$g/.mc2-new" ] && cmp -s "$pkg/PACKAGE.txt" "$g/.mc2-engine" && [ "$(cat "$g/data/x.txt")" = new ] && [ ! -e "$g/bad.txt" ] && [ "$(sed -n 1p "$g/.mc2-data")" = mc2-update-2.0.0 ] || bad "stop $n: the update is not complete afterwards"
    [ "$(mine "$g")" = "$before" ] || bad "stop $n: a player file changed afterwards"
    n=$((n + 1))
done
[ -n "$done_clean" ] || bad "the swap never ran to its end"

# apply_update.sh: the whole path, and a wrong package changes nothing.
tar -czf "$work/pkg.tar.gz" -C "$pkg" .
g=$work/game2; mkgame "$g"
sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg.tar.gz" --update "$zipf" --version 2.0.0 --wait-pid 999999 >/dev/null 2>&1 || bad "apply_update failed: $(cat "$g/.mc2-update/state.txt")"
[ "$(sed -n 1p "$g/.mc2-update/state.txt")" = done ] && [ "$(tail -n 1 "$g/mc2")" = "# new" ] || bad "apply_update did not finish"
[ "$(mine "$g")" = "$before" ] || bad "apply_update changed a player file"
[ "$(grep -c '^[0-9][0-9]*$' "$g/.mc2-update/helper.pid" 2>/dev/null)" = 2 ] || bad "helper.pid must name the helper and its install.sh, one pid per line"
g=$work/game3; mkgame "$g"
sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg.tar.gz" --update "$zipf" --version 2.0.1 --wait-pid 999999 >/dev/null 2>&1 && bad "a wrong version was installed"
[ "$(sed -n 1p "$g/.mc2-update/state.txt")" = failed ] && [ "$(tail -n 1 "$g/mc2")" = "# old" ] || bad "a wrong version changed the game or no failed state"
# A stop (SIGTERM) of the helper stops its install.sh too, before "failed" is written.
g=$work/game4; mkgame "$g"; pkg2=$work/pkg2; cp -R "$pkg" "$pkg2"
printf '#!/bin/sh\nexec sleep 30\n' > "$pkg2/install.sh"; tar -czf "$work/pkg2.tar.gz" -C "$pkg2" .
sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg2.tar.gz" --update "$zipf" --version 2.0.0 --wait-pid 999999 >/dev/null 2>&1 &
helper=$!; n=0
while [ "$(grep -c '^[0-9]' "$g/.mc2-update/helper.pid" 2>/dev/null || echo 0)" -lt 2 ] && [ $n -lt 100 ]; do sleep 0.1; n=$((n + 1)); done
inst=$(sed -n 2p "$g/.mc2-update/helper.pid" 2>/dev/null); kill -TERM "$helper"; wait "$helper" 2>/dev/null || true
case $inst in ""|*[!0-9]*) bad "the stop test never saw the installer start" ;; *) ! kill -0 "$inst" 2>/dev/null || { kill "$inst" 2>/dev/null; bad "a stopped helper left its install.sh running"; } ;; esac
[ "$(sed -n 1p "$g/.mc2-update/state.txt")" = failed ] || bad "a stopped helper left no failed state"
# A pending swap (stopped after one file) for the cases below; the staged install.sh finishes it, as run-mc2 does.
bigpkg=$work/bigpkg; cp -R "$pkg" "$bigpkg"; n=0; while [ $n -lt 150 ]; do printf 'new\n' > "$bigpkg/shaders/vulkan/b$n.spv"; n=$((n + 1)); done
pend=$work/pend; mkgame "$pend"; printf 'old\n' > "$pend/shaders/vulkan/b0.spv"; : > "$work/count"
env PATH="$work/bin:$PATH" STOP_COUNT="$work/count" STOP_AFTER=4 sh "$bigpkg/install.sh" --game "$pend" --zips "$work/zips" --no-menu >/dev/null 2>&1 || true
[ -f "$pend/.mc2-new/.ready" ] || bad "no pending swap to test with"
cp -R "$pend" "$work/one"; sh "$work/one/.mc2-new/install.sh" --finish --game "$work/one"; ref=$(tree "$work/one")
[ "$(ls "$work/one/shaders/vulkan" | grep -c '^b')" = 150 ] || bad "a lone finisher lost shaders"
# state.txt "applying" after the launcher finished the swap: done; a live helper: untouched; a killed unpacking (nothing pending): failed
stand "$work/scr" 30; hp=$stand_pid; rm -rf "$work/st"; cp -R "$pend" "$work/st"; mkdir -p "$work/st/.mc2-update/2.0.0"; echo applying > "$work/st/.mc2-update/state.txt"; echo "$hp" > "$work/st/.mc2-update/helper.pid"
cp -R "$work/st" "$work/st2"; sh "$work/st/.mc2-new/install.sh" --finish --game "$work/st"
[ "$(cat "$work/st/.mc2-update/state.txt")" = applying ] || bad "a live helper's applying was settled"
kill "$hp" 2>/dev/null || true
rm -f "$work/st2/.mc2-update/helper.pid"; sh "$work/st2/.mc2-new/install.sh" --finish --game "$work/st2"
[ "$(cat "$work/st2/.mc2-update/state.txt")" = done ] || bad "a finished swap left state.txt at applying"
g=$work/st3; mkgame "$g"; mkdir -p "$g/.mc2-update"; echo applying > "$g/.mc2-update/state.txt"; sh "$pkg/install.sh" --finish --game "$g"
[ "$(sed -n 1p "$g/.mc2-update/state.txt")" = failed ] || bad "a killed unpacking left state.txt at applying"
# a killed unpacking's partial .mc2-new without .ready is removed by the next update or start when no helper is alive
g=$work/stale; mkgame "$g"; mkdir -p "$g/.mc2-new/data"; : > "$g/.mc2-new/data/part"; echo "$$" > "$g/.mc2-new/.owner"
sh "$pkg/install.sh" --check --game "$g" >/dev/null 2>&1 || true; [ -d "$g/.mc2-new" ] || bad "a live unpacking's .mc2-new was removed"
echo 999999 > "$g/.mc2-new/.owner"
sh "$pkg/install.sh" --check --game "$g" >/dev/null 2>&1 || true; [ ! -e "$g/.mc2-new" ] || bad "a killed unpacking's partial .mc2-new stayed"
i=0; while [ $i -lt 25 ]; do   # two finishers started together, as two starts of the game do
    rm -rf "$work/two"; cp -R "$pend" "$work/two"
    sh "$work/two/.mc2-new/install.sh" --finish --game "$work/two" & p1=$!; sh "$work/two/.mc2-new/install.sh" --finish --game "$work/two" & p2=$!
    wait "$p1" "$p2" || true
    [ "$(tree "$work/two")" = "$ref" ] || { bad "two finishers: try $i left another folder than one finisher"; break; }
    i=$((i + 1))
done
# a lock of a dead owner is taken over
rm -rf "$work/two"; cp -R "$pend" "$work/two"; mkdir "$work/two/.mc2-swap.lock"; echo 999999 > "$work/two/.mc2-swap.lock/pid"
sh "$work/two/.mc2-new/install.sh" --finish --game "$work/two" >/dev/null 2>&1; [ "$(tree "$work/two")" = "$ref" ] || bad "a dead owner's lock was not taken over"
# a list that is empty or lacks .mc2-engine is refused and nothing is deleted
for l in "" "mc2"; do
    g=$work/emp; mkgame "$g"; mkdir "$g/.mc2-new"; printf '%s' "$l" > "$g/.mc2-new/.list"; : > "$g/.mc2-new/.ready"
    sh "$pkg/install.sh" --finish --game "$g" >/dev/null 2>&1 && bad "list '$l' was accepted"
    [ "$(tree "$g" | grep -c 'spv\|libold')" = 3 ] && [ "$(tail -n 1 "$g/mc2")" = "# old" ] || bad "list '$l' deleted or changed files"
done
# lib as a link to a folder outside: nothing is written or deleted there
g=$work/lnk; mkgame "$g"; mkdir "$work/outside"; printf 'keep\n' > "$work/outside/libkeep.so"; rm -rf "$g/lib"; ln -s "$work/outside" "$g/lib"
if [ -L "$g/lib" ]; then
    sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 && bad "a linked lib was accepted"
    [ "$(cat "$work/outside/libkeep.so")" = keep ] && [ ! -e "$work/outside/libnew.so" ] || bad "a linked lib was written or deleted through"
fi
# a data-only swap (the program is current) prunes no shader or library
g=$work/donly; mkgame "$g"; cp "$pkg/PACKAGE.txt" "$g/.mc2-engine"
sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 || bad "a data-only update failed"
[ -f "$g/paks/new.mc2pak" ] && [ -f "$g/shaders/vulkan/gone.spv" ] && [ -f "$g/shaders/vulkan/a.spv" ] && [ -f "$g/lib/libold.so" ] || bad "a data-only swap pruned shaders or libraries"
# a first install an older installer left unfinished (.mc2-base-unfinished) is not taken for a whole one
g=$work/unfin; mkgame "$g"; : > "$g/.mc2-base-unfinished"
sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 && bad "an unfinished base install was accepted"
[ "$(sed -n 1p "$g/.mc2-data")" = mc2-update-1.0.0 ] && [ -f "$g/.mc2-base-unfinished" ] || bad "an unfinished base install was stamped as whole"
# the update file must carry exactly the version
cp "$zipf" "$work/mc2-update-2.0.01.zip"; g=$work/game5; mkgame "$g"
sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg.tar.gz" --update "$work/mc2-update-2.0.01.zip" --version 2.0.0 --wait-pid 999999 >/dev/null 2>&1 && bad "a wrongly named update file was accepted"
# Mac (tools stubbed): the new app is copied and swapped in before the folder; a failure leaves app and folder old together
ms=$work/macstub; mkdir "$ms"; printf '#!/bin/sh\necho Darwin\n' > "$ms/uname"; printf '#!/bin/sh\nexit 0\n' > "$ms/codesign"; cp "$ms/codesign" "$ms/open"; cp "$ms/codesign" "$ms/osascript"
printf '#!/bin/sh\n[ "$1" = -x ] && exec tar -xzf "$3" -C "$4"\n[ -z "$DITTO_FAIL" ] || exit 1\nexec cp -R "$1" "$2"\n' > "$ms/ditto"; chmod +x "$ms"/*
mkapp() { rm -rf "$work/mp"; mkdir -p "$work/mp/M.app/Contents/MacOS" "$work/mp/M.app/Contents/Resources"; cp -R "$pkg" "$work/mp/M.app/Contents/Resources/engine"
          printf '#!/bin/sh\nexit 1\n' > "$work/mp/M.app/Contents/MacOS/launcher"; chmod +x "$work/mp/M.app/Contents/MacOS/launcher"
          [ -z "${1:-}" ] || printf '#!/bin/sh\necho "install: boom" >&2\nexit 1\n' > "$work/mp/M.app/Contents/Resources/engine/install.sh"
          tar -czf "$work/mac.tar.gz" -C "$work/mp" .; rm -rf "$work/apps"; mkdir -p "$work/apps/M.app"; : > "$work/apps/M.app/old.txt"; }
mrun() { env PATH="$ms:$PATH" DITTO_FAIL=$2 sh "$pkg/apply_update.sh" --game "$1" --package "$work/mac.tar.gz" --update "$zipf" --version 2.0.0 --wait-pid 999999 --app "$work/apps/M.app" >/dev/null 2>&1; }
oldboth() { [ -f "$work/apps/M.app/old.txt" ] && [ "$(tail -n 1 "$g/mc2")" = "# old" ] && [ ! -e "$g/paks/new.mc2pak" ]; }
g=$work/mac1; mkgame "$g"; mkapp; mrun "$g" 1 && bad "mac: a failed app copy was accepted"; oldboth || bad "mac: a failed app copy changed the folder or the app"
g=$work/mac2; mkgame "$g"; mkapp boom; mrun "$g" "" && bad "mac: a failed folder update was accepted"; oldboth || bad "mac: a failed folder update left the new app with the old folder"
[ "$(sed -n 1p "$g/.mc2-update/state.txt")" = rolledback ] || bad "mac: no rolledback state"
g=$work/mac3; mkgame "$g"; mkapp; mrun "$g" "" || bad "mac: the update failed: $(cat "$g/.mc2-update/state.txt")"
[ ! -e "$work/apps/M.app/old.txt" ] && [ -d "$work/apps/.M.app.previous" ] && [ "$(tail -n 1 "$g/mc2")" = "# new" ] && [ -f "$g/paks/new.mc2pak" ] || bad "mac: app or folder not new, or the old app not kept"
# A full disk while unpacking says so and leaves the old game: too little free space, and tar itself reporting no space.
realtar=$(command -v tar); mkdir -p "$work/fullbin"
printf '#!/bin/sh\necho "Filesystem 1024-blocks Used Available Capacity Mounted on"\necho "x 100 99 1 99%% /"\n' > "$work/fullbin/df"; chmod +x "$work/fullbin/df"
g=$work/full1; mkgame "$g"
env PATH="$work/fullbin:$PATH" sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg.tar.gz" --update "$zipf" --version 2.0.0 --wait-pid 999999 >/dev/null 2>&1 && bad "a full disk was accepted"
grep -q 'disk is full' "$g/.mc2-update/state.txt" && grep -Eq 'needs [0-9]+ MB' "$g/.mc2-update/state.txt" && [ "$(tail -n 1 "$g/mc2")" = "# old" ] || bad "full disk check: $(cat "$g/.mc2-update/state.txt")"
printf '#!/bin/sh\ncase "$1" in -x*) echo "tar: No space left on device" >&2; exit 2;; esac\nexec "%s" "$@"\n' "$realtar" > "$work/fullbin/tar"; chmod +x "$work/fullbin/tar"
printf '#!/bin/sh\necho "Filesystem 1024-blocks Used Available Capacity Mounted on"\necho "x 100 0 99999999 0%% /"\n' > "$work/fullbin/df"
g=$work/full2; mkgame "$g"
env PATH="$work/fullbin:$PATH" sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg.tar.gz" --update "$zipf" --version 2.0.0 --wait-pid 999999 >/dev/null 2>&1 && bad "tar out of space was accepted"
grep -q 'disk is full' "$g/.mc2-update/state.txt" && [ "$(tail -n 1 "$g/mc2")" = "# old" ] || bad "tar out of space: $(cat "$g/.mc2-update/state.txt")"
# 1731 begin
# a staged file that is missing counts as installed only when the installed file is the recorded one
g=$work/miss; rm -rf "$g"; cp -R "$pend" "$g"; rm -f "$g/.mc2-new/mc2"
sh "$g/.mc2-new/install.sh" --finish --game "$g" >/dev/null 2>&1 && bad "a missing staged mc2 was accepted as installed"
[ "$(tail -n 1 "$g/mc2")" = "# old" ] && [ -f "$g/.mc2-new/.ready" ] && [ "$(sed -n 's/^version=//p' "$g/.mc2-engine")" = 1.0.0 ] || bad "a missing staged mc2 let the swap go on or deleted the staging"
# a swap list that cannot be read keeps .ready and the staged files, twice over
g=$work/nolist; rm -rf "$g"; cp -R "$pend" "$g"; rm -f "$g/.mc2-new/.list"; mkdir "$g/.mc2-new/.list"
for t in 1 2; do sh "$g/.mc2-new/install.sh" --finish --game "$g" >/dev/null 2>&1 && bad "an unreadable list was accepted ($t)"; done
[ -f "$g/.mc2-new/.ready" ] && [ -f "$g/.mc2-new/mc2" ] && [ "$(tail -n 1 "$g/mc2")" = "# old" ] || bad "an unreadable list cost the staged files or .ready"
# a second installation into the same folder leaves the first one's staging alone; a dead owner's lock is taken over
g=$work/twice; mkgame "$g"; mkdir -p "$g/.mc2-new/data" "$g/.mc2-install.lock"; : > "$g/.mc2-new/data/part"
mkdir -p "$work/scr"; stand "$work/scr" 30; echo "$stand_pid" > "$g/.mc2-new/.owner"; echo "$stand_pid" > "$g/.mc2-install.lock/pid"
sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 && bad "a second installation ran under a live one"
[ -f "$g/.mc2-new/data/part" ] && [ "$(tail -n 1 "$g/mc2")" = "# old" ] || bad "a second installation deleted the first one's staging"
kill "$stand_pid" 2>/dev/null || true
echo 999999 > "$g/.mc2-new/.owner"; echo 999999 > "$g/.mc2-install.lock/pid"
sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 || bad "the dead owner's lock blocked the installation"
[ "$(tail -n 1 "$g/mc2")" = "# new" ] && [ ! -e "$g/.mc2-install.lock" ] || bad "the installation did not finish or left its lock"
# bundled mods: an unchanged one is replaced, a changed one stays with the new beside it, one without a record is replaced and the old kept beside it
sha() { printf '%s\n' "$1" | { sha256sum 2>/dev/null || shasum -a 256; } | awk '{print $1}'; }
modpkg=$work/modpkg; cp -R "$pkg" "$modpkg"; mkdir -p "$modpkg/mods/magic"
for m in a b c; do printf 'new-%s\n' $m > "$modpkg/mods/magic/$m.fit"; done
g=$work/mods; mkgame "$g"; mkdir -p "$g/mods/magic" "$g/mods/mine"; printf 'own\n' > "$g/mods/mine/x.fit"
printf 'mine-a\n' > "$g/mods/magic/a.fit"; printf 'old-b\n' > "$g/mods/magic/b.fit"; printf 'mine-c\n' > "$g/mods/magic/c.fit"
printf 'sidecar-a\n' > "$g/mods/magic/a.fit.old"; printf 'sidecar-c\n' > "$g/mods/magic/c.fit.new"   # the player's own files at the sidecar names
printf '%s  mods/magic/b.fit\n%s  mods/magic/c.fit\n' "$(sha old-b)" "$(sha old-c)" > "$g/.mc2-mods.sha"
sh "$modpkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 || bad "an update with bundled mods failed"
[ "$(cat "$g/mods/magic/b.fit")" = new-b ] && [ ! -e "$g/mods/magic/b.fit.new" ] || bad "an unchanged bundled mod was not replaced"
[ "$(cat "$g/mods/magic/c.fit")" = mine-c ] && [ "$(cat "$g/mods/magic/c.fit.new.1")" = new-c ] && [ "$(cat "$g/mods/magic/c.fit.new")" = sidecar-c ] || bad "a changed bundled mod was overwritten or the new one not laid beside it"
[ "$(cat "$g/mods/magic/a.fit")" = new-a ] && [ "$(cat "$g/mods/magic/a.fit.old.1")" = mine-a ] && [ "$(cat "$g/mods/magic/a.fit.old")" = sidecar-a ] || bad "a bundled mod without a record was replaced without keeping the old one"
[ "$(cat "$g/mods/mine/x.fit")" = own ] && grep -q "$(sha new-c)  mods/magic/c.fit" "$g/.mc2-mods.sha" || bad "an own mod changed or the shipped record was not written"
# base archives (folders, as Safari leaves them): one without paks/loose.mc2pak is not stamped as installed; a stamp without the pak is not believed
dz=$work/dz; mkdir -p "$dz/mc2-base-pt1/data" "$dz/mc2-base-pt2/paks" "$dz/mc2-update-2.0.0/data" "$dz/mc2-update-2.0.0/paks"; : > "$dz/mc2-base-pt2/paks/stock.mc2pak"; printf 'x\n' > "$dz/mc2-update-2.0.0/paks/extras.mc2pak"
g=$work/base1; rm -rf "$g"
sh "$pkg/install.sh" --game "$g" --zips "$dz" --no-menu >/dev/null 2>&1 && bad "an incomplete base archive was accepted"
[ ! -e "$g/.mc2-data" ] && [ ! -e "$g/mc2" ] || bad "an incomplete base archive was stamped as installed"
mkdir "$dz/mc2-base-pt1/paks"; : > "$dz/mc2-base-pt1/paks/loose.mc2pak"; : > "$dz/mc2-base-pt1/paks/sound.mc2pak"
sh "$pkg/install.sh" --game "$g" --zips "$dz" --no-menu >/dev/null 2>&1 || bad "a complete base archive failed"
[ -f "$g/paks/loose.mc2pak" ] && [ "$(sed -n 1p "$g/.mc2-data")" = mc2-update-2.0.0 ] || bad "a complete base archive was not stamped"
rm -f "$g/paks/loose.mc2pak"; rc=0; sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 || rc=$?
[ "$rc" = 3 ] || bad "a stamp over a missing loose.mc2pak was believed (rc $rc)"
# a game folder that cannot be written (the lock cannot be made) ends the finish with an error; it does not wait or loop forever
g=$work/ro; rm -rf "$g" "$work/robin"; cp -R "$pend" "$g"; mkdir "$work/robin"; printf '#!/bin/sh\nexit 1\n' > "$work/robin/mkdir"; chmod +x "$work/robin/mkdir"
env PATH="$work/robin:$PATH" sh "$g/.mc2-new/install.sh" --finish --game "$g" >/dev/null 2>&1 & ro=$!
n=0; while kill -0 "$ro" 2>/dev/null && [ $n -lt 150 ]; do sleep 0.2; n=$((n + 1)); done
if kill -0 "$ro" 2>/dev/null; then kill "$ro" 2>/dev/null; bad "an unwritable folder made the finish hang"; fi
wait "$ro" 2>/dev/null && bad "an unwritable folder was reported as finished"
[ -f "$g/.mc2-new/.ready" ] && [ "$(tail -n 1 "$g/mc2")" = "# old" ] || bad "an unwritable folder lost the staged update"
# a dead lock that cannot be removed is bounded too
rm -rf "$g"; cp -R "$pend" "$g"; mkdir "$g/.mc2-swap.lock"; echo 999999 > "$g/.mc2-swap.lock/pid"; printf '#!/bin/sh\nexit 1\n' > "$work/robin/mv"; chmod +x "$work/robin/mv"; rm -f "$work/robin/mkdir"
env PATH="$work/robin:$PATH" sh "$g/.mc2-new/install.sh" --finish --game "$g" >/dev/null 2>&1 & ro=$!
n=0; while kill -0 "$ro" 2>/dev/null && [ $n -lt 150 ]; do sleep 0.2; n=$((n + 1)); done
if kill -0 "$ro" 2>/dev/null; then kill "$ro" 2>/dev/null; bad "a lock that cannot be removed made the finish hang"; fi
wait "$ro" 2>/dev/null && bad "a lock that cannot be removed was reported as finished"
# one rename fails once; the helper's finish retry completes the update: that is done (and restarts), not failed
mkdir -p "$work/once"; printf '#!/bin/sh\ncase "$*" in *.mc2-new/lib/libnew.so*) [ -e "$ONCE_FLAG" ] || { : > "$ONCE_FLAG"; exit 1; } ;; esac\nexec /bin/mv "$@"\n' > "$work/once/mv"; chmod +x "$work/once/mv"
[ -f "$work/pkg.tar.gz" ] || tar -czf "$work/pkg.tar.gz" -C "$pkg" .
g=$work/retry; mkgame "$g"
env PATH="$work/once:$PATH" ONCE_FLAG="$work/once.flag" sh "$pkg/apply_update.sh" --game "$g" --package "$work/pkg.tar.gz" --update "$zipf" --version 2.0.0 --wait-pid 999999 >/dev/null 2>&1 || bad "a swap completed by the finish retry was reported as failed: $(cat "$g/.mc2-update/state.txt")"
[ -e "$work/once.flag" ] && [ "$(sed -n 1p "$g/.mc2-update/state.txt")" = done ] && [ "$(tail -n 1 "$g/mc2")" = "# new" ] && [ ! -e "$g/.mc2-new" ] || bad "the finish retry did not leave state done and the new game"
# recovery under the installation lock
# recovery runs under the installation lock: with another installer holding it, a pending swap is neither finished nor deleted
g=$work/miss2; rm -rf "$g"; cp -R "$pend" "$g"; mkdir -p "$work/scr" "$g/.mc2-install.lock"; stand "$work/scr" 30; echo "$stand_pid" > "$g/.mc2-install.lock/pid"
sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 && bad "an installer went on while another held the lock"
[ -f "$g/.mc2-new/.ready" ] && [ -f "$g/.mc2-new/mc2" ] && [ "$(tail -n 1 "$g/mc2")" = "# old" ] || bad "an installer finished or deleted a pending swap without the lock"
# the lock lost or stolen (none there) is no licence to delete a staging folder whose installer lives
g=$work/stolen; mkgame "$g"; mkdir -p "$g/.mc2-new/data"; : > "$g/.mc2-new/data/part"; echo "$stand_pid" > "$g/.mc2-new/.owner"
sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 && bad "an installer unpacked over a live installer's staging"
[ -f "$g/.mc2-new/data/part" ] || bad "an installer deleted a live installer's staging"
# Setting the clock moves the start that ps shows on Linux. The live owner keeps its lock and its staging.
if [ -d /proc/self ]; then
    eval "$(sed -n '/^process_start()/,/^}/p' "$pkg/install.sh")"
    owner=$stand_pid.$(process_start "$stand_pid"); g=$work/clock; mkgame "$g"
    mkdir -p "$g/.mc2-install.lock/owner.$owner" "$g/.mc2-new/data" "$work/clockbin"; : > "$g/.mc2-new/data/part"; echo "$owner" > "$g/.mc2-new/.owner"
    printf '#!/bin/sh\necho Sat Jan 1 00:00:01 2000\n' > "$work/clockbin/ps"; chmod +x "$work/clockbin/ps"
    PATH=$work/clockbin:$PATH sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 && bad "a clock change took the lock from a live installer"
    [ -f "$g/.mc2-new/data/part" ] && [ -d "$g/.mc2-install.lock/owner.$owner" ] || bad "a clock change deleted a live installer's staging"
fi
# A live pid with a different start is a reused pid. Recover its lock and partial staging too.
kill "$stand_pid" 2>/dev/null || true
for owner in "$$.Lold" ""; do
    g=$work/deadlock; mkgame "$g"; mkdir "$g/.mc2-install.lock"
    if [ -n "$owner" ]; then
        mkdir "$g/.mc2-install.lock/owner.$owner" "$g/.mc2-new"
        echo "$owner" > "$g/.mc2-new/.owner"
    fi
    sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 || bad "stale lock '$owner' blocked installation"
    [ "$(tail -n 1 "$g/mc2")" = "# new" ] && [ ! -e "$g/.mc2-install.lock" ] || bad "stale lock recovery did not finish"
done
# 1731 end
# 1756: a sort that fails without output must stop the update before anything is replaced or pruned
mkdir -p "$work/sortbin"; realsort=$(command -v sort)
printf '#!/bin/sh\ncase "$*" in *.list.sed*) exit 2 ;; esac\nexec "%s" "$@"\n' "$realsort" > "$work/sortbin/sort"; chmod +x "$work/sortbin/sort"
g=$work/sortfail; mkgame "$g"
env PATH="$work/sortbin:$PATH" sh "$pkg/install.sh" --game "$g" --zips "$work/zips" --no-menu >/dev/null 2>&1 && bad "a failed sort was accepted"
[ ! -e "$g/.mc2-new/.ready" ] && [ "$(tail -n 1 "$g/mc2")" = "# old" ] && [ -f "$g/shaders/vulkan/gone.spv" ] && [ -f "$g/lib/libold.so" ] \
    && [ "$(sed -n 1p "$g/.mc2-data")" = mc2-update-1.0.0 ] && [ "$(cat "$g/.mc2-engine")" = version=1.0.0 ] || bad "a failed sort changed the old game"
exit $code

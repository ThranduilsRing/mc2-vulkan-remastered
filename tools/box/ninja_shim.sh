#!/bin/bash
# Box ninja shim: installed by deploy.sh as /usr/local/bin/ninja (ahead of /usr/bin/ninja on every lane's PATH, ssh and supervisor jobs alike).
# Whatever client version submitted the job (an old box_run.py asks for -j30 with no ticket), a build in /workspace/lanes/<key>/ runs
#   - inside a build ticket (locks/build.queue, the same semaphore as box_run's bq_acquire; a caller that already holds one is not charged twice),
#   - at the ticketed -j (bq_j: BUILD_JOBS / BUILDS, capped by the cgroup quota), whatever -j / -l it passed,
#   - on BUILD_CPUS at nice 19.
# A build with NO ticket (an old client) that asks for an explicit -j above BUILD_JOBS is refused (exit 9, STALE_CLIENT) and never starts (owner 12-10: "Any j30
# needs to die"); a caller that already holds a ticket is clamped instead, so a running lane's build is never killed. box-qc kills any -j > BUILD_JOBS that bypasses this.
# Anything else (ninja -t ..., --version, a build outside /workspace/lanes) runs the real ninja untouched. Fails open (real ninja unchanged) when the
# core map or the deployed build_sem.sh is missing, so a broken deploy never blocks a build. Corrections are logged to /workspace/logs/ninja-shim.log
# (box_health reports them as corrected) and printed on stderr, so the lane's own build.log shows the clamp.
REAL=${MC2_NINJA_REAL:-/usr/bin/ninja}
LANES=${MC2_BOX_LANES:-/workspace/lanes}
CORES_ENV=${MC2_BOX_CORES_ENV:-/workspace/locks/cores.env}
SEM=${MC2_BOX_BUILD_SEM:-/workspace/mc2-box/current/build_sem.sh}
SHIMLOG=${MC2_NINJA_SHIM_LOG:-/workspace/logs/ninja-shim.log}
LANES=$(cd "$LANES" 2>/dev/null && pwd -P || echo "$LANES")   # physical path, like $dir below (a symlinked /workspace/lanes still matches)

dir=$PWD; build=1; asked=""; keep=(); a=("$@"); i=0
while [ $i -lt ${#a[@]} ]; do
  x=${a[$i]}
  case $x in
    -C) i=$((i + 1)); dir=$(cd "$dir" 2>/dev/null && cd "${a[$i]}" 2>/dev/null && pwd -P || echo "${a[$i]}"); keep+=("$x" "${a[$i]}") ;;
    -C?*) d=${x#-C}; dir=$(cd "$dir" 2>/dev/null && cd "$d" 2>/dev/null && pwd -P || echo "$d"); keep+=("$x") ;;
    -t|-t?*|--version|-h|--help) build=""; keep+=("$x") ;;
    -j) i=$((i + 1)); asked=${a[$i]} ;;
    -j[0-9]*) asked=${x#-j} ;;
    -l) i=$((i + 1)) ;;
    -l[0-9]*) ;;
    *) keep+=("$x") ;;
  esac
  i=$((i + 1))
done
[ -d "$dir" ] && dir=$(cd "$dir" && pwd -P)
case $dir in "$LANES"/*) ;; *) build="" ;; esac
[ -n "$build" ] || exec "$REAL" "$@"

BR=${dir#"$LANES"/}; BR=${BR%%/*}
if [ -f "$CORES_ENV" ]; then . "$CORES_ENV"; fi
if [ -z "${BUILD_CPUS:-}" ] || [ ! -f "$SEM" ]; then
  echo "[box_ninja] WARNING: no BUILD_CPUS in $CORES_ENV or no $SEM: running ninja unclamped (deploy: py -3 tools/box_run.py --deploy-box)" >&2
  exec "$REAL" "$@"
fi
. "$SEM"
case $BR in merge-*|gate-*) MC2_BOX_MERGE=1 ;; esac
BQ=${MC2_BOX_BUILDQ:-/workspace/locks/build.queue}

holds_ticket() {   # an ancestor of this process owns a live ticket in ANY format (granted class 0, or an older client's <ns>.<lane>.<pid>): ninja runs below its lane script, so that ticket is the build slot
  local t p q hops
  for t in "$BQ"/*; do
    [ -f "$t" ] || continue
    p=$(cat "$t" 2>/dev/null); [ -n "$p" ] && kill -0 "$p" 2>/dev/null || continue
    q=$$; hops=0
    while [ "$q" -gt 1 ] && [ $hops -lt 64 ]; do
      [ "$q" = "$p" ] && { TKH=$t; return 0; }
      q=$(sed 's/.*) //' /proc/$q/stat 2>/dev/null | cut -d' ' -f2); [ -n "$q" ] || break
      hops=$((hops + 1))
    done
  done
  return 1
}

how="own ticket"
TKH=""; W=""
if holds_ticket; then how="caller's ticket"; case $TKH in *.merge) W=merge ;; esac
else
  if [[ ${asked:-} =~ ^[0-9]+$ ]] && [ -n "${BUILD_JOBS:-}" ] && [ "$asked" -gt "$BUILD_JOBS" ]; then
    mkdir -p "$(dirname "$SHIMLOG")" 2>/dev/null
    echo "$(date -u +%Y-%m-%dT%H:%M:%SZ) lane=$BR pid=$$ asked=$asked REFUSED (no ticket, BUILD_JOBS $BUILD_JOBS)" >> "$SHIMLOG" 2>/dev/null
    echo "[box_ninja] STALE_CLIENT: refused ninja -j$asked in lane $BR (no build ticket; the box's compile budget is BUILD_JOBS $BUILD_JOBS). Exit 9." >&2
    echo "[box_ninja] This box_run.py is older than the box: run the maintools copy:  py -3 A:/Games/mc2-maintools/tools/box_run.py --repo <your worktree> <same arguments>  (or rebase onto origin/main)" >&2
    exit 9
  fi
  bq_acquire >&2; [ "${MC2_BOX_MERGE:-}" = 1 ] && W=merge
fi
J=$(bq_j "$W")   # a merge ticket owns the whole compile budget (box-speed-1), a lane ticket BUILD_JOBS / BUILDS
if [ "${asked:-$J}" != "$J" ] || [ "$how" = "own ticket" ]; then
  echo "[box_ninja] lane=$BR asked -j${asked:-default}, running -j$J on cpus $BUILD_CPUS at nice 19 ($how)" >&2
  mkdir -p "$(dirname "$SHIMLOG")" 2>/dev/null
  echo "$(date -u +%Y-%m-%dT%H:%M:%SZ) lane=$BR pid=$$ asked=${asked:-default} j=$J ticket=${how%% *} cpus=$BUILD_CPUS" >> "$SHIMLOG" 2>/dev/null
fi

if [ "$how" = "own ticket" ]; then
  trap 'rm -f "$TK"' EXIT
  nice -n 19 taskset -c "$BUILD_CPUS" "$REAL" "${keep[@]}" -j"$J" &
  CH=$!
  trap 'kill -TERM "$CH" 2>/dev/null' TERM INT HUP
  ( while kill -0 "$CH" 2>/dev/null; do sleep 30; touch "$TK" 2>/dev/null; done ) </dev/null >/dev/null 2>&1 &   # progress heartbeat for the waiters behind this ticket (no inherited pipes: it must not hold the caller's output open)
  HB=$!
  wait "$CH"; rc=$?
  [ $rc -gt 128 ] && { wait "$CH"; rc=$?; }   # a TERM to this shim was forwarded: wait for the real ninja to end
  pkill -P "$HB" 2>/dev/null; kill "$HB" 2>/dev/null
  exit $rc
fi
exec nice -n 19 taskset -c "$BUILD_CPUS" "$REAL" "${keep[@]}" -j"$J"

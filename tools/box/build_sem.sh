# box build semaphore: sourced by box_run's remote script (injected as BUILD_SEM), and by the box ninja shim (/usr/local/bin/ninja) so an old client's build takes the same ticket.
# Single source of truth: tools/box/build_sem.sh -> /workspace/mc2-box/current/build_sem.sh
BQ=${MC2_BOX_BUILDQ:-/workspace/locks/build.queue}; TK=""
bq_ncpu() { local n=0 r a b; for r in ${1//,/ }; do a=${r%-*}; b=${r#*-}; n=$((n + b - a + 1)); done; echo "$n"; }   # "8-35" -> 28, "0-3,8" -> 5
bq_quota() { if [ -n "${MC2_BOX_QUOTA_CPUS:-}" ]; then echo "$MC2_BOX_QUOTA_CPUS"; return; fi   # cgroup CPU quota (cpu.max), else unlimited
  awk '$1 ~ /^[0-9]+$/ && $2 > 0 { printf "%d", $1 / $2; found = 1 } END { exit !found }' /sys/fs/cgroup/cpu.max 2>/dev/null || echo 9999; }
bq_games_cpu() {   # CPU a box full of games may use: ceil(1.25 x GPU_SLOTS x GPUs); the GPUs are the GPU<n>_CPUS of the one core map (MC2_BOX_NGPU overrides)
  local g=${MC2_BOX_NGPU:-$(compgen -A variable | grep -c '^GPU[0-9][0-9]*_CPUS$')} k=${MC2_BOX_GPU_SLOTS:-${GPU_SLOTS:-2}}
  [ "$g" -ge 1 ] 2>/dev/null || g=1; echo $(( (5 * k * g + 3) / 4 ))
}
# bq_j: -j of ONE build = the box-wide compile width BUILD_JOBS / BUILDS, capped so that BUILDS x j fits the cgroup quota after the games and infra
# (quota - games - 3). NEVER the BUILD_CPUS thread count: the quota is CPU time, not core numbers (the old per-build -j30 x 2 builds ran 60 compiles on 30.72 CPUs).
# A merge takes the entire compile budget. BUILD_JOBS unset: use the quota budget alone.
bq_j() {
  local nb tot q bud j
  nb=${MC2_BOX_BUILDS:-${BUILDS:-1}}; [ "$nb" -ge 1 ] 2>/dev/null || nb=1
  q=$(bq_quota); [ "$q" -ge 1 ] 2>/dev/null || q=1
  bud=$(( q - $(bq_games_cpu) - 3 )); [ "$bud" -ge "$nb" ] || bud=$nb
  tot=${BUILD_JOBS:-$bud}; [ "$tot" -le "$bud" ] || tot=$bud
  [ "${1:-}" = merge ] && { echo "$tot"; return; }
  j=$(( tot / nb )); [ "$j" -ge 1 ] || j=1; echo "$j"
}
bq_now() { echo "${MC2_BOX_NOW:-$(date +%s)}"; }   # the clock; a test sets MC2_BOX_NOW (fake clock)
bq_stalled() { [ $(( $1 - $2 )) -ge "${MC2_BOX_STALL_SECS:-600}" ]; }   # bq_stalled <now> <last-progress>: true after 10 min (default) without progress
bq_alive() { local p; p=$(cat "$1" 2>/dev/null); [ -n "$p" ] && kill -0 "$p" 2>/dev/null; }
# bq_scan: prune dead tickets (a reclaimed ticket is announced), set QPOS (my position, 0 if absent), QM (live tickets), QHOLD (first live ticket name)
bq_scan() {
  local t gone=1
  while [ -n "$gone" ]; do   # a ticket that vanishes mid-scan was just granted (renamed to class 0): scan again rather than miscount
    gone=""; QPOS=0; QM=0; QHOLD=""
    for t in $(ls "$BQ" 2>/dev/null | sort); do
      [ -e "$BQ/$t" ] || { gone=1; break; }
      if ! bq_alive "$BQ/$t"; then
        [ -e "$BQ/$t" ] || { gone=1; break; }
        rm -f "$BQ/$t"; echo "[box_run] reclaimed stale build ticket $t (its pid is dead)"; continue
      fi
      QM=$((QM + 1)); [ -z "$QHOLD" ] && QHOLD=$t; [ "$t" = "$1" ] && QPOS=$QM
    done
  done
}
# bq_waiting_line <position> <holder ticket> <now>: the one status line a waiting lane sees (holder lane, queued-at time, seconds since its last progress heartbeat)
bq_waiting_line() {
  local lane ns prog line; lane=$(echo "$2" | cut -d. -f2); ns=${2%%.*}; ns=${ns#?}   # the first character is the ticket class (0 granted, 1 merge, 2 lane)
  prog=$(( $3 - $(stat -c %Y "$BQ/$2" 2>/dev/null || echo "$3") ))
  line="[box_run] waiting: position $1, holder $lane since $(date -d "@$((ns / 1000000000))" +%H:%M:%S 2>/dev/null || echo "$ns"), last progress ${prog}s ago"
  bq_stalled "$3" "$(( $3 - prog ))" && line="$line (HOLDER STALE: its own watchdog ends it, nothing is killed from here)"
  echo "$line"
}
# Ticket names sort the queue: <class><ns>.<lane>.<pid>, class 0 = granted (a build in progress), 1 = merge row waiting, 2 = lane row waiting. A merge row goes
# ahead of every waiting lane build (the PC's "owner builds first") and never ahead of a build that already runs; a grant renames the ticket to class 0.
bq_acquire() {
  local n me last=0 now cls=2 g width="" limit
  n=${MC2_BOX_BUILDS:-${BUILDS:-1}}; [ "$n" -ge 1 ] || n=1
  if [ "${MC2_BOX_GATE:-}" = 1 ] || [ "${MC2_BOX_MERGE:-}" = 1 ] || [ "${MC2_IN_GATE:-}" = 1 ]; then cls=1; width=merge; fi
  mkdir -p "$BQ"; TK="$BQ/$cls$(date +%s%N).$BR.$$"; echo $$ > "$TK"; me=$(basename "$TK")
  while :; do
    bq_scan "$me"
    limit=$n
    if [ "$cls" = 1 ]; then limit=1; fi
    # a merge ticket is <class digit><19-digit ns>.<lane>.<pid>[.merge]; an older client's <19-digit ns>.<lane>.<pid> (no class digit) is a plain lane ticket, never a merge
    if [ "$cls" = 2 ] && ! [[ $QHOLD =~ ^[0-9]{19}\. ]]; then case "$QHOLD" in 0*.merge|1*) limit=0;; esac; fi
    if [ "$QPOS" -le "$limit" ] && [ "$QPOS" -ge 1 ]; then
      g="$BQ/0${me#?}"
      if [ "$cls" = 1 ]; then g="$g.merge"; fi
      if ln "$TK" "$g" 2>/dev/null; then
        rm -f "$TK"; TK=$g; touch "$TK"
        echo "[box_run] build slot granted (n=$n) -j$(bq_j "$width")"
        return 0
      fi
    fi
    now=$(bq_now)
    if [ $((now - last)) -ge 60 ]; then bq_waiting_line "$((QPOS - limit))" "$QHOLD" "$now"; last=$now; fi
    sleep "${MC2_BOX_BUILDQ_POLL:-5}"
  done
}
# Stall watchdog (STALLED rc 79): while this lane holds the ticket, build/test log growth is the heartbeat (it also touches the ticket for waiters).
# No growth for MC2_BOX_STALL_SECS (600) -> write the marker, print the last log line and end THIS lane's own child (pkill -P $$). Never another lane's process.
bq_guard() {   # bq_guard <log> <marker>; run in the background, stop with bq_unguard
  local log=$1 mark=$2 last=-1 lt now sz
  lt=$(bq_now)
  while :; do
    sleep "${MC2_BOX_BUILDQ_POLL:-5}"; sz=$(stat -c %s "$log" 2>/dev/null || echo 0); now=$(bq_now)
    if [ "$sz" != "$last" ]; then last=$sz; lt=$now; [ -n "$TK" ] && touch "$TK"; continue; fi
    if bq_stalled "$now" "$lt"; then
      echo "[box_run] STALLED: no log progress for $((now - lt))s while holding the build ticket; last line: $(tail -c 300 "$log" 2>/dev/null | tail -n 1 | cut -c1-200)" | tee "$mark"
      pkill -TERM -P $$ 2>/dev/null; return 0
    fi
  done
}
bq_unguard() { [ -n "${WD:-}" ] && { kill "$WD" 2>/dev/null; wait "$WD" 2>/dev/null; }; WD=""; }
bq_release() {
  if [ -n "$TK" ] && rm -f "$TK"; then
    echo "[box_run] build slot released"
  fi
  TK=""
}

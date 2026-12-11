#!/bin/bash
# Box lane hygiene. Tracked copy: tools/box/lane_cleanup.sh (deployed to /workspace/mc2-box/lane_cleanup.sh by `box_run.py --deploy-box`).
#   lane_cleanup.sh one <key> [--dry-run]     remove a lane's install and outputs
#   lane_cleanup.sh outs <minutes> [--dry-run] delete out/<sha8> dirs older than <minutes> in lanes with no live process
#   lane_cleanup.sh daily [--dry-run]          prune old outputs and unused pooled cache files
#   lane_cleanup.sh mirror [--dry-run]         worktree prune, repack --geometric=2, delete merged refs/lanes/*
#   lane_cleanup.sh evict <gb> [keep] [--dry-run]  below <gb> free: remove build dirs from the oldest idle lanes, logging each lane to lanes/EVICTIONS.log.
#                                                   NEVER evicted: a lane with a process, a held lock, a queued/running pueue task (command or path names the lane),
#                                                   a locks/<key>.want file, or activity in the last IDLE_MIN minutes. If the pueue queue cannot be read, nothing is evicted.
#   lane_cleanup.sh holders                         table of lane dirs: unique MB (hardlinks once), age, last activity, why each is not evictable
#   lane_cleanup.sh reclaim [minutes=120] [--dry-run]  age-based reclaim that WORKS ON DISKWATCH-PAUSED LANES (the 2026-12-10 deadlock: paused lanes held the space and `one` refused them):
#                                                   deletes out/<run> dirs older than <minutes>, and install/ of a lane whose last activity is older than <minutes> and whose .lane.lock is free.
#                                                   NEVER touches: a lane whose lock is held and which is not diskwatch-paused, a run younger than <minutes>, the newest run dir of a paused lane that
#                                                   still holds its lock (frozen processes keep the flock), a queued/WANT lane. `one` on a paused lane delegates here.
#   lane_cleanup.sh pool [--dry-run]               share the content-addressed install/cache/content-model/model-*.mci files between lanes by hardlink (one copy in /workspace/cache-pool);
#                                                   new installs are seeded from the pool (box_run); pool files no lane links any more are dropped after POOL_KEEP_DAYS (default 3)
# <key> is box-lane-NN for slots (legacy: branch with / replaced by _). A lane is LIVE (never touched) when any of: a process command line
# names its dir or its .box_lane script, a process has its cwd inside it, or its .lane.lock is held (box_run holds it for a whole run).
# POOL_BUDGET_SECS (default 60) is the hard wall-clock budget of `pool`; POOL_SKIP=1 makes it a no-op. PAUSED_FORCE="key ..." marks lanes diskwatch-paused (tests).
# W/LANES/MIRROR/FILLER_SRC/IDLE_MIN can be overridden for tests; NO_PROC_SCAN=1 skips the /proc cwd scan (slow under MSYS).
set -u
W=${W:-/workspace}; LANES=${LANES:-$W/lanes}; MIRROR=${MIRROR:-$W/toolchains/mirror.git}
FILLER_SRC=${FILLER_SRC:-$W/filler/src}; NIFTY_KEY=${NIFTY_KEY:-claude_main}; IDLE_MIN=${IDLE_MIN:-120}
DRY=0; ARGS=(); for a in "$@"; do if [ "$a" = --dry-run ]; then DRY=1; else ARGS+=("$a"); fi; done
act() { if [ $DRY = 1 ]; then echo "[lane_cleanup] would: $*"; else echo "[lane_cleanup] $*"; "$@"; fi; }

legacy_watchdog() {
  local p=$1 parent=$2 command=$3 script=$4 fd
  # Old client-tie subshells can outlive their runner. They retain its argv
  # but only have /dev/null descriptors, with no script or lane lock open.
  [[ "$parent" = 1 && "$command" = "bash $script "* ]] || return 1
  for fd in 0 1 2; do
    [ "$(readlink "$p/fd/$fd")" = /dev/null ] || return 1
  done
  local fds=("$p"/fd/*)
  [ "${#fds[@]}" = 3 ]
}

orphan_x() {   # orphan_x <pid>: 0 for an Xvfb/crashpad_handler whose parent is gone (init): left behind by a finished run, never a job
  local c pp; c=$(cat "/proc/$1/comm" 2>/dev/null) || return 1
  case "$c" in Xvfb|crashpad_handler) ;; *) return 1;; esac
  pp=$(awk '{print $4}' "/proc/$1/stat" 2>/dev/null); [ "$pp" = 1 ]
}
live() {   # live <key>: 0 when a live job uses the lane
  local k=$1 L=$LANES/$1 p c pid parent command owner_pid owner_lane
  for p in "$LOCKS"/gpu*.owner; do
    [ -f "$p" ] || continue
    read -r owner_pid owner_lane _ < "$p"
    [ "$owner_lane" = "$k" ] && kill -0 "$owner_pid" 2>/dev/null && return 0
  done
  while read -r pid parent command; do
    case "$command" in
      *"$L/"*|*".box_lane_$k.sh"*)
        legacy_watchdog "/proc/$pid" "$parent" "$command" "$LANES/.box_lane_$k.sh" || return 0 ;;
    esac
  done < <(ps -eo pid=,ppid=,args=)
  [ "${NO_PROC_SCAN:-0}" = 1 ] || for p in /proc/[0-9]*; do c=$(readlink "$p/cwd" 2>/dev/null) || continue; case "$c" in "$L"|"$L"/*) orphan_x "${p#/proc/}" || return 0;; esac; done
  [ -e "$L/.lane.lock" ] && { ( flock -n 8 ) 8<"$L/.lane.lock" || return 0; }
  return 1
}

nifty_ref() {   # a ref of the nifty tip in the mirror, or nothing
  git -C "$MIRROR" fetch -q "$FILLER_SRC" +refs/filler/nifty:refs/nifty-tip 2>/dev/null
  for r in refs/heads/main refs/nifty-tip refs/lanes/$NIFTY_KEY; do git -C "$MIRROR" rev-parse -q --verify "$r" >/dev/null && { echo "$r"; return; }; done
}
merged() { git -C "$MIRROR" merge-base --is-ancestor "refs/lanes/$1" "$2" 2>/dev/null; }

lane_dirs() { for d in "$LANES"/*/; do [ -d "$d" ] && basename "$d"; done; }

LOCKS=${LOCKS:-$W/locks}; PUEUE=${PUEUE:-$W/toolchains/pueue/pueue}; EVLOG=$LANES/EVICTIONS.log
ACTIVE=""; ACTIVE_FAIL=0; ACTIVE_LOADED=0
load_active() {   # text of every queued/running/stashed/paused pueue task (command, path, label); ACTIVE_FAIL=1 when the queue cannot be read
  [ $ACTIVE_LOADED = 1 ] && return 0; ACTIVE_LOADED=1
  if [ -n "${PUEUE_ACTIVE_FILE:-}" ]; then ACTIVE=$(cat "$PUEUE_ACTIVE_FILE" 2>/dev/null); return 0; fi   # tests
  command -v "$PUEUE" >/dev/null 2>&1 || return 0   # no pueue installed: no queue; live() still protects GPU owners
  ACTIVE=$("$PUEUE" status --json 2>/dev/null | jq -r '.tasks[]|select(.status|tostring|test("Queued|Running|Stashed|Paused|Locked"))|[.command,.path,(.label//"")]|join(" ")' 2>/dev/null) || ACTIVE_FAIL=1
  [ -n "$ACTIVE" ] || { "$PUEUE" status --json >/dev/null 2>&1 || ACTIVE_FAIL=1; }
}
diskwatch_paused() {
  local k=$1 pid state cwd
  case " ${PAUSED_FORCE:-} " in *" $k "*) return 0;; esac
  [ -r "$W/diskwatch.paused" ] || return 1
  while read -r pid; do
    state=$(ps -o stat= -p "$pid")
    [[ "$state" == T* ]] || continue
    cwd=$(readlink "/proc/$pid/cwd" 2>/dev/null)
    case "$cwd" in "$LANES/$k"|"$LANES/$k/"*) return 0 ;; esac
    ps -o args= -p "$pid" | grep -qF ".box_lane_$k.sh" && return 0
  done < "$W/diskwatch.paused"
  return 1
}
prune_imported_bundles() {
  local bundle ref sha
  while IFS= read -r -d '' bundle; do
    read -r sha ref < <(git bundle list-heads "$bundle")
    [ -n "$sha" ] && git -C "$MIRROR" cat-file -e "$sha^{commit}" 2>/dev/null && act rm -- "$bundle"
  done < <(find "$W" -maxdepth 1 -name 'lanes_*.bundle' -type f -mmin +60 -print0)
}
hard_busy() {   # hard_busy <key>: prints why the lane must not be removed (RUNNING, QUEUED, WANT, QUEUE-UNKNOWN), or nothing
  local k=$1
  if diskwatch_paused "$k"; then echo DISKWATCH-PAUSED; return; fi
  if live "$k"; then echo RUNNING; return; fi
  load_active
  if [ $ACTIVE_FAIL = 1 ]; then echo QUEUE-UNKNOWN; return; fi   # cannot read the queue: assume busy
  if printf '%s\n' "$ACTIVE" | sed 's/$/ /' | grep -qF -e "/lanes/$k/" -e ".box_lane_$k.sh" -e "/lanes/$k "; then echo QUEUED; return; fi
  if [ -e "$LOCKS/$k.want" ] || grep -lxF "$k" "$LOCKS"/*.want >/dev/null 2>&1; then echo WANT; return; fi
}
activity_epoch() {   # last use (evict is LRU on this): newest mtime in the lane dir (2 levels), its .lane.lock and its .box_lane script (box_run rewrites it every run)
  { find "$LANES/$1" -maxdepth 2 -printf '%T@\n' 2>/dev/null; stat -c %Y "$LANES/.box_lane_$1.sh" "$LANES/$1/.lane.lock" 2>/dev/null; } | cut -d. -f1 | sort -n | tail -1
}
log_removal() { [ $DRY = 1 ] || printf '%s removed %s reason=%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$1" "${REASON:-cleanup}" >> "$EVLOG"; }

one() {
  local k=$1 L=$LANES/$1 why
  case "$k" in ''|*/*|.*|*..*) echo "[lane_cleanup] bad lane key '$k'"; return 2;; esac
  if diskwatch_paused "$k"; then reclaim_lane "$k" 120 force-install; return; fi   # paused lanes hold the space: age-based reclaim instead of a refusal
  why=$(hard_busy "$k"); if [ -n "$why" ]; then echo "[lane_cleanup] $k: $why (the lane is in use or has queued work); refusing"; return 3; fi
  [ -d "$L" ] || return 0
  if [ "$DRY" = 1 ]; then act rm -rf -- "$L/install" "$L/out"; return; fi
  (
    flock -n 9 || exit 3
    act rm -rf -- "$L/install" "$L/out"
  ) 9>>"$L/.lane.lock"
}

lock_held() { [ -e "$LANES/$1/.lane.lock" ] && ! ( flock -n 8 ) 8<"$LANES/$1/.lane.lock"; }   # 0 when some process holds the lane lock

reclaim_lane() {   # reclaim_lane <key> <minutes> [force-install]: see the `reclaim` header; the only deleter that may touch a diskwatch-paused lane
  local k=$1 m=$2 L=$LANES/$1 held=0 paused=0 d newest="" last now install_ok=1
  [ -d "$L" ] || return 0
  lock_held "$k" && held=1
  diskwatch_paused "$k" && paused=1
  if [ $held = 1 ] && [ $paused = 0 ]; then return 0; fi      # a live lane: nothing inside it is ours to delete
  if [ $paused = 0 ]; then
    [ -n "$(hard_busy "$k")" ] && return 0
  else   # paused: its own (frozen) processes make live() true, so only the queue/want guards apply
    load_active; [ $ACTIVE_FAIL = 1 ] && return 0
    if printf '%s\n' "$ACTIVE" | sed 's/$/ /' | grep -qF -e "/lanes/$k/" -e ".box_lane_$k.sh" -e "/lanes/$k "; then return 0; fi
    if [ -e "$LOCKS/$k.want" ] || grep -lxF "$k" "$LOCKS"/*.want >/dev/null 2>&1; then return 0; fi
  fi
  last=$(activity_epoch "$k"); last=${last:-0}   # BEFORE deleting runs: removing them touches out/ and would make the lane look active
  if [ $held = 1 ]; then   # paused + frozen lock holder: old runs only, never the newest run dir, never the install
    install_ok=0
    newest=$(find "$L/out" -mindepth 1 -maxdepth 1 -type d -printf '%T@ %p\n' 2>/dev/null | sort -n | tail -1 | cut -d' ' -f2-)
  fi
  if [ -d "$L/out" ]; then
    while IFS= read -r d; do
      [ -n "$d" ] && [ "$d" != "$newest" ] && { REASON="reclaim ${m}min paused=$paused" act rm -rf -- "$d"; log_removal "$d"; }
    done < <(find "$L/out" -mindepth 1 -maxdepth 1 -type d -mmin +"$m")
  fi
  if [ $install_ok = 1 ] && [ -d "$L/install" ]; then
    now=$(date +%s)
    if [ "${3:-}" = force-install ] || [ $(( now - last )) -ge $(( m * 60 )) ]; then
      REASON="reclaim ${m}min paused=$paused install" act rm -rf -- "$L/install"; log_removal "$L/install"
    fi
  fi
  return 0
}

reclaim() {   # reclaim <minutes>: every lane; locked+unpaused lanes cost one flock test, nothing else
  local m=${1:-120} k
  for k in $(lane_dirs); do reclaim_lane "$k" "$m"; done
}

outs() {
  local m=$1 k d
  for k in $(lane_dirs); do
    [ -n "$(hard_busy "$k")" ] && continue
    [ -d "$LANES/$k/out" ] || continue
    while IFS= read -r d; do [ -n "$d" ] && act rm -rf "$d"; done < <(find "$LANES/$k/out" -mindepth 1 -maxdepth 1 -type d -mmin +"$m")
  done
}

daily() {
  prune_imported_bundles
  outs 1440
  pool
}

mirror() {
  prune_imported_bundles
  local n k r; n=$(nifty_ref)
  act git -C "$MIRROR" worktree prune
  if [ -n "$n" ]; then
    for r in $(git -C "$MIRROR" for-each-ref --format='%(refname)' refs/lanes/); do
      k=${r#refs/lanes/}; [ "$k" = "$NIFTY_KEY" ] && continue
      [ -e "$LANES/$k/src/.git" ] && continue
      [ -n "$(hard_busy "$k")" ] && continue
      merged "$k" "$n" && act git -C "$MIRROR" update-ref -d "$r"
    done
  fi
  act git -C "$MIRROR" repack -d -q --geometric=2
}

free_gb() { if [ -n "${FAKE_FREE_GB:-}" ]; then echo "$FAKE_FREE_GB"; else df -BG --output=avail "$W" | tail -1 | tr -dc 0-9; fi; }
declare -A SZ=() WHY=() ACT=()
scan_lanes() {   # per lane: unique MB (golden-install listed FIRST in one du call, so hardlinks shared with it count there, once), last-activity epoch, busy reason
  local mb p k
  load_active   # in this shell, so the queue is read once, not once per lane
  while IFS=$'\t' read -r mb p; do k=$(basename "$p"); SZ[$k]=$mb; done < <(du -sm "$W/golden-install" "$LANES"/*/ 2>/dev/null)
  for k in $(lane_dirs); do
    ACT[$k]=$(activity_epoch "$k"); ACT[$k]=${ACT[$k]:-0}
    WHY[$k]=$(hard_busy "$k")
    [ -z "${WHY[$k]}" ] && [ $(( $(date +%s) - ${ACT[$k]} )) -lt $(( IDLE_MIN * 60 )) ] && WHY[$k]=RECENT
  done
}
holders() {   # table of the lane dirs holding space: unique size, age, last activity, why each is (not) evictable
  local k now born; now=$(date +%s)
  [ ${#WHY[@]} -gt 0 ] || scan_lanes
  echo "[lane_cleanup] lane dirs holding space (unique MB = hardlinks counted once, shared data attributed to golden-install: ${SZ[golden-install]:-?} MB):"
  for k in $(lane_dirs); do
    born=$(stat -c %W "$LANES/$k" 2>/dev/null); { [ -z "$born" ] || [ "$born" = 0 ]; } && born=$(stat -c %Z "$LANES/$k" 2>/dev/null || echo "$now")
    printf '%s\t  %-34s unique=%6s MB  age=%4s h  last_activity=%5s min ago  %s\n' "${ACT[$k]}" "$k" "${SZ[$k]:-?}" "$(( (now - born) / 3600 ))" "$(( (now - ${ACT[$k]}) / 60 ))" "${WHY[$k]:-idle}"
  done | sort -n | cut -f2-
}

evict() {
  local floor=$1 keep=${2:-} free k d n=0
  local -a builds
  free=$(free_gb)
  if [ "${free:-0}" -lt "$floor" ]; then
    scan_lanes
    while read -r _ k; do
      [ "$k" = "$keep" ] && continue
      [ -n "${WHY[$k]}" ] && continue
      builds=()
      for d in "$LANES/$k"/src/build64-*; do [ ! -d "$d" ] || builds+=("$d"); done
      [ "${#builds[@]}" -gt 0 ] || continue
      if [ "$DRY" = 1 ]; then echo "[lane_cleanup] would remove build dirs in $k"; continue; fi
      (
        flock -n 9 || exit 3
        free=$(free_gb)
        [ "${free:-0}" -lt "$floor" ] || exit 3
        echo "[lane_cleanup] evict: removing build dirs in $k (free $free GB < floor $floor GB)"
        act rm -rf -- "${builds[@]}" &&
          REASON="evict floor=${floor}GB free=${free}GB builds" log_removal "$k"
      ) 9>>"$LANES/$k/.lane.lock" || continue
      n=$((n+1))
      free=$(free_gb)
      [ "${free:-0}" -lt "$floor" ] || break
    done < <(for k in $(lane_dirs); do printf '%s %s\n' "${ACT[$k]}" "$k"; done | sort -n)
  fi
  echo "[lane_cleanup] evict: $free GB free (floor $floor GB), $n lane build(s) evicted"
  if [ "$DRY" = 0 ] && [ "${free:-0}" -lt "$floor" ]; then
    echo "[lane_cleanup] evict: no evictable lane build left"; holders; return 1
  fi
}

POOL=${POOL:-$W/cache-pool/content-model}
pool() {   # model-*.mci are content-addressed and published by atomic replace (check-hardlink-isolation: class "data"), so lanes may share one inode per name
  local k f n b linked=0 saved=0 sz dropped=0 deadline cut=0
  [ "${POOL_SKIP:-0}" = 1 ] && { echo "[lane_cleanup] pool: skipped (POOL_SKIP=1)"; return 0; }
  deadline=$(( $(date +%s) + ${POOL_BUDGET_SECS:-60} ))   # hard budget: the walk (a ps + /proc scan per lane, a cmp per file) took minutes on a 100-lane box
  [ $DRY = 1 ] || mkdir -p "$POOL"
  for k in $(lane_dirs); do
    [ "$(date +%s)" -ge "$deadline" ] && { cut=1; break; }
    [ -n "$(hard_busy "$k")" ] && continue
    for f in "$LANES/$k"/install/cache/content-model/model-*.mci; do
      [ -f "$f" ] || continue; [ "$(date +%s)" -ge "$deadline" ] && { cut=1; break 2; }; b=$(basename "$f"); n=$(stat -c %h "$f"); sz=$(stat -c %s "$f")
      if [ ! -e "$POOL/$b" ]; then [ $DRY = 1 ] || ln "$f" "$POOL/$b" 2>/dev/null || true
      elif [ "$n" = 1 ] && [ "$(stat -c %s "$POOL/$b")" = "$sz" ] && cmp -s "$f" "$POOL/$b"; then
        act ln "$POOL/$b" "$f.pool.$$" >/dev/null && act mv -f "$f.pool.$$" "$f" >/dev/null; linked=$((linked+1)); saved=$((saved+sz))
      fi
    done
  done
  if [ -d "$POOL" ] && [ $cut = 0 ]; then
    while IFS= read -r -d '' f; do act rm -f -- "$f" >/dev/null; dropped=$((dropped+1)); done < <(find "$POOL" -type f -links 1 -mtime +"${POOL_KEEP_DAYS:-3}" -print0)
  fi
  echo "[lane_cleanup] pool: $linked file(s) re-linked, $((saved / 1048576)) MB shared, $dropped unused pool file(s) dropped$([ $cut = 1 ] && echo " (BUDGET EXHAUSTED after ${POOL_BUDGET_SECS:-60}s: partial)")"
}

case "${ARGS[0]:-}" in
  holders) scan_lanes; holders ;;
  pool) pool ;;
  evict) evict "${ARGS[1]:-30}" "${ARGS[2]:-}" ;;
  one) one "${ARGS[1]:-}" ;;
  reclaim) reclaim "${ARGS[1]:-120}" ;;
  outs) outs "${ARGS[1]:-1440}" ;;
  daily) daily ;;
  mirror) mirror ;;
  *) echo "usage: lane_cleanup.sh one <key>|reclaim [minutes]|outs <minutes>|daily|mirror|holders|pool|evict <floor_gb> [keep_key] [--dry-run]"; exit 2 ;;
esac

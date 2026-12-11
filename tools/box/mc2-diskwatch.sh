#!/usr/bin/env bash
# MC2 box disk watchdog. Runs under supervisor; never exits. Tracked copy: tools/box/mc2-diskwatch.sh (deployed to /usr/local/bin by `box_run.py --deploy-box`).
# Levels (percent of / used):
#   >=65  TRIM      shared model caches are re-linked (lane_cleanup.sh pool)
#   >=70  WARN      trim regenerable caches and old scratch
#   >=80  PRESSURE  /workspace/DISK_PRESSURE exists; drop out dirs older than 6 h and evict idle build dirs below the free-space floor
#   >=90  CRITICAL  FIRST `lane_cleanup.sh reclaim 120` (age-based: out/<run> older than 120 min and idle installs, works on paused lanes), then evict again (a lane idle 30 min counts as idle); only if the disk is STILL >=90 % afterwards SIGSTOP every process whose cwd is in /workspace/lanes/*
#   <85 after CRITICAL -> SIGCONT the paused processes (checked FIRST in every iteration, before any cleanup, and the status file is written before the cleanup too:
#       2026-12-10 the loop sat 10+ min inside `lane_cleanup.sh daily` at 84 % with 30 lanes still stopped and a stale status, so every admission was refused)
# 2026-12-10 deadlock fix: the status file is written first, reclaim runs BEFORE anything is paused, and `pool` (a minutes-long hardlink walk) never runs at PRESSURE or above
#   (it runs only at TRIM/WARN, under POOL_BUDGET_SECS). Handback reclaim: from WARN up, every lane pass reclaims the out/install of lanes idle >120 min with a free lock.
# Every lane_cleanup.sh call runs under `timeout $DISKWATCH_CLEAN_TIMEOUT` (default 300 s).
# box_run's remote half separately refuses to START a build below 15 GB free (BOX_INFRA).
# Never touches: /workspace/stock, lanes' src trees of live lanes, toolchains, installs.
set -u
LOG=/workspace/diskwatch.log
STATUS=/workspace/diskwatch.status
PAUSED=/workspace/diskwatch.paused
INTERVAL=${DISKWATCH_INTERVAL:-30}
CLEAN=/workspace/mc2-box/lane_cleanup.sh
LANE_FLOOR=${MC2_BOX_LANE_FLOOR_GB:-30}
LANE_PASS_SECS=${DISKWATCH_LANE_PASS_SECS:-600}   # lane-dir scans (du over every lane) run at most this often
LANE_STAMP=/workspace/diskwatch.lanepass
RECLAIM_STAMP=/workspace/diskwatch.reclaimpass
CLEAN_TIMEOUT=${DISKWATCH_CLEAN_TIMEOUT:-300}     # one lane_cleanup.sh call may take at most this long
RECLAIM_MIN=${DISKWATCH_RECLAIM_MIN:-120}         # out/<run> dirs older than this, and installs of lanes idle this long, are reclaimable even when paused

log() { echo "$(date -u +%FT%TZ) $*" >> "$LOG"; }
pct() { df --output=pcent / | tail -1 | tr -dc '0-9'; }
avail_gb() { df --output=avail -BG / | tail -1 | tr -dc '0-9'; }
run_clean() {   # lane_cleanup.sh under a timeout; a hung or slow pass must never hold the resume check or the status file hostage
  timeout "$CLEAN_TIMEOUT" bash "$CLEAN" "$@" >> "$LOG" 2>&1
  rc=$?; [ "$rc" -eq 124 ] && log "lane_cleanup.sh $1 timed out after ${CLEAN_TIMEOUT}s"
  return 0
}
write_status() {   # $1 used% $2 avail GB $3 state
  printf '{"time":"%s","used_pct":%s,"avail_gb":%s,"state":"%s","paused":%s}\n' \
    "$(date -u +%FT%TZ)" "$1" "$2" "$3" "$( [ -s "$PAUSED" ] && wc -l < "$PAUSED" || echo 0)" > "$STATUS"
}
resume_if_cool() {   # $1 used%
  if [ -s "$PAUSED" ] && [ "$1" -lt 85 ]; then
    while read -r pid; do kill -CONT "$pid" 2>/dev/null; done < "$PAUSED"
    log "resumed $(wc -l < "$PAUSED") processes (used ${1}%)"; : > "$PAUSED"
  fi
}
reclaim_due() { [ ! -f "$RECLAIM_STAMP" ] || [ $(( $(date +%s) - $(stat -c %Y "$RECLAIM_STAMP") )) -ge "$LANE_PASS_SECS" ] && { touch "$RECLAIM_STAMP"; return 0; }; return 1; }
lane_pass_due() { [ ! -f "$LANE_STAMP" ] || [ $(( $(date +%s) - $(stat -c %Y "$LANE_STAMP") )) -ge "$LANE_PASS_SECS" ]; }

trim_caches() {
  command -v ccache  >/dev/null && ccache -c >/dev/null 2>&1   # trim to max_size (deploy.sh sets it); the cache itself is kept
  command -v sccache >/dev/null && sccache --stop-server >/dev/null 2>&1
  find /workspace/lanes/*/tmp /tmp -mindepth 1 -mmin +120 -delete 2>/dev/null
}

lane_pool() {
  [ -f "$CLEAN" ] && lane_pass_due || return 0
  touch "$LANE_STAMP"
  run_clean pool
  return 0
}

reclaim_old() {   # age-based reclaim; also frees lanes that diskwatch itself paused
  [ -f "$CLEAN" ] || return 0
  run_clean reclaim "$RECLAIM_MIN"
}

pressure_cleanup() {   # $1 = IDLE_MIN for the eviction pass (a lane quiet that long is idle)
  [ -f "$CLEAN" ] || return 0
  run_clean outs 360
  POOL_SKIP=1 run_clean daily   # no pool walk under pressure
  IDLE_MIN=${1:-120} run_clean evict "$LANE_FLOOR"
  find /workspace/lanes -maxdepth 4 \( -name 'core' -o -name 'core.[0-9]*' \) -type f -delete -print 2>/dev/null | while read -r f; do log "deleted core $f"; done
  apt-get clean >/dev/null 2>&1
}

lane_pids() {  # processes whose cwd is inside a lane dir
  for p in /proc/[0-9]*; do
    c=$(readlink "$p/cwd" 2>/dev/null) || continue
    case "$c" in /workspace/lanes/*) echo "${p#/proc/}";; esac
  done
}

state=OK
log "diskwatch start interval=${INTERVAL}s"
while true; do
  p=$(pct); a=$(avail_gb)
  if   [ "$p" -ge 90 ]; then new=CRITICAL
  elif [ "$p" -ge 80 ]; then new=PRESSURE
  elif [ "$p" -ge 70 ]; then new=WARN
  elif [ "$p" -ge 65 ]; then new=TRIM
  else new=OK; fi

  [ "$new" != "$state" ] && log "state $state -> $new (used ${p}% avail ${a}G)"

  resume_if_cool "$p"          # first, before any cleanup: below 85 % nothing may stay stopped
  write_status "$p" "$a" "$new"   # fresh status before the (possibly slow) cleanup

  case "$new" in
    TRIM)     lane_pool ;;
    WARN)     trim_caches; lane_pool; if reclaim_due; then reclaim_old; fi ;;
    PRESSURE) trim_caches; if reclaim_due; then reclaim_old; fi; if lane_pass_due; then touch "$LANE_STAMP"; pressure_cleanup 120; fi ;;
    CRITICAL) reclaim_old; trim_caches; pressure_cleanup 30
              if [ "$(pct)" -ge 90 ]; then   # finished lanes are gone and it is still full: only now stop the live ones
                for pid in $(lane_pids); do
                  if kill -STOP "$pid" 2>/dev/null; then echo "$pid" >> "$PAUSED"; fi
                done
                [ -s "$PAUSED" ] && sort -u -o "$PAUSED" "$PAUSED" && log "paused $(wc -l < "$PAUSED") lane processes"
              fi ;;
  esac

  if [ "$new" = PRESSURE ] || [ "$new" = CRITICAL ]; then touch /workspace/DISK_PRESSURE
  elif [ "$p" -lt 75 ]; then rm -f /workspace/DISK_PRESSURE; fi

  p=$(pct); a=$(avail_gb)
  resume_if_cool "$p"          # cleanup may have freed enough
  write_status "$p" "$a" "$new"
  state=$new
  sleep "$INTERVAL"
done

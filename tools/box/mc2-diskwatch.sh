#!/usr/bin/env bash
# MC2 box disk watchdog. Runs under supervisor; never exits. Tracked copy: tools/box/mc2-diskwatch.sh (deployed to /usr/local/bin by `box_run.py --deploy-box`).
# Levels (percent of / used):
#   >=65  TRIM      idle lanes (3 h) lose their object files; shared model caches are re-linked (lane_cleanup.sh trim/pool)
#   >=70  WARN      trim regenerable caches and old scratch; lanes idle 12 h are removed
#   >=80  PRESSURE  /workspace/DISK_PRESSURE exists; drop out dirs older than 6 h, lanes idle 4 h, then evict idle lanes until DISKWATCH_TARGET_PCT (65) % is used
#   >=90  CRITICAL  evict again (a lane idle 30 min counts as idle); only if the disk is STILL >=90 % afterwards SIGSTOP every process whose cwd is in /workspace/lanes/*
#   <85 after CRITICAL -> SIGCONT the paused processes
# Finished lanes go before live ones are ever paused. (Until 2026-12-07 the evict floor was a fixed 25 GB: at 89 % used a 311 GB disk still had 37 GB free,
# so a fixed 25 GB floor removed nothing and the watch went straight to pausing every live lane.)
# box_run's remote half separately refuses to START a build below 15 GB free (BOX_INFRA).
# Never touches: /workspace/stock, lanes' src trees of live lanes, toolchains, installs.
set -u
LOG=/workspace/diskwatch.log
STATUS=/workspace/diskwatch.status
PAUSED=/workspace/diskwatch.paused
INTERVAL=${DISKWATCH_INTERVAL:-30}
CLEAN=/workspace/mc2-box/lane_cleanup.sh
TARGET_PCT=${DISKWATCH_TARGET_PCT:-65}   # lane eviction aims at this used-percent
LANE_PASS_SECS=${DISKWATCH_LANE_PASS_SECS:-600}   # lane-dir scans (du over every lane) run at most this often
LANE_STAMP=/workspace/diskwatch.lanepass

log() { echo "$(date -u +%FT%TZ) $*" >> "$LOG"; }
pct() { df --output=pcent / | tail -1 | tr -dc '0-9'; }
avail_gb() { df --output=avail -BG / | tail -1 | tr -dc '0-9'; }
floor_gb() { echo $(( $(df --output=size -BG / | tail -1 | tr -dc '0-9') * (100 - TARGET_PCT) / 100 )); }   # free GB at which TARGET_PCT is used
lane_pass_due() { [ ! -f "$LANE_STAMP" ] || [ $(( $(date +%s) - $(stat -c %Y "$LANE_STAMP") )) -ge "$LANE_PASS_SECS" ]; }

trim_caches() {
  command -v ccache  >/dev/null && ccache -c >/dev/null 2>&1   # trim to max_size (deploy.sh sets it); the cache itself is kept
  command -v sccache >/dev/null && sccache --stop-server >/dev/null 2>&1
  find /workspace/lanes/*/tmp /tmp -mindepth 1 -mmin +120 -delete 2>/dev/null
}

lane_trim() {   # TRIM/WARN: cheap, repeated at most every LANE_PASS_SECS
  [ -f "$CLEAN" ] && lane_pass_due || return 0
  touch "$LANE_STAMP"
  bash "$CLEAN" pool >> "$LOG" 2>&1
  bash "$CLEAN" trim 3 >> "$LOG" 2>&1
  [ "$1" = WARN ] && bash "$CLEAN" idle 12 >> "$LOG" 2>&1
  return 0
}

pressure_cleanup() {   # $1 = IDLE_MIN for the eviction pass (a lane quiet that long is idle)
  [ -f "$CLEAN" ] || return 0
  bash "$CLEAN" outs 360 >> "$LOG" 2>&1
  bash "$CLEAN" pool >> "$LOG" 2>&1
  bash "$CLEAN" idle 4 >> "$LOG" 2>&1
  bash "$CLEAN" daily >> "$LOG" 2>&1
  IDLE_MIN=${1:-120} bash "$CLEAN" evict "$(floor_gb)" >> "$LOG" 2>&1   # LRU, merged branches first, until TARGET_PCT % is used (live/locked/queued/wanted lanes are never evicted)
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

  case "$new" in
    TRIM)     lane_trim TRIM ;;
    WARN)     trim_caches; lane_trim WARN ;;
    PRESSURE) trim_caches; if lane_pass_due; then touch "$LANE_STAMP"; pressure_cleanup 120; fi ;;
    CRITICAL) trim_caches; pressure_cleanup 30
              if [ "$(pct)" -ge 90 ]; then   # finished lanes are gone and it is still full: only now stop the live ones
                for pid in $(lane_pids); do
                  if kill -STOP "$pid" 2>/dev/null; then echo "$pid" >> "$PAUSED"; fi
                done
                [ -s "$PAUSED" ] && sort -u -o "$PAUSED" "$PAUSED" && log "paused $(wc -l < "$PAUSED") lane processes"
              fi ;;
  esac

  if [ "$new" = PRESSURE ] || [ "$new" = CRITICAL ]; then touch /workspace/DISK_PRESSURE
  elif [ "$p" -lt 75 ]; then rm -f /workspace/DISK_PRESSURE; fi

  if [ -s "$PAUSED" ] && [ "$p" -lt 85 ]; then
    while read -r pid; do kill -CONT "$pid" 2>/dev/null; done < "$PAUSED"
    log "resumed $(wc -l < "$PAUSED") processes (used ${p}%)"; : > "$PAUSED"
  fi

  printf '{"time":"%s","used_pct":%s,"avail_gb":%s,"state":"%s","paused":%s}\n' \
    "$(date -u +%FT%TZ)" "$p" "$a" "$new" "$( [ -s "$PAUSED" ] && wc -l < "$PAUSED" || echo 0)" > "$STATUS"
  state=$new
  sleep "$INTERVAL"
done

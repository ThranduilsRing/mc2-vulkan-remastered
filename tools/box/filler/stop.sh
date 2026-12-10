#!/bin/bash
# Stop the box idle filler (/workspace/filler/stop.sh): STOP first (box-supervisor then leaves the workers down), then TERM each worker's
# process group (a running pose job ends with it; its .run marker is reaped by box-supervisor). Start again with run.sh.
# usage: stop.sh [--until <minutes>]   the pause is a lease (default 30 min): STOP.until = epoch seconds; box-health raises a PROBLEM once it
# expires or when STOP has no lease. Renew by running stop.sh again.
set -euo pipefail
F=/workspace/filler
MIN=30
if [ "${1:-}" = "--until" ]; then
  MIN=${2:-}
  case "$MIN" in ''|*[!0-9]*) echo "usage: stop.sh [--until <minutes>]" >&2; exit 2 ;; esac
elif [ -n "${1:-}" ]; then
  echo "usage: stop.sh [--until <minutes>]" >&2; exit 2
fi
echo $(( $(date +%s) + MIN * 60 )) > $F/STOP.until
touch $F/STOP
echo "filler stopped until $(date -d @$(cat $F/STOP.until) +%H:%M:%S) ($MIN min lease)"
GPUS=$(sed -n 's/^GPU\([0-9][0-9]*\)_CPUS=.*/\1/p' /workspace/locks/cores.env)
for g in $GPUS; do
  p=$(cat $F/worker$g.pid 2>/dev/null || true)
  if [ -n "$p" ] && [ -d "/proc/$p" ] && grep -q worker.sh "/proc/$p/cmdline" 2>/dev/null; then
    kill -TERM -- "-$p" 2>/dev/null || kill -TERM "$p" 2>/dev/null || true
    echo "worker$g stopped ($p)"
  fi
  rm -f $F/worker$g.pid
done

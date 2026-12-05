#!/bin/sh
# Block until N clips are done (or a worker exits / a clip fails), then print one summary line. usage: wait_done.sh <N>
N=${1:-10}; cd /workspace/vu1
while :; do
  d=$(grep -l '"status": "done"' manifest/*.json 2>/dev/null | wc -l)
  f=$(grep -l '"status": "failed' manifest/*.json 2>/dev/null | wc -l)
  w=$(pgrep -f "vu_batch.py worker" | wc -l)
  [ "$d" -ge "$N" ] && { echo "REACHED done=$d failed=$f workers=$w"; break; }
  [ "$f" -gt 0 ] && { echo "FAILURE done=$d failed=$f workers=$w: $(grep -l '"status": "failed' manifest/*.json | head -3 | tr '\n' ' ')"; break; }
  [ "$w" -lt 2 ] && { echo "WORKER EXIT done=$d failed=$f workers=$w"; break; }
  sleep 120
done

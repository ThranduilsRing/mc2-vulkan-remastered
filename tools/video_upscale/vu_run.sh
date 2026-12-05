#!/bin/sh
# Start (or resume) the batch: one worker per GPU in $@ (default 0 1). Safe to re-run: done clips are skipped, stale locks cleared.
R=/workspace/vu1; cd $R
rm -rf locks work; mkdir -p locks logs
GPUS=${*:-0 1}
for g in $GPUS; do
  (nohup venv/bin/python vu_batch.py worker --gpu $g > logs/worker$g.log 2>&1 &)
done
echo started $GPUS

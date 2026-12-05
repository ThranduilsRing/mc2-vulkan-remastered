#!/bin/sh
# start ONE worker on GPU $1 without touching locks/work (use vu_run.sh only for a cold start)
cd /workspace/vu1
nohup venv/bin/python vu_batch.py worker --gpu $1 >> logs/worker$1.log 2>&1 &

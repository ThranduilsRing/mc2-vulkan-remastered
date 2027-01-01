#!/bin/bash
# Walk probe for imported mechs: spawns a lance of imported mechs, orders them to walk then run across open ground and
# records [FOOT_DRIFT] / [MECH_GAIN] (MC2_DIAG_TAGS=MECH_STRIDE) plus a low-oblique pulled-back frame sequence.
# PC only: the MW5 / BT2018 packs are personal-use and must exist in the install already (never copy them to the box).
#   MC2_VK_DEVICE=2070 bash tools/mech_import/walk_probe.sh <install dir> <out dir>
set -e
I=${1:?install dir}; O=${2:?out dir}
[ -f "$I/mc2.exe" ] || { echo "walk_probe: no $I/mc2.exe" >&2; exit 2; }
rm -rf "$O/run"   # a stale log from an earlier run must never be read as this run's result
mkdir -p "$O"
LANCE=${PROBE_LANCE:-"mw5:longbow bt2018:locust bt2018:commando mw5:assassin"}   # pack:chassis, one lane each, 70 apart
: > "$O/cmds.txt"
y=-1400
for m in $LANCE; do echo "spawn $m 2300 $y" >> "$O/cmds.txt"; y=$((y - 70)); done
cat >> "$O/cmds.txt" <<'EOF'
at +90 select all
at +100 order move 2900 -1505 walk
at +900 order move 3700 -1505 run
EOF
echo "wait 3000" > "$O/idle.pilot"
START=${PROBE_START:-700}
EXTRA=(); for kv in ${PROBE_ENV:-}; do EXTRA+=(--env "$kv"); done   # PROBE_ENV: space-separated KEY=VAL (e.g. MC2_PLANT_DEBUG=1)
py -3 scripts/run_pilot_sequence.py --mission mc2_01 --script "$O/idle.pilot" --exe "$I/mc2.exe" --classic-assets \
  --commands "$O/cmds.txt" --frames "${PROBE_FRAMES:-60}" --start-frame "$START" --run-seconds "${PROBE_SECONDS:-60}" --budget 300 \
  --env MC2_DIAG_TAGS=MECH_STRIDE --env MC2_VISUAL_CAPTURE_CLEAN=1 "${EXTRA[@]}" \
  --env "MC2_CAMERA_PARK=${PROBE_CAM:-2600,-1505,90,12,700}@$START>${PROBE_CAM_END:-2800,-1505,90,12,700}+${PROBE_FRAMES:-60}" \
  --out-dir "$O/run" || true
[ -f "$O/run/mc2_01_pilot.log" ] || { echo "walk_probe: the pilot run wrote no log (packs missing or the runner failed)" >&2; exit 1; }
grep -a -E "FOOT_DRIFT|MECH_STRIDE|MECH_GAIN|PLANT_DEBUG" "$O/run/mc2_01_pilot.log" > "$O/stride.log" || true
wc -l "$O/stride.log"
[ -s "$O/stride.log" ] || { echo "walk_probe: no stride lines recorded: the lance never spawned or MECH_STRIDE did not print" >&2; exit 1; }
grep -q "FOOT_DRIFT.*lock=true" "$O/stride.log" || { echo "walk_probe: no walking foot was measured (no FOOT_DRIFT line with lock=true)" >&2; exit 1; }

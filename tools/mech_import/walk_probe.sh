#!/bin/bash
# Walk probe for imported mechs on the box: spawns a lance of imported mechs, orders them to walk then run across open
# ground and records [FOOT_DRIFT] (MC2_DIAG_TAGS=MECH_STRIDE) plus a low-oblique pulled-back frame sequence.
#   py -3 tools/box_run.py --gpu auto -- 'gpu:bash tools/mech_import/walk_probe.sh $INSTALL $OUT/probe'
# The imported packs are copied into the install from another box lane install when it has none.
set -e
I=$1; O=$2
SRC=${MC2_PROBE_MODS_FROM:-/workspace/lanes/box-lane-03/install/mods}
mkdir -p "$O"
for m in mw5_mechs bt2018_mechs; do [ -d "$I/mods/$m" ] || cp -r "$SRC/$m" "$I/mods/$m"; done
cat > "$O/cmds.txt" <<'EOF'
spawn mw5:longbow 2300 -1400
spawn bt2018:locust 2300 -1470
spawn bt2018:commando 2300 -1540
spawn mw5:assassin 2300 -1610
at +90 select all
at +100 order move 2900 -1505 walk
at +900 order move 3700 -1505 run
EOF
echo "wait 3000" > "$O/idle.pilot"
START=${PROBE_START:-700}
python3 scripts/run_pilot_sequence.py --mission mc2_01 --script "$O/idle.pilot" --exe "$I/mc2" --classic-assets \
  --commands "$O/cmds.txt" --frames "${PROBE_FRAMES:-60}" --start-frame "$START" --run-seconds "${PROBE_SECONDS:-60}" --budget 300 \
  --env MC2_DIAG_TAGS=MECH_STRIDE \
  --env "MC2_CAMERA_PARK=${PROBE_CAM:-2600,-1505,90,12,700}@$START>${PROBE_CAM_END:-2800,-1505,90,12,700}+${PROBE_FRAMES:-60}" \
  --out-dir "$O/run" || true
grep -a -E "FOOT_DRIFT|MECH_STRIDE|MECH_GAIN" "$O/run/mc2_01_pilot.log" > "$O/stride.log" || true
wc -l "$O/stride.log"

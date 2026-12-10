#!/bin/bash
# UI-scale proof rig for a box `gpu:` row: starts mc2_01 under its own Xvfb with the dev UI command channel,
# takes in-mission HUD frames and scripted-click traces. Use: gpu:bash tools/box/ui_scale_proof.sh <W> <H> <UiScale 0..3> <tag> [shots|clicks] [displayW displayH]
# Frames land in $OUT/shots/<tag>_*.tga, click traces ([UISCALE] lines) in $OUT/game_<tag>.log.
W=$1; H=$2; S=$3; TAG=$4; MODE=${5:-shots}; DW=${6:-$W}; DH=${7:-$H}; DIAG=${8:-}   # DIAG: optional MC2_DIAG_TAGS list
cd "$I" || exit 2
CMD=$OUT/ui_$TAG.txt; : > "$CMD"; rm -f "$CMD.ack"; mkdir -p "$OUT/shots" dev_shell_out
send() { echo "$1" >> "$CMD"; sleep "${2:-2}"; }
shot() { send "screenshot $TAG$1" 3; mv -f "dev_shell_out/$TAG$1.tga" "$OUT/shots/" 2>/dev/null; }
env MC2_DIAG_TAGS="$DIAG" MC2_WIDTH=$W MC2_HEIGHT=$H MC2_DEV_SHELL=1 MC2_UI_COMMAND_FILE="$CMD" MC2_OPTIONS_OVERRIDE=UiScale=$S MC2_SMOKE_FIXED_TIMESTEP=1 MC2_DEV=1 MC2_SMOKE_MODE=1 MC2_NO_CURSOR_GRAB=1 \
    setsid xvfb-run -a -s "-screen 0 ${DW}x${DH}x24" ./mc2 --profile stock --mission mc2_01 --duration 400 > "$OUT/game_$TAG.log" 2>&1 &
G=$!
for i in $(seq 1 90); do   # the channel is only polled in a live mission: the first ack is the mission-live signal
  echo mission_status >> "$CMD"; sleep 2
  [ -s "$CMD.ack" ] && break
  kill -0 $G 2>/dev/null || break
done
[ -s "$CMD.ack" ] || { echo "ui_scale_proof: mission never went live"; kill -- -$G; exit 3; }
send skip_intro 3
send "select lance" 2
send "freeze_movers on" 2
shot _hud
if [ "$MODE" = clicks ]; then
  for c in "button 5" "button 5 r 8" "button 5 l 8" "button 11 t 8" "minimap 0" "minimap 0 t 8" "roster 0" "roster 0 l 8"; do
    send "select lance" 1
    send "hudclick $c" 4
  done
  send "camera 2453.3 -1984" 5
  send "select lance" 2
  shot _hud_late
  send "hudclick button 11" 4
  shot _paused_by_click
  send toggle_pause 2
elif [ "$MODE" = pips ]; then   # pilot pip variants x wounds (0 = 6/6 lit, 3 = 3/6, 5 = 1/6)
  send "camera 2453.3 -1984" 5
  send "select lance" 2
  for v in 0 1 2 3; do
    send "pipvariant $v" 1
    for w in 0 3 5; do send "pipwounds $w" 1; shot _pv${v}_w${w}; done
  done
elif [ "$MODE" = late ]; then
  send "camera 2453.3 -1984" 5
  send "select lance" 2
  shot _hud_late
elif [ "$MODE" = info ]; then   # info tab on a selected mech + hover name, then the objectives panel
  send "select 512" 2
  send "info_tab 512" 3
  send "hover 512" 4
  shot _info
  send toggle_pause 3
  send "press pause.OBJECTIVES" 4
  shot _obj
else
  send toggle_pause 3
  shot _pause
fi
sleep 1; kill -- -$G 2>/dev/null; wait $G 2>/dev/null
# the harness copies back png/json/tsv only
for f in "$OUT"/shots/*.tga; do [ -f "$f" ] && { python3 -c "import sys;from PIL import Image;Image.open(sys.argv[1]).save(sys.argv[2])" "$f" "${f%.tga}.png" 2>/dev/null || ffmpeg -loglevel error -y -i "$f" "${f%.tga}.png"; rm -f "$f"; }; done
cp -f "$CMD.ack" "$OUT/ack_$TAG.txt" 2>/dev/null
grep -a "UISCALE\|HUDSCALE\|hud_roundtrip\|hud_canvas\|\[PIPS\]\|\[STRIP\|HUD_FRAME_RECT" "$OUT/game_$TAG.log" | head -300 | tee "$OUT/diag_$TAG.tsv"
ls "$OUT/shots" | grep -c "^$TAG"
[ "$(ls "$OUT/shots" | grep -c "^$TAG")" -ge 2 ]

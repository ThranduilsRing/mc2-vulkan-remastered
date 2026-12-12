#!/bin/bash
# ThreadSanitizer run of the sim-overlap build on the box (lavapipe, CPU only: no GPU lock needed).
#   py -3 tools/box_run.py --gpu auto --detach -- "sh:bash tools/box/tsan_run.sh"
# Runs in the lane src dir with $INSTALL and $OUT set (box_run's sh: rows). Builds build64-tsan (clang-20 + libc++, -DMC2_TSAN=ON),
# then runs each mission in TSAN_MISSIONS (default "mc2_01 mc2_24"), TSAN_RUNS attempts each (default 3), one game at a time, with the sim overlap and the early kick ON.
# Reports: $OUT/tsan/tsan-<mission>.<pid>; the game log: $OUT/tsan/game-<mission>.log; "[PRESENT_THREAD] STALL" in it means the present
# worker rolled back to the inline present (tsan.supp-independent: present_thread.cpp scales kStall under MC2_TSAN so it should not).
# A TSan+lavapipe game runs ~0.3 frames/s and can hang or SEGV inside the software ICD (known, tsan-overlap-1): hence several short attempts.
# Env: TSAN_RUNS (3), TSAN_D (game seconds, 60), TSAN_T (hard timeout s per attempt, 240), TSAN_J (build jobs, 6), TSAN_SUPP (suppression file, default tsan.supp).
#   TSAN_DEVICE (llvmpipe | nvidia: the real driver; run it as a gpu: row so a GPU is locked), TSAN_LPT (LP_NUM_THREADS, default 1),
#   TSAN_XENV (extra "A=1 B=2" env for the game, e.g. LP_DEBUG / MC2_* knobs), TSAN_KICK (MC2_SIM_EARLY_KICK, default 1),
#   TSAN_TAG (own report dir tsan-<tag>), TSAN_PLAIN=1 (run the ordinary $I/mc2: the same game under lavapipe WITHOUT TSan, to tell a driver/engine fault from a TSan one),
#   TSAN_WARM (1: one uncounted plain warm-up attempt first; warms the Vulkan pipeline cache), TSAN_SCRIPT (1: tests/scenarios/tsan_select_move_<mission>.txt via MC2_UI_COMMAND_FILE),
#   TSAN_W / TSAN_H (default 320 x 180), TSAN_ONLY_BUILD=1 (stop after the build), TSAN_HIST (history_size, default 5),
#   TSAN_DD=0 / TSAN_DD_STACK=0 (detect_deadlocks / second_deadlock_stack; set both 0 for long runs: the lock-order detector overflows its 128-lock table
#   (sanitizer_deadlock_detector.h:67 CHECK) and slows the run ~50x, 60 frames vs 3000+; it does not affect data-race detection).
S=$(pwd); T=$S/build64-tsan; I=$INSTALL; R=$OUT/tsan${TSAN_TAG:+-$TSAN_TAG}; mkdir -p "$R"
export CCACHE_BASEDIR=/workspace CCACHE_NOHASHDIR=1 CCACHE_SLOPPINESS=time_macros
[ -f "$T/build.ninja" ] || nice -n 19 cmake -S . -B "$T" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
 -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld \
 -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DMC2_IMGUI=ON -DMC2_TSAN=ON \
 -DVulkan_INCLUDE_DIR=/workspace/toolchains/vulkan/include -DMC2_DXC=/workspace/toolchains/dxc/bin/dxc -DMC2_SLANGC=/workspace/toolchains/slang/bin/slangc \
 -DMC2_SPIRV_OPT=/workspace/toolchains/gfxr-1.4.350.0/bin/spirv-opt > "$R/configure.log" 2>&1 || { tail -20 "$R/configure.log"; exit 4; }
nice -n 19 ninja -C "$T" -j"${TSAN_J:-6}" mc2 > "$R/build.log" 2>&1 || { tail -30 "$R/build.log"; exit 5; }
rm -f "$I/mc2-tsan"; cp -f "$T/mc2" "$I/mc2-tsan"
cd "$I" || exit 6
[ "${TSAN_ONLY_BUILD:-0}" = 1 ] && { echo "build ok"; exit 0; }
SUPP=${TSAN_SUPP:-$S/tsan.supp}
BIN=$I/mc2-tsan; [ -n "$TSAN_PLAIN" ] && BIN=$I/mc2
run_one() {
  local m=$1 k=$2
  local dev=${TSAN_DEVICE:-llvmpipe} icd="" unseticd="-u VK_DRIVER_FILES -u VK_ICD_FILENAMES"
  if [ "$dev" = llvmpipe ]; then unseticd=""; icd="VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json"; fi
  env $unseticd TSAN_OPTIONS="suppressions=$SUPP:log_path=$R/tsan-$m-$k:history_size=${TSAN_HIST:-5}:exitcode=0:report_thread_leaks=0:halt_on_error=0:second_deadlock_stack=${TSAN_DD_STACK:-1}:detect_deadlocks=${TSAN_DD:-1}:print_suppressions=1:ignore_noninstrumented_modules=1:verbosity=0"   MC2_SIM_OVERLAP=1 MC2_SIM_EARLY_KICK=${TSAN_KICK:-1} LP_NUM_THREADS=${TSAN_LPT:-1} MC2_HDR_FORCE=1 MC2_WIDTH=${TSAN_W:-320} MC2_HEIGHT=${TSAN_H:-180} MC2_VK_DEVICE=$dev   $icd MC2_MISSION_SPLIT=1 MC2_DEV=1   MC2_SMOKE_MODE=1 MC2_LOG=1 MC2_HEARTBEAT=1 MC2_NO_CURSOR_GRAB=1 MC2_WINDOWED=1 MC2_WINDOW_OFFSCREEN=1 MC2_NO_LAUNCHER=1 MC2_LAUNCHER_ENV_JSON=0   MC2_SMOKE_SEED=0xC0FFEE SDL_AUDIODRIVER=dummy MC2_FORCE_ALL_VISIBLE=1 $SCEN_ENV ${TSAN_XENV:-}   timeout -k 10 "${RUN_T:-${TSAN_T:-240}}" xvfb-run -a "${RUN_BIN:-$BIN}" --profile stock --mission "$m" --duration "${RUN_D:-${TSAN_D:-60}}" > "$R/game-$m-$k.log" 2>&1
  echo "rc=$?" >> "$R/game-$m-$k.log"
  pkill -9 -f "$BIN" 2>/dev/null   # nothing of ours may outlive the attempt (a hung TSan game blocked cleanup for 2 h once)
}
unset DISPLAY
# Warm-up (TSAN_WARM, default 1): one short UNCOUNTED plain attempt first, so a cold pipeline cache ([VK_PIPECACHE] status=rejected: the
# first frame compiles for >30 s, "present worker hung: no seal", rc=3, looks like a lavapipe SEGV) is never a counted attempt.
if [ "${TSAN_WARM:-1}" = 1 ]; then
  wm=${TSAN_MISSIONS%% *}; wm=${wm:-mc2_01}
  SCEN_ENV="" RUN_BIN=$I/mc2 RUN_D=${TSAN_WARM_D:-40} RUN_T=${TSAN_WARM_T:-900} run_one "$wm" warm
  echo "warm-up $wm: $(grep -a -o 'VK_PIPECACHE\] status=[a-z]*' "$R/game-$wm-warm.log" | tail -1) ; last frame: $(grep -a -o 'TerrainLOD v1\] frame=[0-9]*' "$R/game-$wm-warm.log" | tail -1) ; $(tail -1 "$R/game-$wm-warm.log")"
fi
# Scripted selection + move order (TSAN_SCRIPT, default 1): tests/scenarios/tsan_select_move_<mission>.txt goes through MC2_UI_COMMAND_FILE
# (needs MC2_TEST_SPAWN=1): pins buildings selected+targeted (BldgAppearance/Generic selection bars and brackets: bdactor_render.cpp:819,
# genactor_frame.cpp:144) and walks a unit with a real order move. Missions without a scenario file run unscripted.
for m in ${TSAN_MISSIONS:-mc2_01 mc2_24}; do
  for k in $(seq 1 "${TSAN_RUNS:-3}"); do
    SCEN_ENV=""
    if [ "${TSAN_SCRIPT:-1}" = 1 ] && [ -f "$S/tests/scenarios/tsan_select_move_$m.txt" ]; then
      cp -f "$S/tests/scenarios/tsan_select_move_$m.txt" "$R/cmd-$m-$k.txt"; rm -f "$R/cmd-$m-$k.txt.ack"
      SCEN_ENV="MC2_UI_COMMAND_FILE=$R/cmd-$m-$k.txt MC2_TEST_SPAWN=1"
    fi
    run_one "$m" "$k"
    echo "$m#$k: tsan report files: $(ls "$R" | grep -c "tsan-$m-$k\.") ; last frame: $(grep -a -o 'TerrainLOD v1\] frame=[0-9]*' "$R/game-$m-$k.log" | tail -1) ; present-thread stalls: $(grep -a -c 'PRESENT_THREAD\] STALL' "$R/game-$m-$k.log") ; segv: $(grep -a -c DEADLYSIGNAL "$R/game-$m-$k.log") ; cold-cache: $(grep -a -c 'present worker hung' "$R/game-$m-$k.log") ; scripted acks: $(grep -c -- '-> ok' "$R/cmd-$m-$k.txt.ack" 2>/dev/null || echo 0) ; $(tail -1 "$R/game-$m-$k.log")"
  done
done

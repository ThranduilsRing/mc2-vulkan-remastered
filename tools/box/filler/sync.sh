#!/bin/bash
# Box idle filler: sync.sh [bundle | --mirror]  (runs on the box as /workspace/filler/sync.sh; PC side: py -3 tools/box_filler_push.py;
# --mirror = queued by box-supervisor when the mirror's nifty tip is ahead of current_sha)
# Fetches the nifty tip from the incremental git bundle, builds it (clang-20 + ccache, -j16 on cores 32-47, nice 19) and swaps
# exe + shaders into /workspace/filler/install (a cp -al clone of /workspace/gamerun/install). Writes /workspace/filler/current_sha last.
set -euo pipefail
export GIT_LFS_SKIP_SMUDGE=1   # LFS objects are not on the box and not needed for the Linux build
F=/workspace/filler
B=${1:-$F/incoming/nifty.bundle}
mkdir -p $F/incoming $F/results $F/tmp $F/logs
exec 7>$F/sync.lock
flock -n 7 || { echo "sync already running"; exit 3; }

MIRROR=${MC2_FILLER_MIRROR:-/workspace/toolchains/mirror.git}
# Bootstrap with nothing else on the box: the source clone comes from the mirror (gamerun/src is a legacy fallback and may not exist)
[ -e $F/src/.git ] || git clone -q "$MIRROR" $F/src 2>/dev/null || git clone -q /workspace/gamerun/src $F/src
cd $F/src
if [ "${1:-}" = --mirror ]; then   # box-supervisor autosync: the main tip that box_run already pushed into the mirror (no bundle needed)
  git fetch -q "$MIRROR" "+refs/heads/main:refs/filler/nifty"   # ref name kept (lane_cleanup + status read it); it holds MAIN
  SHA=$(git rev-parse refs/filler/nifty)
elif [ -f "$B" ]; then
  git fetch -q "$B" "+claude/nifty-mendeleev:refs/filler/nifty" "+claude/box-clang-green:refs/filler/green" 2>/dev/null || git fetch -q "$B" "+claude/nifty-mendeleev:refs/filler/nifty"
  SHA=$(git rev-parse refs/filler/nifty)
else SHA=$(cat $F/current_sha); fi
GREEN=$(git rev-parse -q --verify refs/filler/green || true)
git reset -q --hard
git checkout -q --detach "$SHA"
echo "[filler-sync] building $SHA"

export CCACHE_BASEDIR=/workspace CCACHE_NOHASHDIR=1
# MC2_IMGUI=ON (12-10 main-red RCA crash-main-1): the option defaults OFF, and a filler tree configured without it compiles GuiRuntime out,
# so the first HUD frame (ControlGui::renderSimSpeedButton -> ImGui::PushStyleVar, GImGui null) SIGSEGVs every pose job. A tree configured
# without it reconfigures once (same guard as box_run's lane build).
grep -q "^MC2_IMGUI:BOOL=ON" build64-ninja/CMakeCache.txt 2>/dev/null || rm -f build64-ninja/build.ninja
if [ ! -f build64-ninja/build.ninja ]; then
  cmake -S . -B build64-ninja -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld \
    -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DMC2_IMGUI=ON \
    -DVulkan_INCLUDE_DIR=/workspace/toolchains/vulkan/include -DMC2_DXC=/workspace/toolchains/dxc/bin/dxc \
    -DMC2_SLANGC=/workspace/toolchains/slang/bin/slangc > $F/logs/configure.log 2>&1 || { tail -20 $F/logs/configure.log; exit 1; }
fi
export CCACHE_BASEDIR=/workspace CCACHE_NOHASHDIR=1 CCACHE_SLOPPINESS=time_macros
[ -f /workspace/locks/cores.env ] && . /workspace/locks/cores.env   # the one core map
BC=${BUILD_CPUS:?cores.env has no BUILD_CPUS}; BJ=$(( ${BUILD_JOBS:-8} / ${BUILDS:-1} )); [ "$BJ" -ge 1 ] || BJ=1   # -j = ONE build's share of the box-wide BUILD_JOBS (never the BUILD_CPUS thread count: the quota is CPU time)
build() { nice -n 19 taskset -c "$BC" ninja -C build64-ninja -j$BJ mc2 > $F/logs/build.log 2>&1; }
PORT=none
if ! build; then
  echo "[filler-sync] RED: nifty $SHA does not build on Linux (no patch fallback; fix nifty)"; grep -m5 -A3 "error:" $F/logs/build.log; exit 1
fi
echo "[filler-sync] built with port=$PORT"

# swap: first-time install is a hardlink clone; small writable top-level files and cache/ get private copies so the game never writes through to gamerun
exec 6>$F/install.lock
touch $F/swap.pending; trap 'rm -f $F/swap.pending' EXIT   # workers start no new job while we wait (shared holders would starve this exclusive lock)
flock -x 6       # waits for running jobs (they hold it shared), blocks new ones for the few seconds of the swap
I=$F/install
if [ ! -d $I ]; then
  SEED=; for c in "${MC2_FILLER_SEED:-/workspace/gamerun/install}" /workspace/golden-install /workspace/seed-install; do [ -d "$c" ] && { SEED=$c; break; }; done
  [ -n "$SEED" ] || { echo "[filler-sync] no seed install (gamerun/install, golden-install, seed-install all missing)"; exit 1; }
  cp -al "$SEED" $I; mkdir -p $I/scripts
  for f in $I/*; do
    [ -f "$f" ] && [ "$(basename "$f")" != mc2 ] && { cp -p "$f" "$f.tmp"; mv -f "$f.tmp" "$f"; }
  done
  if [ -d $I/cache ]; then cp -a $I/cache $I/cache.new; rm -rf $I/cache; mv $I/cache.new $I/cache; fi
  rm -rf $I/debug_state; mkdir -p $I/debug_state
fi
cp build64-ninja/mc2 $I/mc2.new && mv -f $I/mc2.new $I/mc2
rm -rf $I/shaders.new; mkdir -p $I/shaders.new
(cd shaders && tar cf - --exclude=./fixtures .) | tar xf - -C $I/shaders.new
mkdir -p $I/shaders.new/vulkan; cp build64-ninja/shaders/vulkan/*.spv $I/shaders.new/vulkan/
rm -rf $I/shaders.old; [ -d $I/shaders ] && mv $I/shaders $I/shaders.old; mv $I/shaders.new $I/shaders; rm -rf $I/shaders.old
mkdir -p $I/scripts   # an install older than console_child.py has no scripts/: the cp below failed and current_sha never advanced (box-health-3)
[ -f scripts/console_child.py ] && { cp scripts/console_child.py $I/scripts/console_child.py.new; mv -f $I/scripts/console_child.py.new $I/scripts/console_child.py; }
echo "$PORT" > $F/current_port
echo "$SHA" > $F/current_sha.tmp; mv -f $F/current_sha.tmp $F/current_sha
echo "[filler-sync] done $SHA"

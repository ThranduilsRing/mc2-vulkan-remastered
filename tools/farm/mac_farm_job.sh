#!/bin/zsh
# Mac farm job: build origin/main at <sha>, run the direct + via-menu smoke, then a GPU-timestamp perf measure.
# Started DETACHED (nohup) by tools/ops/farm_feeder.py (ClaudeWatch farm feeder); recipe = the farm agent's mac_build.sh / mac_smoke.sh.
# usage: mac_farm_job.sh <full-sha>     source arrives as ~/mc2-lanes/farm-feeder/in.bundle (a git bundle of refs/remotes/origin/main)
# Result: ~/mc2-lanes/farm-feeder/last-result.txt = "<sha8> PASS|FAIL build=<rc> direct=<rc> menu=<rc> perf=<rc>..." (written last), logs in results/<sha8>/.
# Stays inside ~/mc2-lanes/farm-feeder; the stock install is only symlinked, the seed run dir is only read.
export PATH=/opt/homebrew/bin:$PATH
SHA=$1; S=${SHA[1,8]}
W=~/mc2-lanes/farm-feeder; RES=$W/results/$S; mkdir -p $RES
echo "$$ $S" > $W/RUNNING
trap 'rm -f $W/RUNNING' EXIT
SDK=~/mc2/sdk/macOS; G=~/Games/MC2-Remastered; SEED=~/mc2-lanes/mac-main-check-1/run
[ -d $W/src/.git ] || git init -q $W/src
cd $W/src || exit 1
git config filter.lfs.required false; git config filter.lfs.smudge cat; git config filter.lfs.process ""; git config filter.lfs.clean cat
git fetch -q $W/in.bundle +refs/remotes/origin/main:refs/farm/main && git checkout -q -f --detach $SHA || { echo "$S FAIL checkout" > $W/last-result.txt; exit 1; }
CXXI="-isystem $(xcrun --show-sdk-path)/usr/include/c++/v1"
{
cmake --preset macos-arm64 -B ../build -DCMAKE_CXX_FLAGS="$CXXI" -DCMAKE_OBJCXX_FLAGS="$CXXI" -DMC2_BUILD_TESTS=OFF -DMC2_DXC=$SDK/bin/dxc -DMC2_GLSLANG_VALIDATOR=$SDK/bin/glslangValidator -DMC2_GLSLC=$SDK/bin/glslc -DMC2_SLANGC=$SDK/bin/slangc -DMC2_SPIRV_CROSS=$SDK/bin/spirv-cross -DMC2_SPIRV_OPT=$SDK/bin/spirv-opt -DVulkan_INCLUDE_DIR=$SDK/include -DVulkan_LIBRARY=$SDK/lib/libvulkan.dylib -DVulkan_GLSLC_EXECUTABLE=$SDK/bin/glslc -DVulkan_GLSLANG_VALIDATOR_EXECUTABLE=$SDK/bin/glslangValidator \
  && nice -n 10 cmake --build ../build --target mc2 -j6
} > $RES/build.log 2>&1
BRC=$?
if [ $BRC -ne 0 ]; then echo "$S FAIL build=$BRC" > $W/last-result.txt; exit 1; fi
B=$W/build; R=$W/run; rm -rf $R; mkdir -p $R/shaders/vulkan
cp $B/mc2 $B/crashpad_handler $R/; cp $B/shaders/vulkan/*.spv $R/shaders/vulkan/
for d in assets data lib paks vulkan; do ln -s $G/$d $R/$d; done
# SEED-PREFS-BEGIN (tests extract this block): the seed run dir can vanish; fall back to the stock install's cfg files
PSRC=$SEED
if [ ! -d "$SEED" ]; then PSRC=$G; echo "mac_farm_job: seed dir $SEED missing, seeding prefs from stock install $G" | tee -a $RES/build.log; fi
for f in hiprefs.cfg minprefs.cfg orgprefs.cfg prefs.cfg system.cfg; do cp "$PSRC/$f" $R/ 2>/dev/null || echo "mac_farm_job: no $f in $PSRC" | tee -a $RES/build.log; done
# SEED-PREFS-END
mkdir -p $R/mods
export DYLD_LIBRARY_PATH=$R/lib VK_DRIVER_FILES=$R/vulkan/icd.d/libkosmickrisp_icd.json SDL_VULKAN_LIBRARY=$R/lib/libvulkan.1.dylib SDL_MAC_BACKGROUND_APP=1
cd $R
env MC2_DEV=1 MC2_LOG=1 MC2_SMOKE_MODE=1 MC2_HEARTBEAT=1 ./mc2 --mission mc2_01 --duration 30 > $RES/direct.log 2>&1; DRC=$?
cd $W/src
MC2_SMOKE_ARTIFACT_ROOT=$RES/smoke PYTHONPATH=~/mc2/python python3.13 scripts/run_smoke.py --via-menu --skip-intro --keep-logs --duration 30 --exe $R/mc2 > $RES/menu.log 2>&1; MRC=$?
cd $R
PERF=""
for m in mc2_01 mc2_10; do
  env MC2_DEV=1 MC2_LOG=1 MC2_SMOKE_MODE=1 MC2_VK_GPU_TIMESTAMPS=1 ./mc2 --mission $m --duration 30 > $RES/perf-$m.log 2>&1; PRC=$?
  PERF="$PERF perf-$m=$PRC passes=$(grep -c 'VK_GPU_PASSES v1' $RES/perf-$m.log)"
done
V=PASS; [ $DRC -ne 0 -o $MRC -ne 0 ] && V=FAIL
echo "$S $V build=0 direct=$DRC menu=$MRC$PERF" > $W/last-result.txt
# DISK-HYGIENE (owner 12-13: the farm leaked ~12 GB on the Mac): drop the consumed bundle, prune fetched history, keep only the last 5 results.
rm -f $W/in.bundle
rm -rf ~/.local/share/mechcommander2/cache ~/.cache/mechcommander2   # game shader/shadow caches regrow ~3 GB per run
cd $W/src && git reflog expire --expire=now --all && git gc -q --prune=now
cd $W/results && ls -1t | tail -n +6 | while read d; do rm -rf "$W/results/$d"; done

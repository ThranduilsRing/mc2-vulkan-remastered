# Native Linux

## Local build and test ratchet

From a clean checkout on WSL Ubuntu-24.04 ext4, run `bash scripts/ci_linux.sh`.
It installs missing apt dependencies (sudo required), builds `mc2` and `mc2_tests`
with Clang 20/libc++, RelWithDebInfo and three jobs, then runs doctest and the
explicit portable pytest subset. Dependencies mirror `vcpkg.json`; install the
shader toolchain versions below under `~/toolchains` first. Override
`Vulkan_INCLUDE_DIR`, `MC2_DXC` and `MC2_SLANGC` for another toolchain location.
Clone a local Git bundle into WSL, then materialize LFS objects from the local
repository's object store; Windows worktree `.git` paths cannot be resolved by
WSL Git. Never build in or modify the Windows worktree through WSL. Retain the complete
script log as the ratchet receipt; any failing command fails the run.

Future runner plan (local now; hosted infrastructure requires owner authorization):
1. Allocate an Ubuntu 24.04 worker with an ext4 workspace.
2. Provision Clang 20, libc++, lld and the script's apt dependencies.
3. Pin Vulkan-Headers 1.4.350, DXC 1.9.2609 and Slang 2026.20.
4. Materialize the full repository history and vendor assets.
5. Run `bash scripts/ci_linux.sh` on each candidate commit.
6. Limit Ninja to three concurrent jobs per worker.
7. Preserve the build, doctest and pytest log with its commit SHA.
8. Provision an isolated stock-derived game install for lavapipe.
9. Run the existing Linux determinism harness and retain its receipts.
10. Require the green Linux receipt alongside the Windows merge proofs.

Build on a Linux filesystem (WSL ext4, not `/mnt/a`). Keep a full Git history and
materialized LFS/vendor assets: launch provenance checks require Git ancestry.
The tested toolchain is Clang/libc++ 20, lld, Vulkan-Headers 1.4.350,
DXC 1.9.2609 and Slang 2026.20. SDL3, SDL3_mixer and SDL3_ttf are not system
packages: the first configure runs `scripts/provision_deps.py`, which builds the
versions pinned in `3rdparty/vcpkg.json` through vcpkg into a shared directory
(`MC2_DEPS`, default `~/.cache/mc2-deps`). That build needs `git`, `curl`, `zip`,
`unzip`, `pkg-config`, autoconf, automake, libtool and network access. Install
system development packages for zlib, FFmpeg
(avformat/avcodec/avutil/swscale/swresample), libvulkan, libcurl, plus CMake 3.25
or later, Ninja, glslang-tools and spirv-cross; `scripts/ci_linux.sh` has the
exact apt list. Set `JOBS` to the lane allocation.

```sh
cmake -S . -B build64-ninja -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 \
  -DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld \
  -DVulkan_INCLUDE_DIR="$HOME/toolchains/vulkan/include" \
  -DMC2_DXC="$HOME/toolchains/dxc/bin/dxc" \
  -DMC2_SLANGC="$HOME/toolchains/slang/bin/slangc"
nice -n 10 ninja -C build64-ninja -j"$JOBS" mc2
cmake -S tests/unit -B build64-tests -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_FLAGS=-stdlib=libc++ \
  -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld
nice -n 10 ninja -C build64-tests -j"$JOBS" mc2_tests
nice -n 10 ./build64-tests/mc2_tests
```

Set `INSTALL` and `PROOF_DIR` to the lane's assigned install and proof paths.
Deploy committed HEAD into one explicit stock-derived install with
`python3 scripts/deploy_payload.py "$INSTALL" --target game --ninja --allow-new-target --classic-assets`.
The crash dialog and socket dev shell remain Windows-only. Linux uses
SDL Vulkan surfaces and Tracy's monotonic clock for guests without invariant TSC.

Install Xvfb, mesa-vulkan-drivers and Python pytest/psutil. Then run through the harness:

```sh
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json LP_NUM_THREADS=4 \
OMP_NUM_THREADS=1 SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy \
nice -n 10 xvfb-run -a python3 tools/sim_determinism.py check mc2_10 \
  --install "$INSTALL" --sim-speed 4 --out "$PROOF_DIR"
```

Linux chains are pinned separately from the Windows ones; no Linux baselines are committed under `tests/smoke/sim_determinism/` yet.
The Linux fixture selects 320x180, Potato shadows and no spatial AA for software
rendering. Its vegetation smoke floors are inapplicable; the determinism tool
still requires 300 contiguous ticks, seed/data identity and every simulation digest.
Use the committed stock-plus-overlay data pin. Extra texture `.cookstamp` receipts
in a seed install change its data identity; restore the pinned dataset before recording.

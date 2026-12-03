#!/usr/bin/env bash
# Local Linux ratchet; run from an isolated, clean checkout on a Linux filesystem.
set -euo pipefail
cd "$(dirname "$0")/.."
test "$(uname -s)" = Linux
test -z "$(git status --porcelain)" || { echo 'A clean checkout is required.' >&2; exit 1; }
echo "Linux ratchet HEAD=$(git rev-parse HEAD)"
# Mirrors vcpkg.json with Ubuntu development packages; shader tools are pinned in docs/linux-build.md.
packages=(clang-20 libc++-20-dev libc++abi-20-dev lld cmake ninja-build pkg-config curl zip unzip
  autoconf autoconf-archive automake libtool
  zlib1g-dev libavformat-dev
  libavcodec-dev libavutil-dev libswscale-dev libswresample-dev libvulkan-dev
  libcurl4-openssl-dev glslang-tools spirv-cross python3-pytest python3-pytest-xdist python3-psutil python3-scipy python3-numpy python3-pil python3-venv
  xvfb mesa-vulkan-drivers)
missing=()
for package in "${packages[@]}"; do
  dpkg-query -W -f='${Status}' "$package" 2>/dev/null | grep -q 'install ok installed' || missing+=("$package")
done
if ((${#missing[@]})); then
  sudo apt-get update
  sudo apt-get install -y "${missing[@]}"
fi
python3 scripts/provision_deps.py
common=(-G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++-20
  -DCMAKE_CXX_FLAGS=-stdlib=libc++ -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld)
cmake -S . -B build64-ninja "${common[@]}" -DCMAKE_C_COMPILER=clang-20 \
  -DVulkan_INCLUDE_DIR="${Vulkan_INCLUDE_DIR:-$HOME/toolchains/vulkan/include}" \
  -DMC2_DXC="${MC2_DXC:-$HOME/toolchains/dxc/bin/dxc}" \
  -DMC2_SLANGC="${MC2_SLANGC:-$HOME/toolchains/slang/bin/slangc}"
cmake --build build64-ninja --target mc2 --parallel 3
echo 'PASS Linux mc2 build'
cmake -S tests/unit -B build64-tests "${common[@]}"
cmake --build build64-tests --target mc2_tests --parallel 3
./build64-tests/mc2_tests
python3 -m venv --system-site-packages build64-tests/python-venv
build64-tests/python-venv/bin/pip install pygltflib pefile opencv-python-headless meshoptimizer
ln -sf "$(command -v clang++-20)" build64-tests/python-venv/bin/clang++
export PATH="$PWD/build64-tests/python-venv/bin:$PATH"
python -m pytest -q -n 3 scripts/tests
bash scripts/box_contracts.sh --rows "^(background_launch|cxx17_ratchet)$" -j3
echo 'PASS Linux build, doctest and scripts pytest and portable contracts'

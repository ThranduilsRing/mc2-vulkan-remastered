#!/usr/bin/env bash
# FFmpeg for the Linux package: the same LGPL 2.1+ build as macOS (scripts/macos/build_release_deps.sh), shared libraries.
# It ships in lib/, so the game does not depend on the FFmpeg version of the distribution.   Usage: build_release_ffmpeg.sh PREFIX WORKDIR
set -euo pipefail
PREFIX=$1; WORK=$2
VERSION=9.1
SHA256=1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433
mkdir -p "$WORK"; cd "$WORK"
curl -fsSLO "https://ffmpeg.org/releases/ffmpeg-$VERSION.tar.xz"
echo "$SHA256  ffmpeg-$VERSION.tar.xz" | sha256sum -c -
tar -xJf "ffmpeg-$VERSION.tar.xz"; cd "ffmpeg-$VERSION"
./configure --prefix="$PREFIX" --enable-shared --disable-static --disable-programs --disable-doc --disable-autodetect \
    --disable-gpl --disable-nonfree --disable-network --disable-avdevice --disable-avfilter --disable-debug --enable-pthreads
make -j"$(nproc)"
make install
for part in GPL VERSION3 NONFREE; do grep -q "^#define CONFIG_$part 0" config.h; done

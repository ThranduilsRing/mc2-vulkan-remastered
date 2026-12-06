#!/usr/bin/env bash
# Build the two third-party libraries the macOS release bundles with a licence-clean configuration, from pristine
# upstream sources, into a private prefix (default ~/mc2/relprefix). Run on the Apple Silicon Mac, then point
# `build_release_macos.py bundle --lib-dir PREFIX/lib` and the engine build (-DCMAKE_PREFIX_PATH / PKG_CONFIG_PATH) at it.
#
#   FFmpeg 9.1 (libavutil 61.19.100, libavcodec 63.24.100, libavformat 63.16.100, libswresample 7.6.100,
#   libswscale 10.5.100): the LGPL v2.1-or-later build. No --enable-gpl, no --enable-version3, no --enable-nonfree and
#   no external codec library (no x264, x265, lame, libvpx or readline), so the licence reported by avutil_license()
#   is "LGPL version 2.1 or later". Decoding uses FFmpeg's native decoders plus the Apple VideoToolbox/AudioToolbox
#   frameworks. Shared libraries, so a user can replace them with an API-compatible build.
#
#   SDL3_mixer 3.2.6 (zlib licence): the minimal build. SDL3_mixer's own bundled decoders only (dr_flac, dr_mp3,
#   stb_vorbis, WAV/AIFF/VOC/AU); no libFLAC, libvorbisfile, opus, mpg123, wavpack, libxmp, game-music-emu, fluidsynth,
#   timidity. It links only SDL3 and libSystem.
#
# These are the options of the libraries that shipped in the first macOS tarball, recovered from that prefix:
# avutil_configuration() and lib/cmake/SDL3_mixer/SDL3_mixerConfig.cmake.
#
# Usage: build_release_deps.sh [PREFIX] [WORKDIR]     (SDL3 >= 3.4.0 must be installed: brew install sdl3)
set -euo pipefail

export PATH="/opt/homebrew/bin:$PATH"   # cmake and ninja come from Homebrew; a non-interactive ssh shell lacks it
PREFIX="${1:-$HOME/mc2/relprefix}"
WORK="${2:-$HOME/mc2/scratch-deps}"
JOBS="${JOBS:-$(sysctl -n hw.ncpu)}"
SDL3_PREFIX="${SDL3_PREFIX:-/opt/homebrew/opt/sdl3}"

FFMPEG_VERSION=9.1
FFMPEG_URL="https://ffmpeg.org/releases/ffmpeg-${FFMPEG_VERSION}.tar.xz"
FFMPEG_SHA256=1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433
MIXER_VERSION=3.2.6
MIXER_URL="https://github.com/libsdl-org/SDL_mixer/releases/download/release-${MIXER_VERSION}/SDL3_mixer-${MIXER_VERSION}.tar.gz"
MIXER_SHA256=21ae2d101350e0aae075383c01a51aa5a66f18bf87181fd83df1707926b50569

mkdir -p "$WORK" "$PREFIX"

fetch() {  # url sha256 file
    [ -f "$WORK/$3" ] || curl -fsSL -o "$WORK/$3" "$1"
    echo "$2  $WORK/$3" | shasum -a 256 -c -
}

fetch "$FFMPEG_URL" "$FFMPEG_SHA256" "ffmpeg-${FFMPEG_VERSION}.tar.xz"
fetch "$MIXER_URL" "$MIXER_SHA256" "SDL3_mixer-${MIXER_VERSION}.tar.gz"

# --- FFmpeg (LGPL 2.1+) -----------------------------------------------------------------------------------------
rm -rf "$WORK/ffmpeg-${FFMPEG_VERSION}"
tar -xJf "$WORK/ffmpeg-${FFMPEG_VERSION}.tar.xz" -C "$WORK"
(
    cd "$WORK/ffmpeg-${FFMPEG_VERSION}"
    ./configure --prefix="$PREFIX" --enable-shared --disable-static --disable-programs --disable-doc \
        --disable-autodetect --disable-gpl --disable-nonfree --disable-network --disable-avdevice --disable-avfilter \
        --disable-debug --enable-pthreads --enable-videotoolbox --enable-audiotoolbox --enable-neon
    make -j"$JOBS"
    make install
)

# --- SDL3_mixer (zlib, bundled decoders only) -------------------------------------------------------------------
rm -rf "$WORK/SDL3_mixer-${MIXER_VERSION}" "$WORK/mixer-build"
tar -xzf "$WORK/SDL3_mixer-${MIXER_VERSION}.tar.gz" -C "$WORK"
cmake -S "$WORK/SDL3_mixer-${MIXER_VERSION}" -B "$WORK/mixer-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_PREFIX_PATH="$SDL3_PREFIX" \
    -DBUILD_SHARED_LIBS=ON -DSDLMIXER_VENDORED=OFF -DSDLMIXER_DEPS_SHARED=OFF \
    -DSDLMIXER_FLAC_LIBFLAC=OFF -DSDLMIXER_GME=OFF -DSDLMIXER_MOD=OFF -DSDLMIXER_MP3_MPG123=OFF -DSDLMIXER_MIDI=OFF \
    -DSDLMIXER_OPUS=OFF -DSDLMIXER_VORBIS_VORBISFILE=OFF -DSDLMIXER_VORBIS_TREMOR=OFF -DSDLMIXER_WAVPACK=OFF \
    -DSDLMIXER_TESTS=OFF -DSDLMIXER_EXAMPLES=OFF -DSDLMIXER_INSTALL=ON
cmake --build "$WORK/mixer-build" -j"$JOBS"
cmake --install "$WORK/mixer-build"

# --- Verify: licence strings and no leaked Homebrew dependency ---------------------------------------------------
cat > "$WORK/verify_license.c" <<'EOF'
#include <stdio.h>
const char *avutil_license(void), *avutil_configuration(void), *avcodec_license(void), *avformat_license(void),
           *swresample_license(void), *swscale_license(void);
int main(void) {
    printf("avutil: %s\navcodec: %s\navformat: %s\nswresample: %s\nswscale: %s\nconfiguration: %s\n", avutil_license(),
           avcodec_license(), avformat_license(), swresample_license(), swscale_license(), avutil_configuration());
    return 0;
}
EOF
cc "$WORK/verify_license.c" -o "$WORK/verify_license" -L"$PREFIX/lib" -lavutil -lavcodec -lavformat -lswresample -lswscale
DYLD_LIBRARY_PATH="$PREFIX/lib" "$WORK/verify_license" | tee "$WORK/license-report.txt"
if ! grep -q '^avutil: LGPL version 2.1 or later' "$WORK/license-report.txt" || grep -Eq 'enable-(gpl|version3|nonfree)|libx26[45]' "$WORK/license-report.txt"; then
    echo "[deps] FAIL: FFmpeg is not the LGPL 2.1+ build" >&2; exit 1
fi
# Only SDL3 (a Homebrew install name the bundle step retargets) and system libraries may appear for SDL3_mixer.
if otool -L "$PREFIX"/lib/libSDL3_mixer.*.*.dylib | tail -n +2 | grep -v -E '@rpath/libSDL3_mixer|/opt/homebrew/opt/sdl3/|/usr/lib/|/System/'; then
    echo "[deps] FAIL: SDL3_mixer links a library beyond SDL3" >&2; exit 1
fi
echo "[deps] OK: FFmpeg ${FFMPEG_VERSION} LGPL 2.1+, SDL3_mixer ${MIXER_VERSION} minimal, prefix $PREFIX"

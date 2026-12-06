#!/bin/bash
# Builds bcenc (Linux, the vast box) from pinned upstream sources: bc7enc_rdo (bc7e ISPC BC7 + rgbcx BC5) and the ISPC compiler.
# usage: build.sh <work dir>   -> <work dir>/bcenc
# WHY pinned: the encoder bytes are part of the cook's cache key (bc_cook.encoder_id); a moving upstream would silently change them.
set -euo pipefail
WORK=${1:?work dir}
BC7ENC_REV=${BC7ENC_REV:-}   # a commit sha; empty = whatever the clone checked out (recorded in bcenc.rev)
ISPC_VER=1.24.0
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$WORK"; cd "$WORK"
[ -d bc7enc_rdo ] || git clone -q https://github.com/richgel999/bc7enc_rdo.git
[ -z "$BC7ENC_REV" ] || git -C bc7enc_rdo checkout -q "$BC7ENC_REV"
git -C bc7enc_rdo rev-parse HEAD > bcenc.rev
if [ ! -x ispc-v$ISPC_VER-linux/bin/ispc ]; then
  curl -sL -o ispc.tgz https://github.com/ispc/ispc/releases/download/v$ISPC_VER/ispc-v$ISPC_VER-linux.tar.gz
  tar xzf ispc.tgz
fi
ISPC=$PWD/ispc-v$ISPC_VER-linux/bin/ispc
cd bc7enc_rdo
$ISPC -O2 bc7e.ispc -o bc7e.o -h bc7e_ispc.h --target=avx2-i32x8 --pic --opt=disable-assertions   # one target and no fast-math: the same bytes on every host
g++ -O2 -std=c++17 -fno-strict-aliasing -I. "$HERE/bcenc.cpp" rgbcx.cpp bc7e*.o -o "$WORK/bcenc"
echo "built $WORK/bcenc from $(cat "$WORK/bcenc.rev")"

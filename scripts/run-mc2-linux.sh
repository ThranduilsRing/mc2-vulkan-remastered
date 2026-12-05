#!/bin/sh
# Starts MechCommander 2 from the folder this script sits in; needs no Python.
set -eu
cd -- "$(dirname -- "$0")"
if [ ! -x ./mc2 ]; then
    echo "run-mc2: ./mc2 is missing or not executable (extract the whole tarball and keep its permissions)." >&2
    exit 1
fi
# The game is Vulkan only and the host supplies the loader; say so plainly instead of dying on a linker error.
if command -v ldconfig >/dev/null 2>&1 && ! ldconfig -p 2>/dev/null | grep -q 'libvulkan\.so\.1'; then
    echo "run-mc2: the Vulkan loader (libvulkan.so.1) was not found; install your distribution's vulkan loader and GPU driver package." >&2
fi
exec ./mc2 "$@"

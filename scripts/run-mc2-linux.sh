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
missing=$(ldd ./mc2 2>/dev/null | awk '/not found/ {print $1}' | sort -u)
if [ -n "$missing" ]; then
    echo "run-mc2: these system libraries are missing; install them with your package manager:" $missing >&2
    ! command -v notify-send >/dev/null 2>&1 || notify-send "MechCommander 2" "Missing system libraries: $missing" || true
    exit 1
fi
exec ./mc2 "$@"

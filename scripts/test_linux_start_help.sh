#!/bin/sh
# Checks run-mc2's start message with a fake ldd and os-release: old glibc, missing libraries, no Vulkan driver, in three distributions.
set -eu
repo=$(cd -- "$(dirname -- "$0")" && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sh -n "$repo/run-mc2-linux.sh"
sh -n "$repo/unix/install.sh"
pkg=$work/pkg
mkdir -p "$pkg" "$work/drm/card0/device"
cp "$repo/run-mc2-linux.sh" "$pkg/run-mc2-linux.sh"
mkdir "$pkg/mc2" "$pkg/lib"
for lib in libavcodec.so.63 libavformat.so.63 libavutil.so.61 libswresample.so.7 libswscale.so.10; do printf 'x' > "$pkg/lib/$lib"; done
printf '0x1002\n' > "$work/drm/card0/device/vendor"
cat > "$work/ldd.sh" <<'EOF'
#!/bin/sh
if [ "${1:-}" = "--version" ]; then echo "ldd (GNU libc) 2.35"; else printf '%s\n' "$FAKE_LDD"; fi
EOF
cat > "$work/notify.sh" <<'EOF'
#!/bin/sh
printf '%s\n' "$2" > "$NOTIFY_OUT"
EOF
code=0
check() { # os-release text | ldd output | has ICD | expected words (space list)
    printf '%s' "$1" > "$work/os-release"
    printf '%s' "$2" > "$work/ldd.out"
    rm -f "$work/icd/driver.json"; mkdir -p "$work/icd"; [ "$3" = no ] || printf '{}\n' > "$work/icd/driver.json"
    rm -f "$work/notify.txt"
    rc=0
    env MC2_LDD="sh $work/ldd.sh" MC2_NOTIFY_SEND="sh $work/notify.sh" \
        MC2_OS_RELEASE="$work/os-release" MC2_VULKAN_ICD_DIRS="$work/icd" MC2_DRM_DIR="$work/drm" \
        FAKE_LDD="$(cat "$work/ldd.out")" NOTIFY_OUT="$work/notify.txt" \
        sh "$pkg/run-mc2-linux.sh" 2>"$work/err.txt" || rc=$?
    [ "$rc" -ne 0 ] || { echo "FAIL exit zero: $4"; code=1; return; }
    for word in $4; do
        grep -qF -- "$word" "$work/err.txt" || { echo "FAIL '$word' not in: $(cat "$work/err.txt")"; code=1; }
    done
    grep -qF -- "$(cat "$work/notify.txt")" "$work/err.txt" || { echo "FAIL notify text: $(cat "$work/err.txt")"; code=1; }
}
old="./mc2: /lib/x86_64-linux-gnu/libc.so.6: version \`GLIBC_2.38' not found (required by ./mc2)"
for osr in 'ID=ubuntu
' 'ID=fedora
' 'ID=arch
'; do
    check "$osr" "$old" yes "2.38 2.35 Ubuntu Debian Fedora Proton"
done
check 'ID=ubuntu
' 'libcurl.so.4 => not found
' yes "missing libraries libcurl.so.4 sudo apt libcurl4t64"
check 'ID=fedora
' 'libcurl.so.4 => not found
' yes "missing libraries libcurl.so.4 sudo dnf vulkan-loader libcurl"
check 'ID=arch
' 'libcurl.so.4 => not found
' yes "missing libraries libcurl.so.4 sudo pacman vulkan-icd-loader gcc-libs mesa"
check 'ID=ubuntu
' 'libvulkan.so.1 => not found
' yes "no Vulkan driver AMD sudo apt libvulkan1 mesa-vulkan-drivers"
check 'ID=fedora
' 'libvulkan.so.1 => not found
' yes "no Vulkan driver AMD sudo dnf vulkan-loader mesa-vulkan-drivers"
check 'ID=arch
' 'libvulkan.so.1 => not found
' yes "no Vulkan driver AMD sudo pacman vulkan-icd-loader mesa"
# A package without one bundled FFmpeg library says to extract it again.
rm "$pkg/lib/libavformat.so.63"
check 'ID=ubuntu
' '' yes "lib/libavformat.so.63 Extract"
printf 'x' > "$pkg/lib/libavformat.so.63"
# A working system passes, also with the driver file only under the user's XDG_DATA_HOME, and a missing driver file only warns.
printf 'ID=ubuntu\n' > "$work/os-release"
rm -f "$work/icd/driver.json"
mkdir -p "$work/xdg/vulkan/icd.d"; printf '{}\n' > "$work/xdg/vulkan/icd.d/driver.json"
for xdg in "$work/xdg" "$work/nothing"; do
    rc=0
    env MC2_LDD="sh $work/ldd.sh" MC2_NOTIFY_SEND="sh $work/notify.sh" MC2_OS_RELEASE="$work/os-release" \
        MC2_VULKAN_ICD_DIRS="$work/icd" MC2_DRM_DIR="$work/drm" XDG_DATA_HOME="$xdg" XDG_DATA_DIRS="$work/nothing" \
        FAKE_LDD="" NOTIFY_OUT="$work/notify.txt" sh "$pkg/run-mc2-linux.sh" --check-system 2>"$work/err.txt" || rc=$?
    [ "$rc" -eq 0 ] || { echo "FAIL working system refused: $(cat "$work/err.txt")"; code=1; }
done
grep -q "no Vulkan driver file" "$work/err.txt" || { echo "FAIL no warning without driver file"; code=1; }
exit $code

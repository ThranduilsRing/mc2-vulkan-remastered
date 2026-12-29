#!/bin/sh
# Starts MechCommander 2 from the folder this script sits in; needs no Python.
set -eu
cd -- "$(dirname -- "$0")"
# A start while the update helper is at work waits for it (a note after 5 s, MC2_UPDATE_WAIT seconds at most, 600 by default): no file is
# put in place under a running game, and no second installer starts. A helper that has died leaves no wait: its pid counts only when
# helper.pid is under a day old (the pid may name a stranger later) and the process is an update script.
if [ "${1:-}" != "--check-system" ]; then
    waited=0
    while :; do
        live=
        if [ -n "$(find .mc2-update/helper.pid -mmin -1440 2>/dev/null)" ]; then
            for hp in $(cat .mc2-update/helper.pid 2>/dev/null); do
                case $hp in ""|*[!0-9]*) continue ;; esac
                kill -0 "$hp" 2>/dev/null || continue
                hargs=$(ps -o args= -p "$hp" 2>/dev/null || true)
                case $hargs in
                    *apply_update*|*install.sh*) live=1 ;;
                    "") live=1 ;;   # no answer from ps: the pid is taken for the helper
                esac
            done
        fi
        [ -n "$live" ] || break
        if [ "$waited" -ge "${MC2_UPDATE_WAIT:-600}" ]; then
            echo "run-mc2: the update is still running, so the game was not started. Start it again when the update has finished." >&2
            exit 1
        fi
        [ "$waited" -ne 5 ] || echo "run-mc2: the update is still running; waiting for it to finish." >&2
        sleep 1; waited=$((waited + 1))
    done
fi
# An update that was interrupted after its files were copied is finished first (install.sh puts each file in place by rename).
if [ "${1:-}" != "--check-system" ] && { [ -f .mc2-new/.ready ] || [ "$(sed -n 1p .mc2-update/state.txt 2>/dev/null)" = applying ]; }; then
    finisher=.mc2-new/install.sh; [ -f "$finisher" ] || finisher=install.sh
    if ! sh "$finisher" --finish --game "$PWD" >/dev/null 2>&1; then
        echo "run-mc2: the interrupted update could not be finished, so the game was not started." >&2
        exit 1
    fi
fi
if [ ! -x ./mc2 ]; then
    echo "run-mc2: ./mc2 is missing or not executable (extract the whole tarball and keep its permissions)." >&2
    exit 1
fi

check_only=
if [ "${1:-}" = "--check-system" ]; then
    check_only=1
    shift
fi

ldd_cmd=${MC2_LDD:-ldd}
notify_cmd=${MC2_NOTIFY_SEND:-notify-send}
os_release=${MC2_OS_RELEASE:-/etc/os-release}
drm_dir=${MC2_DRM_DIR:-/sys/class/drm}
icd_dirs=${MC2_VULKAN_ICD_DIRS:-/usr/share/vulkan/icd.d /etc/vulkan/icd.d /usr/local/share/vulkan/icd.d}

fail() {
    printf 'run-mc2: %s\n' "$1" >&2
    if command -v ${notify_cmd%% *} >/dev/null 2>&1; then
        $notify_cmd "MechCommander 2" "$1" >/dev/null 2>&1 || true
    fi
    exit 1
}

distro_id=$(sed -n 's/^ID=//p' "$os_release" 2>/dev/null | tr -d '"' | head -n1)
distro_like=$(sed -n 's/^ID_LIKE=//p' "$os_release" 2>/dev/null | tr -d '"' | head -n1)
case " $distro_id $distro_like " in
    *" ubuntu "*|*" debian "*|*" linuxmint "*|*" pop "*) family=apt ;;
    *" fedora "*|*" rhel "*|*" centos "*|*" rocky "*) family=dnf ;;
    *" arch "*|*" manjaro "*) family=pac ;;
    *) family= ;;
esac

gpu=
vendor=$(cat "$drm_dir"/card*/device/vendor 2>/dev/null | head -n1 || true)
case $vendor in
    0x1002*) gpu=AMD ;;
    0x10de*) gpu=NVIDIA ;;
    0x8086*) gpu=Intel ;;
esac
case $family:$gpu in
    apt:NVIDIA) driver=nvidia-driver ;;
    apt:*) driver=mesa-vulkan-drivers ;;
    dnf:NVIDIA) driver=akmod-nvidia ;;
    dnf:*) driver=mesa-vulkan-drivers ;;
    pac:NVIDIA) driver=nvidia ;;
    pac:*) driver=mesa ;;
    *) driver="your GPU driver" ;;
esac

package_cmd() {
    case $family in
        apt) printf 'sudo apt install libvulkan1 libcurl4t64 libatomic1 %s' "$driver" ;;
        dnf) printf 'sudo dnf install vulkan-loader libcurl libatomic %s' "$driver" ;;
        pac) printf 'sudo pacman -S --needed vulkan-icd-loader curl gcc-libs %s' "$driver" ;;
        *) printf 'install the Vulkan loader, libcurl, libatomic and %s' "$driver" ;;
    esac
}
vulkan_cmd() {
    case $family in
        apt) printf 'sudo apt install libvulkan1 %s' "$driver" ;;
        dnf) printf 'sudo dnf install vulkan-loader %s' "$driver" ;;
        pac) printf 'sudo pacman -S --needed vulkan-icd-loader %s' "$driver" ;;
        *) printf 'install the Vulkan loader and %s' "$driver" ;;
    esac
}

for bundled in libavcodec.so.63 libavformat.so.63 libavutil.so.61 libswresample.so.7 libswscale.so.10; do
    if [ ! -s "lib/$bundled" ]; then
        fail "the bundled library lib/$bundled is missing. Extract the whole tarball again into an empty folder."
    fi
done

ldd_out=$($ldd_cmd ./mc2 2>&1 || true)
glibc_needed=$(printf '%s\n' "$ldd_out" | sed -n "s/.*GLIBC_\([0-9][0-9.]*\)' not found.*/\1/p" | sort -V -u | tail -n1)
if [ -n "$glibc_needed" ]; then
    glibc_have=$($ldd_cmd --version 2>/dev/null | awk 'NR==1 {print $NF}' || true)
    fail "this system is too old to run the game: it needs glibc $glibc_needed, found glibc ${glibc_have:-unknown}. Ubuntu 24.04, Debian 13, Fedora 39 or newer work, or run the Windows version through Proton."
fi

if [ -n "$gpu" ]; then card="your $gpu card"; else card="your graphics card"; fi
# The loader result comes from ldd, which sees LD_LIBRARY_PATH like the game does.
if printf '%s\n' "$ldd_out" | grep -q 'libvulkan\.so\.1.*not found'; then
    fail "no Vulkan driver: the Vulkan loader (libvulkan.so.1) was not found for $card. Install it with: $(vulkan_cmd)"
fi

# Driver files are searched where the Vulkan loader searches; a miss only warns, the loader has the last word.
have_icd=
if [ -n "${VK_DRIVER_FILES:-}" ] && [ -e "${VK_DRIVER_FILES%%:*}" ]; then have_icd=1; fi
if [ -n "${VK_ICD_FILENAMES:-}" ] && [ -e "${VK_ICD_FILENAMES%%:*}" ]; then have_icd=1; fi
if [ -z "$have_icd" ]; then
    search="${XDG_DATA_HOME:-${HOME:-/nonexistent}/.local/share}:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}:${XDG_CONFIG_HOME:-${HOME:-/nonexistent}/.config}:${XDG_CONFIG_DIRS:-/etc/xdg}"
    for d in $icd_dirs $(printf '%s' "$search" | tr ':' ' '); do
        if ls "$d"/*.json >/dev/null 2>&1 || ls "$d"/vulkan/icd.d/*.json >/dev/null 2>&1; then have_icd=1; break; fi
    done
fi
if [ -z "$have_icd" ]; then
    printf 'run-mc2: no Vulkan driver file was found for %s. If the game does not start, install it with: %s\n' "$card" "$(vulkan_cmd)" >&2
fi

missing=$(printf '%s\n' "$ldd_out" | awk '/not found/ {print $1}' | sort -u | tr '\n' ' ')
missing=${missing% }
if [ -n "$missing" ]; then
    fail "missing system libraries: $missing. Install them with: $(package_cmd)"
fi

if [ -n "$check_only" ]; then exit 0; fi
exec ./mc2 "$@"

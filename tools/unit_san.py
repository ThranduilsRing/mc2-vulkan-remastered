"""Sanitizer sweeps of the doctest tier (tests/unit) on the owner PC, with no vast.ai box.

    py -3 tools/unit_san.py                      # asan-ubsan then tsan, clean tree: both must report 0 findings
    py -3 tools/unit_san.py tsan                 # one mode
    py -3 tools/unit_san.py --fault heap_uaf     # planted fault: the sanitizer that owns it MUST fire (exit 0 = detected)
    py -3 tools/unit_san.py --self-test          # every planted fault against its owning mode, then a clean re-run of that mode

WHAT: builds tests/unit's mc2_tests with clang-20 + libc++ in a local Ubuntu (WSL) under AddressSanitizer+UBSan (the box's
`unit-san` row, vptr off because the harness links stub subsets of the engine) or ThreadSanitizer, runs the doctest tier and
counts findings from the sanitizer log files. The same exclusions as the box unit row (tests/unit/box_exclude.txt) apply.
WHY: the box was the only host with clang sanitizers; this is the PC path for the `unit-san` row and the doctest-tier TSan.
COVERAGE: unit tests only. This is not a whole-game TSan run (the MC2_TSAN game build is a separate, larger job).

Source is the committed tree (plus tracked edits via `git stash create`), synced into WSL ext4 with checksum rsync so unchanged
files keep their mtime and only changed translation units rebuild. Nothing outside ~/mc2-san is written in the distro, and no
system package is installed: the user-space tools (zip, unzip, autoconf, ...) vcpkg needs live in ~/mc2-san/tools (micromamba).
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
from build_tokens import MAX_JOBS  # noqa: E402
import console_child  # noqa: E402

DISTRO = os.environ.get("MC2_SAN_DISTRO", "Ubuntu-24.04")
WORK = "~/mc2-san"   # inside the distro
BASE_FLAGS = "-fno-omit-frame-pointer"
# vptr off: the harness links stub subsets of the engine, so typeinfo for Mover/Appearance is never emitted and a vptr check only fails the link.
# The unit binary replaces global operator new/delete (tests/unit/alloc_probe_new.cpp); TSan's C++ runtime defines them too, so ours must win.
LINK_EXTRA = {"tsan": " -Wl,--allow-multiple-definition"}
FLAGS = {
    "asan-ubsan": f"-fsanitize=address,undefined -fno-sanitize=vptr -fsanitize-recover=address {BASE_FLAGS}",
    "tsan": f"-fsanitize=thread {BASE_FLAGS}",
}
FAULTS = {   # fault -> (owning mode, regex the sanitizer log must match)
    "heap_uaf": ("asan-ubsan", r"ERROR: AddressSanitizer: heap-use-after-free"),
    "signed_overflow": ("asan-ubsan", r"runtime error: signed integer overflow"),
    "data_race": ("tsan", r"WARNING: ThreadSanitizer: data race"),
}
FINDING = {"asan-ubsan": r"ERROR: AddressSanitizer|runtime error", "tsan": r"WARNING: ThreadSanitizer"}


def sh(argv, **kw):
    return console_child.run_console(subprocess.run, argv, **kw)


def wsl_path(p: Path) -> str:
    s = str(p.resolve()).replace("\\", "/")
    return "/mnt/" + s[0].lower() + s[2:]


def scratch() -> Path:
    root = Path(os.environ.get("MC2_LANE_SCRATCH") or "G:/mc2-tmp/unit_san")  # drive-path: ok lane scratch default; MC2_LANE_SCRATCH overrides
    root.mkdir(parents=True, exist_ok=True)
    return root


def source_ref() -> str:
    out = sh(["git", "-C", str(REPO), "stash", "create"], capture_output=True, text=True).stdout.strip()
    return out or "HEAD"


def sync_source(ref: str) -> int:
    """Committed tree + tracked edits into ~/mc2-san/src; returns rc."""
    stage = f"{WORK}/stage"
    script = scratch() / "sync.sh"
    script.write_text(f"set -e\nrm -rf {stage}; mkdir -p {stage} {WORK}/src\ntar -x -C {stage}\n"
                      f"rsync -a --checksum --delete {stage}/ {WORK}/src/\nrm -rf {stage}\n", encoding="utf-8", newline="\n")
    ar = console_child.run_console(subprocess.Popen, ["git", "-C", str(REPO), "archive", ref], stdout=subprocess.PIPE)
    try:
        rc = sh(["wsl", "-d", DISTRO, "--", "bash", wsl_path(script)], stdin=ar.stdout).returncode
    finally:
        ar.stdout.close()
        ar.wait()
    return rc


def build_run_script(mode: str, fault: str, jobs: int, out_dir: str) -> str:
    jobs = max(1, min(jobs, MAX_JOBS))
    flags = FLAGS[mode]
    b = f"{WORK}/b-{mode}"
    env = ('export ASAN_OPTIONS=detect_leaks=0:halt_on_error=0:log_path=$OUT/asan UBSAN_OPTIONS=print_stacktrace=1:suppressions=$HOME/mc2-san/src/tests/unit/ubsan.supp:log_path=$OUT/ubsan'
           if mode == "asan-ubsan" else
           'export TSAN_OPTIONS=halt_on_error=0:history_size=4:report_signal_unsafe=0:log_path=$OUT/tsan')   # signal_unsafe: doctest's crash handler in the expected-abort child, not a race
    return f"""set -u
export PATH=$HOME/mc2-san/tools/bin:$PATH
# SDL3 from vcpkg needs XTEST off (no libxtst dev package, no sudo): an overlay copy of the pinned sdl3 port, made once
export VCPKG_OVERLAY_PORTS=$HOME/mc2-san/overlay
OVP=$(ls -d $HOME/.cache/mc2-deps/*/ports/sdl3 2>/dev/null | head -1)
if [ ! -d $VCPKG_OVERLAY_PORTS/sdl3 ] && [ -n "$OVP" ]; then mkdir -p $VCPKG_OVERLAY_PORTS; cp -r $OVP $VCPKG_OVERLAY_PORTS/sdl3
  sed -i '/SDL_X11_XTEST/d' $VCPKG_OVERLAY_PORTS/sdl3/portfile.cmake; sed -i '0,/vcpkg_cmake_configure/s//list(APPEND FEATURE_OPTIONS -DSDL_X11_XTEST=OFF)\\nvcpkg_cmake_configure/' $VCPKG_OVERLAY_PORTS/sdl3/portfile.cmake; fi
OUT={out_dir}; rm -rf $OUT; mkdir -p $OUT
cd {WORK}/src
cmake -S tests/unit -B {b} -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 \\
  -DCMAKE_CXX_FLAGS='-stdlib=libc++ {flags}' -DCMAKE_C_FLAGS='{flags}' -DCMAKE_EXE_LINKER_FLAGS='-fuse-ld=lld {flags}{LINK_EXTRA.get(mode, "")}' \\
  -DMC2_SAN_FAULT='{fault}' > $OUT/configure.log 2>&1 || {{ echo '[unit_san] configure failed'; tail -20 $OUT/configure.log; exit 3; }}
nice -n 10 ninja -C {b} -j{jobs} -k 0 mc2_tests > $OUT/build.log 2>&1 || {{ echo '[unit_san] build failed'; tail -30 $OUT/build.log; exit 4; }}
cd {WORK}/src   # the tests open fixtures relative to the repo root (./tests/fixtures)
{env}
EXC=$(cat {WORK}/src/tests/unit/box_exclude.txt {WORK}/src/tests/unit/{"tsan_exclude.txt" if mode == "tsan" else "box_exclude.txt"} | grep -v '^#' | sed 's/ *#.*//' | grep -v '^$' | paste -sd,)
if [ -n "{fault}" ]; then {b}/mc2_tests --no-breaks --test-case="san-fault*" > $OUT/run.log 2>&1; else {b}/mc2_tests --no-breaks --test-case-exclude="$EXC" > $OUT/run.log 2>&1; fi
echo "[unit_san] test_rc=$?"
cat $OUT/asan.* $OUT/ubsan.* $OUT/tsan.* $OUT/run.log 2>/dev/null | grep -a -E '{FINDING[mode]}' | sed 's/^/[finding] /' | head -20
n=$(cat $OUT/asan.* $OUT/ubsan.* $OUT/tsan.* $OUT/run.log 2>/dev/null | grep -a -c -E '{FINDING[mode]}')
echo "[unit_san] findings=$n"
grep -a -E '^\\[doctest\\] (test cases|assertions)' $OUT/run.log | sed 's/^/[unit_san] /'
"""


def run_mode(mode: str, fault: str, jobs: int, ref_synced: bool) -> tuple[int, int, str, str]:
    """-> (test_rc, findings, log tail text, raw output)"""
    out_dir = f"{WORK}/out-{mode}"
    script = scratch() / f"run-{mode}.sh"
    script.write_text(build_run_script(mode, fault, jobs, out_dir), encoding="utf-8", newline="\n")
    t0 = time.monotonic()
    p = sh(["wsl", "-d", DISTRO, "--", "bash", wsl_path(script)], capture_output=True, text=True, encoding="utf-8", errors="replace")
    text = p.stdout.replace("\x00", "") + p.stderr.replace("\x00", "")
    print(text.rstrip())
    m = re.search(r"findings=(\d+)", text)
    r = re.search(r"test_rc=(\d+)", text)
    print(f"[unit_san] {mode} fault={fault or 'none'} wall={time.monotonic() - t0:.0f}s")
    if p.returncode in (3, 4) or not m or not r:
        return 2, -1, text, text
    return int(r.group(1)), int(m.group(1)), text, text


def verdict_clean(modes, jobs) -> int:
    rc = 0
    for mode in modes:
        t_rc, n, _, _ = run_mode(mode, "", jobs, True)
        ok = t_rc == 0 and n == 0
        print(f"[unit_san] RESULT {mode}: {'PASS' if ok else 'FAIL'} (test_rc={t_rc} findings={n})")
        rc |= 0 if ok else 1
    return rc


def verdict_fault(fault: str, jobs: int) -> int:
    mode, pattern = FAULTS[fault]
    t_rc, n, text, _ = run_mode(mode, fault, jobs, True)
    hit = re.search(pattern, text) is not None
    print(f"[unit_san] RESULT planted {fault} under {mode}: {'DETECTED' if hit and n > 0 else 'MISSED'} (findings={n} pattern={'yes' if hit else 'no'})")
    return 0 if hit and n > 0 else 1


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("mode", nargs="*", help="asan-ubsan and/or tsan (default both)")
    ap.add_argument("--fault", choices=sorted(FAULTS), help="compile one planted fault and require its owning sanitizer to report it")
    ap.add_argument("--self-test", action="store_true", help="every planted fault, then a clean run of each mode (the fault must be gone)")
    ap.add_argument("--jobs", type=int, default=3, help="ninja -j (default 3: the PC runs other lanes)")
    a = ap.parse_args(argv)
    if sys.platform != "win32":
        print("unit_san: runs from Windows into the WSL distro; on Linux build tests/unit with the flags in this file directly")
        return 2
    modes = a.mode or list(FLAGS)
    bad = [m for m in modes if m not in FLAGS]
    if bad:
        print(f"unit_san: unknown mode {bad}; choose from {sorted(FLAGS)}")
        return 2
    if sh(["wsl", "-d", DISTRO, "--", "true"], capture_output=True).returncode != 0:
        print(f"unit_san: WSL distro {DISTRO} is not usable (set MC2_SAN_DISTRO); not installing anything")
        return 2
    ref = source_ref()
    print(f"[unit_san] source {ref[:12]} ({'tracked edits included' if ref != 'HEAD' else 'HEAD'})")
    if sync_source(ref) != 0:
        print("[unit_san] source sync failed")
        return 2
    if a.fault:
        return verdict_fault(a.fault, a.jobs)
    if a.self_test:
        rc = 0
        for f in FAULTS:
            rc |= verdict_fault(f, a.jobs)
        return rc | verdict_clean(sorted({FAULTS[f][0] for f in FAULTS}), a.jobs)
    return verdict_clean(modes, a.jobs)


if __name__ == "__main__":
    sys.exit(main())

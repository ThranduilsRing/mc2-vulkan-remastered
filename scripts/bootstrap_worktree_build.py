#!/usr/bin/env python3
"""bootstrap_worktree_build.py -- one-command CMake configure (VS generator) plus the shared configure helpers.

The third-party libraries that are not tracked in 3rdparty/ (SDL3, SDL3_mixer, SDL3_ttf) are provisioned by
scripts/provision_deps.py, which cmake/Mc2Vcpkg.cmake runs on every configure. They live in a shared directory
(MC2_DEPS, default in scripts/paths.py), so a fresh clone or a new worktree needs no donor tree and no copy step.

WHAT IT DOES (idempotent):
  1. Provisions the shared dependencies (fast when already installed).
  2. Runs `cmake configure` of the Visual Studio tree build64/ with the shared -D set (cache_args).
  3. With --build, builds the mc2 target.

The day-to-day dev tree is the Ninja one: scripts/configure_ninja.py, then scripts/ninja_build.py.
Other scripts import cache_args, find_cmake and ensure_deps from here.

USAGE:
  py -3 scripts/bootstrap_worktree_build.py            # configure build64/ (Visual Studio generator)
  py -3 scripts/bootstrap_worktree_build.py --build    # configure THEN build mc2
"""

import argparse
import os
import shutil
import subprocess
import sys
import console_child  # noqa: E402  (stdio-inheriting children keep their output; scripts/console_child.py)

CMAKE = ("C:/Program Files (x86)/Microsoft Visual Studio/2022/Common7/IDE/"
         "CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe")
# BuildTools install (the canonical one on this box):
CMAKE_BT = ("C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/"
            "IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe")


def log(m):
    print(f"[bootstrap-build] {m}")


def fail(m):
    print(f"[bootstrap-build] FAIL: {m}", file=sys.stderr)
    sys.exit(1)


def repo_root():
    return os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def find_cmake():
    for c in (CMAKE_BT, CMAKE):
        if os.path.isfile(c):
            return c
    # last resort: PATH
    found = shutil.which("cmake")
    if found:
        return found
    fail("cmake.exe not found (looked in VS2022 BuildTools + PATH)")


def ensure_deps(worktree):
    """Provision the shared SDK (idempotent). The worktree argument is only for the log line: the SDK is shared."""
    script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "provision_deps.py")
    log(f"provisioning shared dependencies for {worktree} ...")
    r = subprocess.run([sys.executable, script], stdout=subprocess.PIPE, text=True, **console_child.child_kwargs(redirected=True))
    if r.returncode != 0:
        fail("provision_deps.py failed (see output above; it needs git and network access on the first run)")
    log(f"dependencies at {r.stdout.strip()}")


def cache_args(worktree):
    """The -D cache vars every configure of this repo needs (any generator).

    Single-sourced here so the VS tree (build64), the Ninja dev tree
    (build64-ninja) and the clangd analysis tree cannot drift apart: a
    configure that differs in even one of these silently links different deps.
    """
    return [
        "-DMC2_IMGUI=ON",
        # G2: Vulkan is the required renderer backend; the root configure rejects
        # -DMC2_VULKAN=OFF, so the native lane always selects it explicitly.
        "-DMC2_VULKAN=ON",
    ]


def configure(worktree, cmake):
    br = worktree.replace("\\", "/")
    args = [cmake, "-S", br, "-B", f"{br}/build64",
            "-G", "Visual Studio 17 2022", "-A", "x64"] + cache_args(br)
    log("configuring ...")
    r = subprocess.run(args, **console_child.child_kwargs())
    if r.returncode != 0:
        fail("cmake configure failed (see output above)")
    log("configure OK -> build64/")


def build(worktree, cmake):
    args = [cmake, "--build", f"{worktree}/build64",
            "--config", "RelWithDebInfo", "--target", "mc2"]
    log("building mc2 (RelWithDebInfo) ...")
    r = subprocess.run(args, **console_child.child_kwargs())
    if r.returncode != 0:
        fail("build failed (see output above)")
    log("build OK -> build64/RelWithDebInfo/mc2.exe")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--worktree", default=repo_root(),
                    help="worktree root (default: parent of this scripts/ dir)")
    ap.add_argument("--build", action="store_true",
                    help="also build the mc2 target after configuring")
    a = ap.parse_args()
    worktree = os.path.abspath(a.worktree)
    if not os.path.isfile(os.path.join(worktree, "CMakeLists.txt")):
        fail(f"{worktree} has no CMakeLists.txt -- not a worktree root")
    cmake = find_cmake()
    ensure_deps(worktree)
    configure(worktree, cmake)
    if a.build:
        build(worktree, cmake)
    else:
        log("next: cmake --build build64 --config RelWithDebInfo --target mc2")


if __name__ == "__main__":
    main()

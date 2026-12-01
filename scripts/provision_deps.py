"""Provision the pinned SDL SDK once; stdout is its installed prefix.

MC2_DEPS selects shared storage (required on Linux). Build entry points and
Mc2Vcpkg.cmake use this same operation, including for standalone projects.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

import console_child
from paths import DEPS

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.farm.queue_lock import hold  # noqa: E402


def run(command, env=None):
    # background-launch: allow git, vcpkg and its bootstrap console scripts; never the game
    subprocess.run([str(arg) for arg in command], check=True, env=env,
                   stdout=sys.stderr, **console_child.child_kwargs(redirected=True))


def provision():
    if os.name != "nt" and not os.environ.get("MC2_DEPS"):
        raise RuntimeError("Set MC2_DEPS to an absolute shared dependency directory on Linux")
    if not DEPS.is_absolute():
        raise RuntimeError("MC2_DEPS must be an absolute shared dependency directory")
    manifest = ROOT / "3rdparty/vcpkg.json"
    baseline = json.loads(manifest.read_text(encoding="utf-8"))["builtin-baseline"]
    triplet = "x64-windows" if os.name == "nt" else "x64-linux"
    home = DEPS / baseline
    checkout, installed = home / "vcpkg", home / "installed"
    stamp = home / f"{triplet}.stamp"
    signature = hashlib.sha256(manifest.read_bytes()).hexdigest()
    home.mkdir(parents=True, exist_ok=True)
    with hold(str(home / "provision.lock"), timeout=600):
        if not (checkout / ".git").exists():
            run(["git", "init", checkout])
        revision = subprocess.run(["git", "-C", str(checkout), "rev-parse", "HEAD"],
                                  capture_output=True, text=True,
                                  **console_child.child_kwargs(redirected=True))
        if revision.stdout.strip() != baseline:
            run(["git", "-C", checkout, "fetch", "--depth", "1",
                 "https://github.com/microsoft/vcpkg.git", baseline])
            run(["git", "-C", checkout, "checkout", "--detach", "FETCH_HEAD"])
        executable = checkout / ("vcpkg.exe" if os.name == "nt" else "vcpkg")
        env = os.environ.copy()
        env.update(VCPKG_ROOT=str(checkout), VCPKG_DOWNLOADS=str(home / "downloads"),
                   VCPKG_DEFAULT_BINARY_CACHE=str(home / "binaries"), VCPKG_MAX_CONCURRENCY="3")
        (home / "binaries").mkdir(exist_ok=True)
        if not executable.is_file():
            bootstrap = checkout / ("bootstrap-vcpkg.bat" if os.name == "nt" else "bootstrap-vcpkg.sh")
            run((["cmd", "/c", bootstrap] if os.name == "nt" else ["sh", bootstrap]) + ["-disableMetrics"], env)
        packages = ("sdl3/SDL3Config.cmake", "SDL3_mixer/SDL3_mixerConfig.cmake",
                    "sdl3_ttf/SDL3_ttfConfig.cmake")
        ready = all((installed / triplet / "share" / name).is_file() for name in packages)
        if not ready or not stamp.is_file() or stamp.read_text() != signature:
            run([executable, "install", f"--x-manifest-root={manifest.parent}",
                 f"--x-install-root={installed}", f"--triplet={triplet}"], env)
            stamp.write_text(signature)
    return installed


if __name__ == "__main__":
    print(provision().as_posix())

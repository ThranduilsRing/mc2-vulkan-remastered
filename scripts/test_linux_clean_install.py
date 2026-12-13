#!/usr/bin/env python3
"""Clean-install start check for the Linux tarball: the release cut fails when a player's install cannot start.

A player gets exactly two things: the game data zips and the Linux tarball. This check extracts them into an EMPTY folder by
the steps INSTALL-LINUX.txt itself prints (the unzip lines are read out of the rendered guide, not re-typed here), gives the
game a fresh HOME and XDG tree, then launches ./run-mc2 under a virtual display twice:

  1. the front end, until [MENU_READY v1] (the main menu drew);
  2. smoke mode on mc2_01, until [SMOKE v1] event=summary result=pass (the mission rendered frames).

Any "cannot start" message, a nonzero exit before the marker or a missing marker fails. Needs a Linux host with a Vulkan GPU
and xvfb-run: on the PC cut, `--box` ships the files to the build box (tools/box_run.py address file), runs this script there
and removes everything it uploaded.

    python3 scripts/test_linux_clean_install.py --zip-dir DIR [--work EMPTYDIR] [--zips mc2-base-pt1.zip mc2-base-pt2.zip]
    py -3 scripts/test_linux_clean_install.py --zip-dir DIR --box
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
from pathlib import Path

TARBALL = "mc2-linux-x86_64.tar.gz"
BASE_ZIPS = ("mc2-base-pt1.zip", "mc2-base-pt2.zip")
MENU_READY = "[MENU_READY v1]"
SMOKE_PASS = "[SMOKE v1] event=summary result=pass"
REFUSALS = ("cannot start", "required game files were not found", "Cannot initialize user settings")
MISSION = "mc2_01"


def fail(message: str) -> "None":
    print(f"[linux-clean-install] FAIL {message}")
    raise SystemExit(1)


def guide_unzip_lines(guide: str, zips: list[str]) -> list[list[str]]:
    """The `unzip` commands the rendered guide tells the player to run, narrowed to the zips under test."""
    commands = []
    for line in guide.splitlines():
        words = shlex.split(line.strip()) if line.strip().startswith("unzip ") else []
        if words and words[-1] and any(name in words for name in zips):
            commands.append(words)
    return commands


def launch(root: Path, env: dict, args: list[str], marker: str, timeout: int, log: Path) -> tuple[bool, str]:
    """Run ./run-mc2 under xvfb-run until `marker` shows in the log; returns (reached, why-not)."""
    command = ["./run-mc2", *args]
    if not env.get("DISPLAY") and shutil.which("xvfb-run"):
        command = ["xvfb-run", "-a", "-s", "-screen 0 1920x1080x24", *command]
    with log.open("wb") as sink:
        # background-launch: allow Linux-only (xvfb-run on the box): the game runs headless, never on the Windows desktop
        proc = subprocess.Popen(command, cwd=root, env=env, stdout=sink, stderr=subprocess.STDOUT, start_new_session=True)
        deadline = time.monotonic() + timeout
        reached = False
        while time.monotonic() < deadline and proc.poll() is None:
            time.sleep(1)
            if marker in log.read_text(errors="replace"):
                reached = True
                break
        if proc.poll() is None:
            try:
                os.killpg(proc.pid, 15)
                proc.wait(10)
            except Exception:
                os.killpg(proc.pid, 9)
        text = log.read_text(errors="replace")
    reached = reached or marker in text
    for refusal in REFUSALS:
        if refusal in text:
            return False, "the game refused to start: " + next(line for line in text.splitlines() if refusal in line)
    if reached:
        return True, ""
    code = proc.returncode
    return False, f"no {marker!r} in {log.name} (exit {code}); last lines: " + " | ".join(text.splitlines()[-6:])


def refuse_foreign_work(work: "Path | None") -> None:
    """--work must be absent or empty: the finally block deletes it, so a non-empty operator directory is never touched (074)."""
    if work and work.exists() and (not work.is_dir() or any(work.iterdir())):
        fail(f"{work} is not empty: refusing to use (or delete) a directory this check did not create")


def run_local(zip_dir: Path, work: Path, zips: list[str], timeout: int) -> int:
    if work.exists() and any(work.iterdir()):
        fail(f"{work} is not empty: a clean install starts from an empty folder")
    install, home = work / "install", work / "home"
    install.mkdir(parents=True)
    for sub in ("config", "data", "cache", "state"):
        (home / sub).mkdir(parents=True)
    tarball = zip_dir / TARBALL
    if not tarball.is_file():
        fail(f"{tarball} is missing")
    with tarfile.open(tarball) as archive:
        archive.extractall(install, filter="tar")
    guide = (install / "INSTALL-LINUX.txt").read_text(encoding="utf-8")
    steps = guide_unzip_lines(guide, zips)
    if len(steps) != len(zips):
        fail(f"INSTALL-LINUX.txt names {len(steps)} unzip steps for {len(zips)} base zips; the guide and the zips disagree")
    for words in steps:
        zip_name = next(word for word in words if word.endswith(".zip"))
        words = [str((zip_dir / zip_name).resolve()) if word == zip_name else word for word in words]
        print("[linux-clean-install] guide step:", " ".join(shlex.quote(w) for w in words))
        done = subprocess.run(["unzip", "-q", *words[1:]], cwd=install)
        if done.returncode not in (0, 1, 11):   # 1 = warnings, 11 = a guide pattern this part does not contain (the guide says so)
            fail(f"unzip failed ({done.returncode}) for {zip_name}")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("MC2_", "XDG_"))}
    env.update(HOME=str(home), XDG_CONFIG_HOME=str(home / "config"), XDG_DATA_HOME=str(home / "data"),
               XDG_CACHE_HOME=str(home / "cache"), XDG_STATE_HOME=str(home / "state"), MC2_LOG="1", SDL_AUDIODRIVER="dummy")
    logs = work / "logs"
    logs.mkdir()
    ok, why = launch(install, env, [], MENU_READY, timeout, logs / "menu.log")
    print(f"[linux-clean-install] main menu: {'PASS' if ok else 'FAIL ' + why}")
    if not ok:
        return 1
    smoke_env = dict(env, MC2_SMOKE_MODE="1", MC2_DEV="1")
    ok, why = launch(install, smoke_env, ["--mission", MISSION, "--duration", "0"], SMOKE_PASS, timeout, logs / "mission.log")
    print(f"[linux-clean-install] {MISSION} frame: {'PASS' if ok else 'FAIL ' + why}")
    if ok:
        print(f"[linux-clean-install] PASS clean install of {', '.join(zips)} + {TARBALL} reaches the menu and {MISSION}")
    return 0 if ok else 1


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while chunk := stream.read(1 << 22):
            digest.update(chunk)
    return digest.hexdigest()


def run_on_box(zip_dir: Path, zips: list[str], timeout: int, keep: bool) -> int:
    """Ship the tarball (and any zip the box does not already hold with the same size) to the box, run there, clean up."""
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
    import box_run  # noqa: E402  (address file, key and ssh options)
    stage = f"/workspace/tmp/clean-install-{os.getpid()}"
    cache = "/workspace/tmp/clean-install-zips"   # zips are 3 GB at ~2 MB/s: kept between cuts, matched by size and sha256
    # background-launch: allow ssh/scp helpers, spawned from the Linux box runner or the operator shell; this file ships alone to the box
    ssh = lambda cmd: subprocess.run([*box_run.SSH, cmd], capture_output=True, text=True)
    scp = ["scp", "-i", box_run.KEY, "-P", box_run.PORT, "-o", "BatchMode=yes", "-o", "LogLevel=ERROR"]
    if ssh(f"mkdir -p {stage} {cache}").returncode:
        fail("the box is unreachable; the clean-install check cannot run (fail closed)")
    try:
        for name in zips:
            local = zip_dir / name
            remote = ssh(f"sha256sum {cache}/{name} 2>/dev/null | cut -d' ' -f1").stdout.strip()
            if remote != sha256(local):
                print(f"[linux-clean-install] uploading {name} ({local.stat().st_size >> 20} MB)")
                if subprocess.run([*scp, str(local), f"{box_run.HOST}:{cache}/{name}"]).returncode:
                    fail(f"upload of {name} failed")
        for local in (zip_dir / TARBALL, Path(__file__)):
            if subprocess.run([*scp, str(local), f"{box_run.HOST}:{stage}/"]).returncode:
                fail(f"upload of {local.name} failed")
        for name in zips:
            ssh(f"ln -sf {cache}/{name} {stage}/{name}")
        remote = (f"cd {stage} && python3 {Path(__file__).name} --zip-dir {stage} --work {stage}/work --timeout {timeout} "
                  f"--zips {' '.join(zips)}")
        # background-launch: allow ssh to the box (see ssh above)
        result = subprocess.run([*box_run.SSH_STDIN[:-1], box_run.SSH_STDIN[-1], remote], stdin=subprocess.DEVNULL)
        return result.returncode
    finally:
        if not keep:
            ssh(f"rm -rf {stage}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--zip-dir", type=Path, required=True, help="the release output folder (zips and the Linux tarball)")
    parser.add_argument("--work", type=Path, help="an empty scratch folder (default: a new temp folder, removed afterwards)")
    parser.add_argument("--zips", nargs="+", default=list(BASE_ZIPS), help="the data zips a base-only player installs")
    parser.add_argument("--timeout", type=int, default=240, help="seconds to wait for each marker")
    parser.add_argument("--box", action="store_true", help="run on the build box instead of this machine")
    parser.add_argument("--keep", action="store_true", help="keep the work folder")
    args = parser.parse_args()
    refuse_foreign_work(args.work)
    if args.box:
        return run_on_box(args.zip_dir, args.zips, args.timeout, args.keep)
    if not sys.platform.startswith("linux"):
        fail("this check runs on Linux; use --box from the Windows PC")
    work = args.work or Path(tempfile.mkdtemp(prefix="mc2-clean-install-"))
    try:
        return run_local(args.zip_dir, work, args.zips, args.timeout)
    finally:
        if not args.keep:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())

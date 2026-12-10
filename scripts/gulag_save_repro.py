#!/usr/bin/env python3
"""gulag_save_repro.py -- load the 0.5.1 Gulag player save (tests/fixtures/saves/gulag_0_5_1_mc2_10.fit) in an install and capture.

  python3 scripts/gulag_save_repro.py --install $I --out $OUT --screen bay|pilots|mission [--mods present|absent]

bay/pilots: front-end screenshot via MC2_SHOT_SCREEN. mission: MC2_SOAK_AUTOWIN walks bay -> launch -> mission start; the log is the proof.
--mods absent moves the magic-* packs out of <install>/mods for the run and puts them back.
"""
import argparse, os, shutil, subprocess, sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import screen_shot as ss  # noqa: E402
from smoke_lib import nofocus  # noqa: E402

FIXTURE = HERE.parent / "tests" / "fixtures" / "saves" / "gulag_0_5_1_mc2_10.fit"
MAGIC = ("magic-ballistic-weapons", "magic-gamesys-tweaks")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--install", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--screen", default="bay")
    ap.add_argument("--mods", default="present", choices=("present", "absent"))
    ap.add_argument("--timeout", type=float, default=300.0)
    ap.add_argument("--exe", default=None)
    a = ap.parse_args()
    install, out = Path(a.install).resolve(), Path(a.out).resolve()   # the game runs with cwd = the exe directory: relative paths would resolve there
    out.mkdir(parents=True, exist_ok=True)
    savedir = out / "savedir"
    savedir.mkdir(exist_ok=True)
    save = savedir / "gulag.fit"
    shutil.copyfile(FIXTURE, save)
    exe = Path(a.exe).resolve() if a.exe else (install / ("mc2.exe" if os.name == "nt" else "mc2"))
    shot = a.screen if a.screen != "mission" else "bay"
    tga = out / f"screen_{a.screen}.tga"
    log = out / f"screen_{a.screen}.log"
    for stale in (tga, tga.with_suffix(".png")):   # a reused --out must not leave an earlier run's screenshot standing as this run's proof
        stale.unlink(missing_ok=True)
    declared = {"MC2_BOOT_LOAD_SAVE": str(save), "MC2_SAVE_DIR": str(savedir) + "/", "MC2_BOOT_TO_SCREEN": shot}
    if a.screen == "mission":
        declared = {"MC2_BOOT_LOAD_SAVE": str(save), "MC2_SAVE_DIR": str(savedir) + "/", "MC2_SOAK_AUTOWIN": "1"}
    # MC2_* behaviour knobs are scrubbed unless declared (mc2_env_pin): the save hooks must be declared to reach the engine
    declared["MC2_DEV"] = "1"   # without it the engine ignores every MC2_* test hook (ENV_POLICY), as a player build does
    env, _ = ss.build_env(shot, tga, declared=declared)
    for k in ("MC2_BOOT_TO_BAY", "MC2_BOOT_TO_MISSION"):   # the save names the mission; a boot-to-mission would replace the loaded campaign
        env.pop(k, None)
    if a.screen == "mission":
        for k in ("MC2_SHOT_SCREEN", "MC2_SCREENSHOT_PATH", "MC2_BOOT_TO_SCREEN"):
            env.pop(k, None)
    moved, proc, restore_errors = [], None, []
    try:
        if a.mods == "absent":
            for m in MAGIC:
                p = install / "mods" / m
                if p.exists():
                    q = install / "mods" / ("_away_" + m)
                    if q.exists():
                        raise SystemExit(f"[gulag_repro] {q} is left over from an interrupted run: move it back to {p.name} (or delete it) first")
                    p.rename(q)
                    moved.append((q, p))
        with open(log, "w", encoding="utf-8", errors="replace") as fp:
            proc = nofocus.spawn([str(exe)], stdout=fp, stderr=subprocess.STDOUT, cwd=str(exe.parent), env=env, show_window=False, small_window=False)
            proc.wait(timeout=a.timeout)
    except subprocess.TimeoutExpired:
        pass   # killed below
    finally:
        if proc is not None and proc.poll() is None:   # a timeout, Ctrl+C or any other exit: never restore the packs under a running game
            proc.kill()
            proc.wait()
        for q, p in moved:   # every pack is attempted: one failed rename must not strand the others
            try:
                q.rename(p)
            except OSError as e:
                restore_errors.append(f"{q} -> {p}: {e}")
    for err in restore_errors:
        print(f"[gulag_repro] RESTORE FAILED {err}")
    try:   # the report copy-back skips .tga: keep a png beside the log when PIL is there
        from PIL import Image
        if tga.is_file():
            Image.open(tga).convert("RGB").save(tga.with_suffix(".png"))
    except Exception as e:  # noqa: BLE001
        print(f"[gulag_repro] no png: {e}")
    print(f"[gulag_repro] screen={a.screen} mods={a.mods} rc={proc.returncode if proc else 'not-started'} log={log} mods_moved={len(moved)}")
    return 1 if restore_errors else 0   # the game's own exit code stays informational: a capture tool reports what it captured


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Capture the Mission Editor window (scene + ImGui panels) to a TGA, background-only.

Launches `Mission Editor.exe -mission=<pak> -capture=<tga>` through nofocus.spawn (host lease,
minimized, no activation) and waits for the editor's `[EDITOR_CAPTURE v1] ... ok=1` line.
`--backend vulkan` sets MC2_RENDER_BACKEND for the run (the editor default is vulkan).

  py -3 scripts/run_editor_capture.py --exe "<install>/Mission Editor.exe" --mission stock:mc2_01 --out shot.tga

The shipped "Mission Editor.exe" (0.1.2 on) is a launcher for the in-game editor (`mc2.exe --editor`); it takes none of the legacy flags
above. For it this script runs the game-editor capture (run_visual_capture --editor), requires the game log's `[EDITOR_LOAD v1] ok=1`, and
copies one oblique bookmark shot to --out (as PNG). Without the log line it FAILS: an editor that never opened the mission cannot pass."""
import argparse, os, re, subprocess, sys, time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from smoke_lib import nofocus, fingerprint  # noqa: E402
import exe_fingerprint
def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--mission", required=True, help="pak path or stock:<name> (the install's data/missions/<name>.pak; the editor serves it through the VFS, so a packed stock mission works)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--backend", choices=("vulkan",), default=None)
    ap.add_argument("--frame", type=int, default=30)
    ap.add_argument("--timeout", type=int, default=300)
    ap.add_argument("--arg", action="append", default=[], help="extra editor CLI argument, e.g. -smoke-outliner (selects the first object)")
    ap.add_argument("--env", action="append", default=[], help="KEY=VALUE for the editor process")
    ap.add_argument("--allow-asset-drift", action="store_true", help="launcher only: a release install differs from the v0.4 asset reference")
    args = ap.parse_args()
    exe = Path(args.exe)
    if is_launcher(exe): return main_launcher(args, exe)
    if not verified_editor(exe): return 2
    deploy = exe.parent
    mission = args.mission
    if mission.lower().startswith("stock:"):
        mission = str(deploy / "data" / "missions" / (mission.split(":", 1)[1] + ".pak"))
    out = Path(args.out).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        out.unlink()
    env = dict(os.environ)
    env["MC2_EDITOR_TRACE"] = "1"
    if args.backend:
        env["MC2_RENDER_BACKEND"] = args.backend
    for kv in args.env:
        k, v = kv.split("=", 1)
        env[k] = v
    argv = [str(exe), f"-mission={mission}", f"-capture={out}", f"-capture-frame={args.frame}",
            "-smoke-exit-sec=15", "-exit-on-load-fail"] + args.arg
    t0 = time.time()
    proc = nofocus.spawn(argv, cwd=str(deploy), env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        text, _ = proc.communicate(timeout=args.timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        text, _ = proc.communicate()
        print("TIMEOUT")
    log = deploy / "editor-startup.log"
    logtext = log.read_text(errors="replace") if log.exists() else ""
    combined = (text or "") + "\n" + logtext
    m = re.findall(r"\[EDITOR_CAPTURE v1\] .*", combined)
    ok = bool(m) and "ok=1" in m[-1] and out.exists()
    print(f"rc={proc.returncode} sec={time.time() - t0:.1f} capture={m[-1] if m else 'none'} file={'yes' if out.exists() else 'no'}")
    (out.with_suffix(".log")).write_text(combined, encoding="utf-8", errors="replace")
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


LAUNCHER_MARKER = b"MC2EDITORLAUNCHER1"
PREFERRED_SHOTS = ("oblique_fog", "cross_map_view", "oblique_horizon")   # low-oblique, pulled back


def is_launcher(exe):
    try:
        return LAUNCHER_MARKER in Path(exe).read_bytes()
    except OSError:
        return False


def editor_load_verdict(log_text, stem):
    """(ok, line): the last `[EDITOR_LOAD v1]` line of the game log for this mission, and whether it says ok=1."""
    lines = [l for l in log_text.splitlines() if "[EDITOR_LOAD v1]" in l and f"mission={stem} " in l]
    return (bool(lines) and " ok=1" in lines[-1]), (lines[-1].strip() if lines else "none")


def pick_shot(directory, stem):
    for name in PREFERRED_SHOTS:
        shot = Path(directory) / f"{stem}_{name}.png"
        if shot.exists():
            return shot
    shots = sorted(Path(directory).glob(f"{stem}_*.png"))
    return shots[0] if shots else None


def main_launcher(args, exe):
    """The shipped launcher: capture through the game-editor path of run_visual_capture, then judge by the game log."""
    import shutil
    import run_visual_capture
    stem = args.mission.split(":", 1)[1] if args.mission.lower().startswith("stock:") else Path(args.mission).stem
    out = Path(args.out).resolve().with_suffix(".png")
    out.parent.mkdir(parents=True, exist_ok=True)
    work = out.parent / (out.stem + "_vc")
    shutil.rmtree(work, ignore_errors=True)
    argv = ["run_visual_capture.py", "--editor", "--exe", str(exe), "--mission", stem, "--out-dir", str(work)]
    if args.allow_asset_drift: argv.append("--allow-asset-drift")
    t0 = time.time()
    old_argv, sys.argv = sys.argv, argv
    try:
        rc = run_visual_capture.main()
    finally:
        sys.argv = old_argv
    log = exe.parent / "mc2.log"
    fresh = log.exists() and log.stat().st_mtime >= t0
    ok, line = editor_load_verdict(log.read_text(errors="replace") if fresh else "", stem)
    shot = pick_shot(work, stem)
    if shot: shutil.copyfile(shot, out)
    print(f"rc={rc} sec={time.time() - t0:.1f} editor_load={line} file={out if shot else 'no'}")
    # run_visual_capture's own rc also demands its engine-capture marker, which an editor session never prints; the verdict here is
    # the editor's load line plus the shot it wrote.
    good = ok and bool(shot)
    print("PASS" if good else "FAIL")
    return 0 if good else 1


def verified_editor(exe):
    root = Path(__file__).resolve().parents[1]
    identity = exe_fingerprint.extract(exe)
    lines, bad = fingerprint.check_fingerprint(identity if identity.get("present") else None, None,
        repo_root=root, reference=fingerprint.resolve_reference(root), exe_path=exe)
    for line in lines:
        print(line, flush=True)
    if bad or identity.get("dirty"):
        print("Rebuild EditRel and deploy --target editor to this install before capturing.", file=sys.stderr)
        return False
    return True


if __name__ == "__main__":
    sys.exit(main())

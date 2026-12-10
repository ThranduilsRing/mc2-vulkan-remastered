#!/usr/bin/env python3
"""Pilot-mode frame SEQUENCE: drives a possessed mech with an MC2_INPUT_SCRIPT while the engine writes seq_NNNN.png.

WHAT: launches the engine with MC2_PILOT_MODE=1 and a scripted-input file (wait/keydown/keyup/move lines, see
GameOS/gameos/gos_input.cpp), arms the live frame-sequence capture (the camera pan itself is ignored: the game owns the camera
while a mech is possessed), and writes seq_summary.json/.txt like run_frame_sequence.py.
WHY: pilot mode has no headless driver otherwise; the box has no keyboard. One script = one deterministic drive.

  python3 scripts/run_pilot_sequence.py --mission mc2_01 --script tests/pilot/walk.pilot --frames 40 --exe <mc2> --out-dir <dir>
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_visual_capture as rvc  # noqa: E402
from smoke_lib import nofocus, render_resolution  # noqa: E402
from run_frame_sequence import compact_sequence, frame_diffs  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mission", required=True)
    ap.add_argument("--script", required=True, type=Path, help="MC2_INPUT_SCRIPT file")
    ap.add_argument("--exe", required=True, type=Path)
    ap.add_argument("--out-dir", required=True, type=Path)
    ap.add_argument("--frames", type=int, default=40, help="captures after the first (N+1 PNGs)")
    ap.add_argument("--start-frame", type=int, default=360, help="render frame the capture starts at")
    ap.add_argument("--bookmarks", type=Path, default=Path("tests/visual/bookmarks/mc2_01.json"), help="only needed by the env builder")
    ap.add_argument("--size", default="")
    ap.add_argument("--classic-assets", action="store_true")
    ap.add_argument("--run-seconds", type=float, default=0.0, help="keep the game running this long after the mission starts even when the PNGs are done (events keep logging)")
    ap.add_argument("--keep-camera", action="store_true", help="altitude 0 in the park string: the capture never writes the camera pose (hand-back checks)")
    ap.add_argument("--commands", type=Path, help="UI command-channel lines (spawn/teleport/list...) written to MC2_UI_COMMAND_FILE --commands-delay seconds after the first mission frame; MC2_TEST_SPAWN=1 is declared; the .ack lands in pilot_events.json")
    ap.add_argument("--commands-delay", type=float, default=4.0)
    ap.add_argument("--budget", type=int, default=240)
    ap.add_argument("--env", action="append", default=[], help="extra KEY=VAL declared into the engine env")
    a = ap.parse_args()

    out = a.out_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    for f in out.glob("seq_*"):
        f.unlink()
    script = out / "pilot.script"
    script.write_text(a.script.read_text(encoding="utf-8"), encoding="utf-8")
    # The park string only arms the sequence (start frame + count); the pose in it is never applied while a mech is possessed.
    alt = 0 if a.keep_camera else 500
    spec = f"0,0,0,30,{alt}@{a.start_frame}>0,0,0,30,{alt}+{a.frames}"
    declared = {"MC2_CAMERA_PARK": spec, "MC2_PILOT_MODE": "1", "MC2_INPUT_SCRIPT": str(script)}
    for kv in a.env:
        k, _, v = kv.partition("=")
        declared[k] = v
    if a.size:
        w, h = render_resolution.parse(a.size)
        declared.update(render_resolution.size_env(w, h))
    cmdfile = out / "ui_commands.txt"
    if a.commands:
        cmdfile.write_text("", encoding="utf-8")
        (out / "ui_commands.txt.ack").unlink(missing_ok=True)
        declared.update({"MC2_UI_COMMAND_FILE": str(cmdfile), "MC2_TEST_SPAWN": "1"})
    exe = a.exe.resolve()
    if not rvc.guard_exe(exe):
        raise SystemExit(f"[pilotseq] exe guard refused {exe}")
    import deploy_coherence_gate  # hard stop on an exe/shaders mismatch; MC2_ALLOW_INCOHERENT_DEPLOY=1 overrides (logged)
    deploy_coherence_gate.enforce(exe.parent, "run_pilot_sequence", exe.name)
    env, _rec = rvc.build_capture_env(a.bookmarks, out, a.start_frame, 30, True, declared)
    for k in ("MC2_VISUAL_BOOKMARK_CAPTURE", "MC2_VISUAL_CAPTURE_FRAME"):
        env.pop(k, None)
    rvc._kill_existing_mc2()
    log = out / f"{a.mission}_pilot.log"
    argv = [str(exe), "--profile", "stock", "--mission", a.mission, "--duration", str(a.budget + 60)]
    if a.classic_assets:
        argv.append("--classic-assets")
    print(f"[pilotseq] mission={a.mission} frames={a.frames + 1} script={a.script}")
    t0 = time.time()
    done = False
    cmds_sent = False
    with open(log, "w", encoding="utf-8", errors="replace") as fp:
        proc = nofocus.spawn(argv, stdout=fp, stderr=subprocess.STDOUT, cwd=str(exe.parent), env=env, small_window=False)
        rvc._ACTIVE.append(proc)
        ready, deadline = None, time.time() + 600
        while time.time() < deadline and proc.poll() is None:
            if ready is None and rvc._mission_started(log):
                ready, deadline = time.time(), time.time() + a.budget
            if a.commands and ready is not None and not cmds_sent and time.time() - ready >= a.commands_delay:
                cmdfile.write_text(a.commands.read_text(encoding="utf-8"), encoding="utf-8")
                cmds_sent = True
            if len(list(out.glob("seq_*.png"))) >= a.frames + 1 and (ready is not None and time.time() - ready >= a.run_seconds):
                time.sleep(2)
                done = True
                break
            time.sleep(0.5)
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()
    pngs = sorted(out.glob("seq_*.png"))
    ev = [l for l in log.read_text(encoding="utf-8", errors="replace").splitlines() if "[PILOT v1]" in l or "[PILOTCAM v1]" in l or "[INFWATCH]" in l]
    ack = out / "ui_commands.txt.ack"
    if a.commands and ack.exists():
        ev += ["[UICMD ack] " + l for l in ack.read_text(encoding="utf-8", errors="replace").splitlines()]
    (out / "pilot_events.json").write_text(json.dumps(ev, indent=0), encoding="utf-8")
    diffs = frame_diffs(pngs) if pngs else []
    summary = {"mission": a.mission, "script": a.script.name, "wall_s": round(time.time() - t0, 1), "pngs": len(pngs),
               "wanted": a.frames + 1, "complete": done and len(pngs) >= a.frames + 1, "frames": diffs}
    (out / "seq_summary.json").write_text(json.dumps(summary, indent=1), encoding="utf-8")
    (out / "seq_summary.txt").write_text("\n".join(f"{d['frame']}  mean_abs={d['mean_abs']}  changed%={d['changed_pct']}" for d in diffs) + "\n", encoding="utf-8")
    compact_sequence(pngs)
    print(f"[pilotseq] {len(pngs)}/{a.frames + 1} frames in {summary['wall_s']}s -> {out}")
    return 0 if summary["complete"] else 1


if __name__ == "__main__":
    sys.exit(main())

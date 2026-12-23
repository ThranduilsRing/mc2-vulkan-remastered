#!/usr/bin/env python3
"""Frame SEQUENCE capture: N+1 PNGs of the LIVE sim (units keep moving) while the camera pans, plus a per-frame diff summary.

WHAT: launches the engine through run_visual_capture's env pin and spawn (no second capture path), with MC2_CAMERA_PARK
"x,y,rot,proj,alt@F>x1,y1,rot1,proj1,alt1+N[~S]" (gos_visual_capture.cpp writes seq_0000.png.. into the out dir), then writes
seq_summary.json/.txt: per consecutive pair the mean |RGB| delta, the share of pixels changed by more than 8/255, and the max delta.
WHY: popping, lag and shimmer show only across frames; the bookmark sweep freezes the sim, so stills cannot show them.
The start pose is the first bookmark of --bookmarks; the end pose is that pose moved by --drot degrees and --dpos x,y.

  py -3 scripts/run_frame_sequence.py --mission mc2_05 --bookmarks tests/visual/bookmarks/mc2_05_saved_100011.json --frames 30 --exe <mc2> --out-dir <dir>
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
from smoke_lib import host_lease, nofocus, render_resolution  # noqa: E402


def pan_spec(pose: dict, frames: int, drot: float, dpos: "tuple[float, float]", start_frame: int, span: int = 0,
             dproj: float = 0.0, dalt: float = 0.0) -> str:
    """The MC2_CAMERA_PARK string for a start pose (a bookmark) panning by drot degrees and dpos world units over `frames` captures
    (span > 0: continuously over `span` render frames, the camera moving every frame as in play); dproj tilts, dalt zooms."""
    x, y = float(pose["pos"][0]), float(pose["pos"][1])
    rot, proj, alt = float(pose["rot"]), float(pose["proj"]), float(pose["alt"])
    return (f"{x:.4f},{y:.4f},{rot:.4f},{proj:.4f},{alt:.4f}@{start_frame}>"
            f"{x + dpos[0]:.4f},{y + dpos[1]:.4f},{rot + drot:.4f},{proj + dproj:.4f},{alt + dalt:.4f}+{frames}" + (f"~{span}" if span > 0 else ""))


def png_complete(path: Path) -> bool:
    """True when the file ends with a PNG's closing chunk: its writer is done with it."""
    try:
        with open(path, "rb") as fh:
            fh.seek(-12, 2)
            return fh.read(12)[4:8] == b"IEND"
    except OSError:
        return False


def frame_diffs(pngs: "list[Path]") -> "list[dict]":
    import numpy as np
    from PIL import Image
    out, prev = [], None
    for p in pngs:
        cur = np.asarray(Image.open(p).convert("RGB"), dtype=np.int16)
        if prev is not None and prev.shape == cur.shape:
            d = np.abs(cur - prev)
            per_px = d.max(axis=2)
            out.append({"frame": p.name, "mean_abs": round(float(d.mean()), 4), "changed_pct": round(float((per_px > 8).mean() * 100), 3),
                        "max": int(d.max())})
        else:
            out.append({"frame": p.name, "mean_abs": None, "changed_pct": None, "max": None, "size": f"{cur.shape[1]}x{cur.shape[0]}"})
        prev = cur
    return out


def compact_sequence(pngs: "list[Path]") -> int:
    """ARCHIVAL ONLY: re-encode each seq_NNNN.png as seq_NNNN.jpg (q92) and drop the PNG; returns the bytes freed. Runs only when
    MC2_SEQ_ARCHIVE_JPG=1 (set it for a run whose verdict is already in; main-vs-tip diffs and look metrics need the PNGs, so the default
    keeps them); MC2_SEQ_KEEP_PNG=1 always wins. Never applied to existing proofs. A 1080p frame is ~5.7 MB (136 GB of box proofs)."""
    import os
    if os.environ.get("MC2_SEQ_ARCHIVE_JPG") != "1" or os.environ.get("MC2_SEQ_KEEP_PNG") == "1":
        return 0
    from PIL import Image
    freed = 0
    for p in pngs:
        jpg = p.with_suffix(".jpg")
        Image.open(p).convert("RGB").save(jpg, quality=92)
        freed += p.stat().st_size - jpg.stat().st_size
        p.unlink()
    return freed


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mission", required=True)
    ap.add_argument("--bookmarks", type=Path, help="bookmark JSON; its first pose is the start of the pan (not needed with --live)")
    ap.add_argument("--live", type=int, default=0, help="K: no camera pan; capture every K frames from --start-frame and leave the camera to the mission script (intro pan); logs [INTRO_CAM]")
    ap.add_argument("--exe", required=True, type=Path)
    ap.add_argument("--out-dir", required=True, type=Path)
    ap.add_argument("--frames", type=int, default=30, help="captures after the first (N+1 PNGs)")
    ap.add_argument("--drot", type=float, default=40.0, help="azimuth degrees panned over the sequence")
    ap.add_argument("--dpos", default="0,0", help="world-unit x,y translation over the sequence")
    ap.add_argument("--dproj", type=float, default=0.0, help="camera tilt (projection angle) degrees over the sequence")
    ap.add_argument("--dalt", type=float, default=0.0, help="camera altitude (zoom) change over the sequence")
    ap.add_argument("--start-frame", type=int, default=300, help="render frame the sequence starts at (the mission is live by then)")
    ap.add_argument("--span", type=int, default=0, help="S > 0: continuous pan, the camera moves every render frame over S frames (as in play); 0 = one step per capture")
    ap.add_argument("--size", default="", help="WxH (default: the pinned 1920x1080)")
    ap.add_argument("--classic-assets", action="store_true")
    ap.add_argument("--budget", type=int, default=240, help="seconds allowed after the mission starts")
    ap.add_argument("--env-declare", action="append", default=[], metavar="MC2_KEY=VALUE", help="opt an MC2_* var into the game environment (repeatable)")
    ap.add_argument("--commands", type=Path, help="UI command-channel script (one verb per line, `at +N <verb>` stages by render frame) copied to <out>/ui_commands.txt and armed as MC2_UI_COMMAND_FILE with MC2_TEST_SPAWN=1; the .ack lands next to it")
    a = ap.parse_args()

    if a.live:
        mission_file, spec = None, f"live@{a.start_frame}+{a.frames + 1}/{a.live}"
        declared = {"MC2_CAMERA_PARK": spec, "MC2_DIAG_TAGS": "INTRO_CAM"}
    else:
        mission_file, marks = rvc._load_bookmarks(a.bookmarks)
        if not marks:
            raise SystemExit(f"[seq] no poses in {a.bookmarks}")
        dx, dy = (float(v) for v in a.dpos.split(","))
        spec = pan_spec(marks[0], a.frames, a.drot, (dx, dy), a.start_frame, a.span, a.dproj, a.dalt)
        declared = {"MC2_CAMERA_PARK": spec}
    if a.commands:
        a.out_dir.mkdir(parents=True, exist_ok=True)
        _cmd = a.out_dir.resolve() / "ui_commands.txt"
        _cmd.write_text(a.commands.read_text(encoding="utf-8"), encoding="utf-8")
        _cmd.with_name(_cmd.name + ".ack").unlink(missing_ok=True)
        declared.update({"MC2_UI_COMMAND_FILE": str(_cmd), "MC2_TEST_SPAWN": "1"})
        declared["MC2_DIAG_TAGS"] = ",".join(t for t in (declared.get("MC2_DIAG_TAGS", ""), "CMD_VERB") if t)
    for _d in a.env_declare:
        _k, _, _v = _d.partition("=")
        declared[_k] = _v
    if a.size:
        w, h = render_resolution.parse(a.size)
        declared.update(render_resolution.size_env(w, h))
    out = a.out_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    for f in out.glob("seq_*"):
        f.unlink()
    mission = mission_file or a.mission
    exe = a.exe.resolve()
    if not rvc.guard_exe(exe):
        raise SystemExit(f"[seq] exe guard refused {exe}")
    env, _rec = rvc.build_capture_env(a.bookmarks, out, a.start_frame, 30, True, declared)
    for k in ("MC2_VISUAL_BOOKMARK_CAPTURE", "MC2_VISUAL_CAPTURE_FRAME"):
        env.pop(k, None)   # no bookmark sweep (it freezes the sim) and no single-frame trigger; the fixed clock stays on so the motion is repeatable
    rvc._kill_existing_mc2()
    log = out / f"{mission}_sequence.log"
    argv = [str(exe), "--profile", "stock", "--mission", mission, "--duration", str(a.budget + 60)]
    if a.classic_assets:
        argv.append("--classic-assets")
    print(f"[seq] mission={mission} frames={a.frames + 1} park={spec}")
    t0 = time.time()
    done = False
    with open(log, "w", encoding="utf-8", errors="replace") as fp:
        proc = nofocus.spawn(argv, stdout=fp, stderr=subprocess.STDOUT, cwd=str(exe.parent), env=env, small_window=False)
        rvc._ACTIVE.append(proc)
        ready, deadline, last = None, time.time() + 600, 0
        while time.time() < deadline and proc.poll() is None:
            if ready is None and rvc._mission_started(log):
                ready, deadline = time.time(), time.time() + a.budget
            have = len(list(out.glob("seq_*.png")))
            if have >= a.frames + 1:
                written = time.time() + 2   # the last PNG's writer is the engine's present thread
                while time.time() < written and not all(png_complete(p) for p in out.glob("seq_*.png")):
                    time.sleep(0.1)
                done = True
                break
            if have != last:
                last = have
            time.sleep(0.5)
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()
                try:
                    proc.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    pass
        host_lease.game_over(proc)   # comparing the pictures below took 10 to 130 s with the card in hand
    _ack = out / "ui_commands.txt.ack"
    if a.commands and _ack.exists():
        (out / "ui_ack.txt").write_text(_ack.read_text(encoding="utf-8", errors="replace"), encoding="utf-8")   # .ack is not a copied-back extension on the box
    pngs = sorted(out.glob("seq_*.png"))
    diffs = frame_diffs(pngs) if pngs else []
    summary = {"mission": mission, "park": spec, "wall_s": round(time.time() - t0, 1), "pngs": len(pngs), "wanted": a.frames + 1,
               "complete": done and len(pngs) >= a.frames + 1, "frames": diffs}
    (out / "seq_summary.json").write_text(json.dumps(summary, indent=1), encoding="utf-8")
    lines = [f"{d['frame']}  mean_abs={d['mean_abs']}  changed%={d['changed_pct']}  max={d['max']}" for d in diffs]
    (out / "seq_summary.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    compact_sequence(pngs)
    print(f"[seq] {len(pngs)}/{a.frames + 1} frames in {summary['wall_s']}s -> {out}")
    print("\n".join(lines[:60]))
    return 0 if summary["complete"] else 1


if __name__ == "__main__":
    sys.exit(main())

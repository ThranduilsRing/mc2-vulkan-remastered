"""RELEASE-10: record a fullscreen player launch on the owner's monitor and attribute its timeline.

The owner's complaint (12-09): "a single frame command window, then blank screen, then the intro.bik after 5 seconds or so".
This harness launches the installed game the way a player does (fullscreen, on the real desktop), grabs the desktop composite
as fast as PIL.ImageGrab allows (~15-25 fps at 3840x2160; the frame interval is the timing resolution and is recorded), polls
the top-level windows for any console host window and for the game window, and reads the engine's [TIME] startup phases.

Outputs in --out:
  timeline.json  frames (harness seconds since spawn, kind desktop/black/image, mean luma), console windows seen, game window
                 shown time, engine phases aligned to the harness clock through the window reveal (splash_presented), verdict
  frames/        downscaled JPEG of every grabbed frame (t in the name)
  sheet.png      contact sheet of the first --sheet-seconds
  launch.webp    animated WebP at the real frame intervals (the "recording" the owner glances at)
  mc2.log        the engine's stdout

On-screen by design: a desktop-composite grabber (scripts/check-background-launch.py COMPOSITE_CAPTURE_FILES). It refuses to
run while the owner's game runs (whose_mc2 exit 3) and holds onscreen.lock in the scratch root (one on-screen run across lanes).
"""
from __future__ import annotations

import argparse
import ctypes
import json
import os
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import console_child  # noqa: E402

from smoke_lib.paths import onscreen_lock  # noqa: E402

ONSCREEN_LOCK = Path(onscreen_lock())   # the cross-lane on-screen lock on the owner PC (profile_4k.py)
WHOSE_MC2 = Path("A:/Games/mc2-ops/whose_mc2.py")  # drive-path: ok owner-state probe lives in the ops folder on the owner PC
CONSOLE_CLASSES = ("ConsoleWindowClass", "CASCADIA_HOSTING_WINDOW_CLASS", "PseudoConsoleWindow")
PHASE_RE = re.compile(r"\[TIME\] t=\s*(?P<t>[\d.]+)s\s+phase=(?P<name>\S+)")
BLACK_LUMA = 8.0          # mean 0..255 luma at or below which a frame is black (a cleared swapchain, a blank fullscreen)
BLACK_STD = 4.0
DESKTOP_DIFF = 6.0        # mean absolute difference to the pre-launch desktop below which a frame still shows the desktop
THUMB = (960, 540)


# --- pure functions (scripts/tests/test_launch_timeline.py) -------------------------------------------------------------------

def parse_phases(log_text):
    """{phase: engine seconds since main()} from the [TIME] lines; the first occurrence of a phase wins."""
    phases = {}
    for m in PHASE_RE.finditer(log_text):
        phases.setdefault(m["name"], float(m["t"]))
    return phases


def classify(luma, std, desktop_diff):
    """'desktop' (the pre-launch desktop still shows), 'black' (a blank screen) or 'image' (anything the game drew)."""
    if desktop_diff is not None and desktop_diff < DESKTOP_DIFF:
        return "desktop"
    if luma <= BLACK_LUMA and std <= BLACK_STD:
        return "black"
    return "image"


def frame_stats(rgb, baseline=None):
    """(mean luma, luma std, mean abs difference to the baseline luma or None) of an HxWx3 uint8 array."""
    import numpy as np
    luma = rgb[..., 0] * 0.299 + rgb[..., 1] * 0.587 + rgb[..., 2] * 0.114
    diff = None if baseline is None or baseline.shape != luma.shape else float(np.abs(luma - baseline).mean())
    return float(luma.mean()), float(luma.std()), diff, luma


def align(phases, window_shown_s):
    """Harness-clock offset of the engine clock: the game window is revealed right after the splash is presented
    (gameosmain.cpp show_window -> startup_phase("splash_presented")). None when either side is missing."""
    if window_shown_s is None or "splash_presented" not in phases:
        return None
    return window_shown_s - phases["splash_presented"]


def verdict(frames, consoles, window_shown_s, phases, goal_s=1.0):
    """The owner's three complaints as numbers: console frames, time to the first game image, black time before the movie."""
    offset = align(phases, window_shown_s)
    # only frames at or after the game window reveal can be the game: a desktop change before it is not a first image
    first_image = next((f["t"] for f in frames if f["kind"] == "image" and window_shown_s is not None
                        and f["t"] >= window_shown_s), None)
    movie = phases.get("first_movie_frame_uploaded")
    movie_s = movie + offset if movie is not None and offset is not None else None
    black, last = 0.0, None
    for f in frames:
        if last is not None and last["kind"] == "black" and (movie_s is None or last["t"] < movie_s):
            black += min(f["t"], movie_s) - last["t"] if movie_s is not None else 0.0
        last = f
    gaps = [b["t"] - a["t"] for a, b in zip(frames, frames[1:])]
    return {
        "console_windows": len(consoles),
        "first_image_s": first_image,
        "first_image_ok": first_image is not None and first_image <= goal_s,
        "goal_s": goal_s,
        "black_s_before_movie": round(black, 3) if movie_s is not None else None,
        "movie_first_frame_s": None if movie_s is None else round(movie_s, 3),
        "engine_offset_s": None if offset is None else round(offset, 3),
        "frame_interval_ms_p50": round(statistics.median(gaps) * 1000, 1) if gaps else None,
        "valid_capture": offset is not None and movie is not None and first_image is not None,
        "pass": (not consoles and offset is not None and movie is not None
                 and first_image is not None and first_image <= goal_s),
    }


# --- on-screen run -----------------------------------------------------------------------------------------------------------

def _windows():
    """[(hwnd, pid, class, title, visible)] of every top-level window."""
    from ctypes import wintypes
    u32 = ctypes.windll.user32
    out = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
    def cb(hwnd, _):
        pid = wintypes.DWORD()
        u32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        cls, title = ctypes.create_unicode_buffer(256), ctypes.create_unicode_buffer(256)
        u32.GetClassNameW(hwnd, cls, 256)
        u32.GetWindowTextW(hwnd, title, 256)
        out.append((int(hwnd or 0), pid.value, cls.value, title.value, bool(u32.IsWindowVisible(hwnd))))
        return True

    u32.EnumWindows(cb, 0)
    return out


def _owner_game_running():
    try:
        r = subprocess.run([sys.executable, str(WHOSE_MC2)], capture_output=True, text=True, timeout=60,
                           **console_child.child_kwargs(redirected=True))
    except (OSError, subprocess.TimeoutExpired) as exc:
        print(f"[launch-timeline] owner-state probe failed: {exc}")
        return True
    if r.returncode != 0:
        print(f"[launch-timeline] owner-state probe exit {r.returncode}: {r.stdout} {r.stderr}")
    return r.returncode != 0


def spawn_anchored(spawn):
    """(process, t0): t=0 is the CreateProcess return, not the call. nofocus.spawn first vets the exe and may wait for the
    host lease, none of which is the game's startup (review HIGH2)."""
    proc = spawn()
    return proc, time.perf_counter()


def record(exe, out, seconds, sheet_seconds, goal_s):
    from PIL import Image, ImageGrab
    import numpy as np
    from smoke_lib import nofocus
    out.mkdir(parents=True, exist_ok=True)
    (out / "frames").mkdir(exist_ok=True)
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(2)   # physical pixels, or a scaled desktop grabs a quarter of the screen
    except OSError:
        ctypes.windll.user32.SetProcessDPIAware()
    before = {w[0] for w in _windows() if w[4]}
    base = ImageGrab.grab().convert("RGB").resize(THUMB)
    baseline = frame_stats(np.asarray(base))[3]
    os.environ["MC2_HARNESS_ALLOW_FOREGROUND"] = "1"      # nofocus grants offscreen=False only to a user-present run
    env = {k: v for k, v in os.environ.items() if k not in ("MC2_WINDOW_OFFSCREEN", "MC2_WIDTH", "MC2_HEIGHT")}
    env.update(MC2_WINDOWED="0", MC2_LOG="1")
    frames, consoles, shown = [], {}, None
    with open(out / "mc2.log", "wb") as log:
        def launch():
            return nofocus.spawn([str(exe)], cwd=str(exe.parent), env=env, show_window=True, offscreen=False,
                                 small_window=False, stdout=log, stderr=subprocess.STDOUT)

        proc, t0 = spawn_anchored(launch)
        try:
            while (t := time.perf_counter() - t0) < seconds:
                for hwnd, pid, cls, title, visible in _windows():
                    if not visible or hwnd in before:
                        continue
                    if cls in CONSOLE_CLASSES and hwnd not in consoles:
                        consoles[hwnd] = {"t": round(t, 3), "class": cls, "title": title, "pid": pid}
                    if pid == proc.pid and shown is None:
                        shown = round(t, 3)
                img = ImageGrab.grab().convert("RGB").resize(THUMB)
                luma, std, diff, _ = frame_stats(np.asarray(img), baseline)
                kind = classify(luma, std, diff)
                name = f"frames/{len(frames):04d}_{t:07.3f}.jpg"
                img.save(out / name, quality=80)
                frames.append({"t": round(t, 3), "kind": kind, "luma": round(luma, 1), "diff": None if diff is None else round(diff, 1),
                               "file": name})
                if proc.poll() is not None:
                    break
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    proc.kill()
    phases = parse_phases((out / "mc2.log").read_text(encoding="utf-8", errors="replace"))
    result = {"exe": str(exe), "seconds": seconds, "frames": frames, "console_windows": list(consoles.values()),
              "window_shown_s": shown, "phases": phases,
              "verdict": verdict(frames, list(consoles.values()), shown, phases, goal_s)}
    (out / "timeline.json").write_text(json.dumps(result, indent=1), encoding="utf-8")
    write_sheet(out, frames, sheet_seconds)
    write_webp(out, frames)
    return result


def write_sheet(out, frames, sheet_seconds, columns=8, thumb=(320, 180)):
    from PIL import Image, ImageDraw
    shots = [f for f in frames if f["t"] <= sheet_seconds]
    if not shots:
        return None
    rows = (len(shots) + columns - 1) // columns
    sheet = Image.new("RGB", (columns * thumb[0], rows * (thumb[1] + 18)), (16, 16, 16))
    draw = ImageDraw.Draw(sheet)
    for i, f in enumerate(shots):
        x, y = (i % columns) * thumb[0], (i // columns) * (thumb[1] + 18)
        with Image.open(out / f["file"]) as im:
            sheet.paste(im.resize(thumb), (x, y))
        draw.text((x + 4, y + thumb[1] + 3), f"{f['t']:.2f}s {f['kind']}", fill=(230, 230, 230))
    sheet.save(out / "sheet.png")
    return out / "sheet.png"


def write_webp(out, frames):
    from PIL import Image
    if not frames:
        return None
    images = [Image.open(out / f["file"]) for f in frames]
    durations = [max(1, int(round((b["t"] - a["t"]) * 1000))) for a, b in zip(frames, frames[1:])] + [500]
    images[0].save(out / "launch.webp", save_all=True, append_images=images[1:], duration=durations, loop=0, quality=70)
    for im in images:
        im.close()
    return out / "launch.webp"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--exe", type=Path, required=True, help="installed mc2.exe (a lane's own install, never the owner's)")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--seconds", type=float, default=15.0, help="recording length from spawn (the logo movie starts within it)")
    ap.add_argument("--sheet-seconds", type=float, default=8.0)
    ap.add_argument("--goal", type=float, default=1.0, help="first-image goal in seconds (owner: about 1 s)")
    args = ap.parse_args()
    if _owner_game_running():
        print("[launch-timeline] NOT RUN: owner-state probe did not confirm exit 0")
        return 3
    try:
        fd = os.open(ONSCREEN_LOCK, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
    except FileExistsError:
        print(f"[launch-timeline] NOT RUN: {ONSCREEN_LOCK} is held by another on-screen run")
        return 4
    os.write(fd, f"launch_timeline pid={os.getpid()}\n".encode())
    os.close(fd)
    try:
        result = record(args.exe.resolve(), args.out.resolve(), args.seconds, args.sheet_seconds, args.goal)
    finally:
        ONSCREEN_LOCK.unlink(missing_ok=True)
    v = result["verdict"]
    print(f"[launch-timeline] console_windows={v['console_windows']} first_image_s={v['first_image_s']} "
          f"black_s_before_movie={v['black_s_before_movie']} movie_first_frame_s={v['movie_first_frame_s']} "
          f"frame_interval_ms_p50={v['frame_interval_ms_p50']} {'PASS' if v['pass'] else 'FAIL'} -> {args.out / 'timeline.json'}")
    if not v["valid_capture"]:
        print("[launch-timeline] INCONCLUSIVE: no confirmed game-window capture or a startup mark is missing")
    return 0 if v["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())

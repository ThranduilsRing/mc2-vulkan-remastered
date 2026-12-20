# scripts/smoke_lib/menu_shot.py
"""Capture the MAIN MENU (run_smoke --menu-shot): boot to the main menu, take three frames of it, and let the game end the run itself.

WHAT: the engine's menu-shot hook (code/mainmenu.cpp, MC2_SCREENSHOT_AT_FRAME=-6) saves <MC2_SCREENSHOT_PATH>.menu1/.menu2/.menu3.tga on
the 8th main-menu render after the intro movie and 3 s and 6 s of real time later, logs `[MENU_SHOT] ... done`, and then quits through the normal quit path.
WHY: the front-end boot (MC2_BOOT_TO_BAY / a mission) would leave the menu at once, so this mode sets neither and nothing is driven or
clicked: the harness only launches the game (nofocus.run: no focus, cursor or desktop contact, registered child, host lease) and waits for the
process to exit within a timeout (nofocus.run's own timeout handling kills a game that never finishes).
Pass-through: MC2_USER_DIR, MC2_ACTIVE_MOD, the GPU choice (MC2_HARNESS_GPU) and every other MC2_* of the caller's environment.
"""
from __future__ import annotations

import os
import re
import struct
import subprocess
import time
from pathlib import Path
from typing import Callable, Optional

from . import nofocus, render_resolution

SHOT_NAMES = ("menu1", "menu2", "menu3")
DONE_RE = re.compile(r"\[MENU_SHOT\] done ok=(?P<ok>\w+) (?P<w>\d+)x(?P<h>\d+)")
SHOT_RE = re.compile(r"\[MENU_SHOT\] frame=(?P<frame>\d+) ok=(?P<ok>\w+)")
# Everything that would leave the menu or turn the run into a mission/smoke run.
STRIP_ENV = ("MC2_SMOKE_MODE", "MC2_HEARTBEAT", "MC2_SMOKE_SEED", "MC2_SMOKE_FIXED_TIMESTEP", "MC2_BOOT_TO_BAY", "MC2_BOOT_TO_MISSION",
             "MC2_BOOT_TO_SCREEN", "MC2_SOAK_AUTOWIN", "MC2_SOAK_AUTO_PURCHASE", "MC2_SOAK_WIN_AFTER_SEC")
DEFAULT_TIMEOUT_S = 120


def menu_shot_env(env: dict, stem: Path, width: int, height: int, skip_intro: bool = True) -> dict:
    """Mutate env into the menu-shot boot and return it."""
    for k in STRIP_ENV:
        env.pop(k, None)
    env.update(render_resolution.size_env(width, height))
    env["MC2_SCREENSHOT_AT_FRAME"] = "-6"
    env["MC2_SCREENSHOT_PATH"] = str(stem)
    env["MC2_LOG"] = "1"                 # without it stdout goes to NUL and no marker survives
    env["MC2_NO_CURSOR_GRAB"] = "1"
    env.pop("MC2_MENU_CANARY_SKIP_INTRO", None)
    if skip_intro:
        env["MC2_MENU_CANARY_SKIP_INTRO"] = "1"
    return env


def game_argv(exe: Path) -> "list[str]":
    return [str(exe), "--profile", "stock"]


def tga_size(path: Path) -> Optional["tuple[int, int]"]:
    """(width, height) of a TGA, None when the file is missing, short, not an image type, 0x0, or truncated before its pixel data."""
    try:
        with path.open("rb") as f:
            head = f.read(18)
        total = path.stat().st_size
    except OSError:
        return None
    if len(head) != 18:
        return None
    id_len, _cmap, img_type = head[0], head[1], head[2]
    w, h = struct.unpack("<HH", head[12:16])
    bpp = head[16]
    if img_type not in (2, 3, 10, 11) or w == 0 or h == 0 or bpp not in (8, 16, 24, 32):
        return None
    need = 18 + id_len + (w * h * (bpp // 8) if img_type in (2, 3) else 1)
    return (w, h) if total >= need else None


def parse_log(text: str) -> dict:
    """Pure: the hook's log lines -> {shots_requested, done, done_ok}."""
    done = DONE_RE.search(text)
    return {"shots_requested": len(SHOT_RE.findall(text)), "done": bool(done), "done_ok": bool(done and done.group("ok").lower() == "true")}


def run_menu_shot(exe: Path, out_dir: Path, width: int = render_resolution.PINNED_WIDTH, height: int = render_resolution.PINNED_HEIGHT,
                  timeout_s: float = DEFAULT_TIMEOUT_S, skip_intro: bool = True, extra_env: Optional[dict] = None,
                  run: Callable = nofocus.run) -> dict:
    """Launch the game at the main menu, wait for it to end itself, collect the three shots. Log in out_dir/menu_shot.log."""
    out_dir.mkdir(parents=True, exist_ok=True)
    env = menu_shot_env(os.environ.copy(), out_dir / "menu", width, height, skip_intro)
    env.update(extra_env or {})
    t0 = time.perf_counter()
    timed_out, returncode, text = False, None, ""
    try:
        res = run(game_argv(exe), capture_output=True, timeout=timeout_s, env=env, cwd=str(Path(exe).resolve().parent),
                  text=True, errors="replace")
        returncode, text = res.returncode, res.stdout or ""
    except subprocess.TimeoutExpired:
        timed_out = True
    (out_dir / "menu_shot.log").write_text(text, encoding="utf-8", errors="replace")
    shots = {}
    for name in SHOT_NAMES:
        p = out_dir / f"menu.{name}.tga"
        size = tga_size(p)
        if size:
            shots[name] = {"path": str(p), "width": size[0], "height": size[1]}
    info = parse_log(text)
    ok = (not timed_out and returncode == 0 and info["done_ok"] and len(shots) == len(SHOT_NAMES)
          and all((s["width"], s["height"]) == (width, height) for s in shots.values()))
    reason = "" if ok else ("timeout" if timed_out else "exit_code" if returncode else "no_done" if not info["done"]
                            else "done_not_ok" if not info["done_ok"] else "shots_missing" if len(shots) < len(SHOT_NAMES) else "wrong_size")
    return {"mode": "menu_shot", "result": "pass" if ok else "fail", "reason": reason, "width": width, "height": height,
            "returncode": returncode, "timed_out": timed_out, "wall_s": round(time.perf_counter() - t0, 2), "shots": shots,
            "active_mod": os.environ.get("MC2_ACTIVE_MOD", ""), **info}

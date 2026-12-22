#!/usr/bin/env python3
"""Khronos synchronization validation of the ImGui demo, a window resize and the planted-hazard canary, on the PC (RTX 2070).

    py -3 tools/local_syncval.py imgui  --install D:/mc2-installs/<lane>
    py -3 tools/local_syncval.py resize --install D:/mc2-installs/<lane>
    py -3 tools/local_syncval.py canary --install D:/mc2-installs/<canary-install>      # PASS only if the deliberate hazard is reported
    py -3 tools/local_syncval.py resize --install <canary-install> --planted            # PASS only if the grader FAILS (it sees the hazard)

WHAT: the `syncval:imgui|resize|canary` rows of tools/box_run.py without the Linux box (xdotool + a Linux window). One direct engine
launch per row (MC2_VULKAN_VALIDATION=sync, mc2_01, stock profile) through nofocus.spawn: host game lease, offscreen window, no
activation, no focus. Input never touches the OS: the engine's own MC2_INPUT_SCRIPT feeds the F key; resize uses SetWindowPos on the
engine's window by PID (the window_cycle.py machinery). Evidence of a fresh frame is a `shot` TGA taken after each step, whose pixel size
must equal the measured client size.
WHY: the box is going away; these three rows had no other host.
The canary install must be built from a tree with tests/syncval/canary_producer_handoff_barrier.patch applied: tools/local_canary.py does it.
"""
from __future__ import annotations

import argparse
import ctypes
import os
import re
import struct
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
from smoke_lib import nofocus, runner  # noqa: E402
from smoke_lib.paths import SCRATCH_ROOT  # noqa: E402
import window_cycle  # noqa: E402

SIZES = ((1100, 700), (1500, 900))   # client sizes, the box row's two steps
VAL_LINE = re.compile(r"\[VK_VALIDATION v1\][^\n]*severity=error[^\n]*")
HAZARD = "SYNC-HAZARD"
# Findings present on main on the RTX 2070 with VVL 1.4.350 (measured 2026-12-09 on 6e89071d4; real engine issues, not harness faults).
BASELINE_2070 = ("VUID-VkShaderModuleCreateInfo-pCode-08740", "VUID-vkCmdDispatch-imageLayout-00344",
                 "VUID-VkDeviceAddress-size-11364", "VUID-vkCmdDraw-None-09600")
LAYER_LIVE = "id=layer_enabled"


def tga_size(path: Path):
    try:
        h = path.read_bytes()[:18]
        return struct.unpack("<HH", h[12:16]) if len(h) == 18 else None
    except OSError:
        return None


def tga_differs(a: Path, b: Path) -> float:
    """Fraction of bytes that differ between two same-size captures (the demo window must change the picture)."""
    x, y = a.read_bytes(), b.read_bytes()
    if len(x) != len(y) or not x:
        return 1.0
    return sum(1 for i in range(18, len(x), 4) if x[i:i + 3] != y[i:i + 3]) / max(1, (len(x) - 18) // 4)


def grab_window(hwnd, path: Path) -> bool:
    """Composited window pixels through PrintWindow(PW_RENDERFULLCONTENT): what DWM shows, ImGui overlay included, with the window
    left offscreen and unfocused. (The engine's `shot` readback is the scene before the overlay, so it cannot show the demo window.)"""
    from PIL import Image
    u32, g32 = ctypes.windll.user32, ctypes.windll.gdi32
    r = wintypes.RECT()
    u32.GetClientRect(hwnd, ctypes.byref(r))
    w, h = r.right - r.left, r.bottom - r.top
    if w <= 0 or h <= 0:
        return False
    wdc = u32.GetWindowDC(hwnd)
    mdc = g32.CreateCompatibleDC(wdc)
    bmp = g32.CreateCompatibleBitmap(wdc, w, h)
    g32.SelectObject(mdc, bmp)
    ok = bool(u32.PrintWindow(hwnd, mdc, 3))   # PW_CLIENTONLY | PW_RENDERFULLCONTENT

    class BIH(ctypes.Structure):
        _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG), ("biHeight", wintypes.LONG), ("biPlanes", wintypes.WORD),
                    ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD), ("biSizeImage", wintypes.DWORD),
                    ("x", wintypes.LONG), ("y", wintypes.LONG), ("a", wintypes.DWORD), ("b", wintypes.DWORD)]
    bih = BIH(ctypes.sizeof(BIH), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    buf = ctypes.create_string_buffer(w * h * 4)
    g32.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bih), 0)
    g32.DeleteObject(bmp)
    g32.DeleteDC(mdc)
    u32.ReleaseDC(hwnd, wdc)
    Image.frombuffer("RGBA", (w, h), buf, "raw", "BGRA", 0, 1).convert("RGB").save(path)
    return ok


def img_diff_fraction(a: Path, b: Path) -> float:
    from PIL import Image, ImageChops
    ia, ib = Image.open(a).convert("RGB"), Image.open(b).convert("RGB")
    if ia.size != ib.size:
        return 1.0
    d = ImageChops.difference(ia, ib).convert("L").point(lambda v: 255 if v > 24 else 0)
    return sum(1 for v in d.getdata() if v) / (ia.size[0] * ia.size[1])


def client_size(u32, hwnd):
    r = wintypes.RECT()
    u32.GetClientRect(hwnd, ctypes.byref(r))
    return r.right - r.left, r.bottom - r.top


def set_client_size(u32, hwnd, w, h) -> tuple:
    """Resize so the CLIENT area is w x h (outer size = client + the frame measured from GetWindowRect)."""
    for _ in range(3):
        cw, ch = client_size(u32, hwnd)
        outer = wintypes.RECT()
        u32.GetWindowRect(hwnd, ctypes.byref(outer))
        ow, oh = outer.right - outer.left, outer.bottom - outer.top
        if (cw, ch) == (w, h):
            break
        u32.SetWindowPos(hwnd, None, 0, 0, ow + (w - cw), oh + (h - ch),
                         window_cycle.SWP_NOMOVE | window_cycle.SWP_NOZORDER | window_cycle.SWP_NOACTIVATE)
        time.sleep(0.6)
    return client_size(u32, hwnd)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("arm", choices=("imgui", "resize", "canary"))
    ap.add_argument("--install", required=True)
    ap.add_argument("--mission", default="mc2_01")
    ap.add_argument("--duration", type=int, default=26)
    ap.add_argument("--settle", type=float, default=4.0, help="seconds after mission_ready before the first script step")
    ap.add_argument("--load-timeout", type=int, default=900)
    ap.add_argument("--waive", action="append", default=[], metavar="VUID", help="validation id reported but not graded red (a reviewed known finding; printed)")
    ap.add_argument("--waive-2070-baseline", action="store_true",
                    help="waive the four VUIDs the engine reports on the 2070 with Khronos layer 1.4.350 today (see docs/box-exit.md); every other error stays red")
    ap.add_argument("--planted", action="store_true", help="run against a canary install and PASS only if this arm's grader FAILS on the planted SYNC-HAZARD")
    ap.add_argument("--out", default=None)
    a = ap.parse_args(argv)
    if sys.platform != "win32":
        print("local_syncval: Win32 only")
        return 2
    install = Path(a.install)
    out = Path(a.out or os.path.join(os.environ.get("MC2_LANE_SCRATCH", SCRATCH_ROOT), f"syncval_{a.arm}"))
    out.mkdir(parents=True, exist_ok=True)
    if not (install / "mc2.exe").is_file():
        print(f"local_syncval: no mc2.exe in {install}")
        return 2
    ctypes.windll.user32.SetProcessDPIAware()   # client sizes below are physical pixels
    u32 = window_cycle._user32()
    u32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    u32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]

    env = os.environ.copy()
    for k in runner.unregistered_ambient(env):
        env.pop(k, None)
    env.update(runner.FORCED_ENV)
    for k, v in runner.SOFT_ENV.items():
        env.setdefault(k, v)
    for k in runner.POPPED_ENV:
        env.pop(k, None)
    env.update({"MC2_VULKAN_VALIDATION": "sync", "MC2_VK_DEVICE": "2070"})
    if a.arm == "imgui":
        env["MC2_IMGUI_DEMO"] = "1"
        (out / "ui.txt").write_text('wait 1100\nkey "F"\nwait 600\n', encoding="utf-8")
        env["MC2_UI_SCRIPT"] = str(out / "ui.txt")   # feeds ImGui focus + keys itself, so an offscreen unfocused window still toggles the demo
    script = out / "script.txt"
    script.write_text("", encoding="utf-8")
    env["MC2_INPUT_SCRIPT"] = str(script)
    for old in out.glob("*.tga"):
        old.unlink()
    log = out / "game.log"
    argv_exe = [str(install / "mc2.exe"), "--profile", "stock", "--mission", a.mission, "--duration", str(a.duration)]
    problems: list[str] = []
    facts: list[str] = []
    shots: list = []

    def say(cmd):
        with open(script, "a", encoding="utf-8") as fs:
            fs.write(cmd + "\n")

    with open(log, "w", encoding="utf-8", errors="replace") as fo:
        proc = nofocus.spawn(argv_exe, show_window=True, cwd=str(install), stdout=fo, stderr=subprocess.STDOUT, env=env)
        try:
            hwnd = None
            if window_cycle.wait_for(lambda: proc.poll() is not None or window_cycle.find_window(u32, proc.pid) is not None, 90):
                hwnd = window_cycle.find_window(u32, proc.pid)
            if hwnd is None:
                problems.append(f"no engine window (exit={proc.poll()})")
            else:
                # The mission load alone can take minutes on a loaded PC: the script starts only once the engine says mission_ready.
                ready = window_cycle.wait_for(lambda: proc.poll() is not None or "event=mission_ready" in log.read_text(encoding="utf-8", errors="replace"),
                                              a.load_timeout, 2.0)
                if not ready:
                    problems.append(f"mission_ready not seen within {a.load_timeout}s")
                time.sleep(a.settle)
                if a.arm == "imgui":
                    grab_window(hwnd, out / "imgui_before.png")
                    time.sleep(6.0)   # the UI script presses F at frame ~1100
                    grab_window(hwnd, out / "imgui_after.png")
                    time.sleep(1.0)
                elif a.arm == "resize":
                    for i, (w, h) in enumerate(SIZES):
                        got = set_client_size(u32, hwnd, w, h)
                        facts.append(f"client {w}x{h} -> measured {got[0]}x{got[1]}")
                        if got != (w, h):
                            problems.append(f"client size step {i}: wanted {w}x{h}, got {got[0]}x{got[1]}")
                        time.sleep(2.0)
                        say(f"shot {(out / f'resize_{i}.tga').as_posix()}")
                        time.sleep(2.5)
                        shots.append((out / f"resize_{i}.tga", got))
            rc = proc.wait(timeout=a.duration + 180)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            rc = -1
            problems.append("engine did not exit by itself (killed)")
    text = log.read_text(encoding="utf-8", errors="replace")
    all_errs = VAL_LINE.findall(text)
    if a.waive_2070_baseline:
        a.waive = [*a.waive, *BASELINE_2070]
    errs = [ln for ln in all_errs if not any(w in ln for w in a.waive)]
    if len(all_errs) != len(errs):
        facts.append(f"waived {len(all_errs) - len(errs)} validation error line(s) via --waive {a.waive}")
    hazards = text.count(HAZARD)
    layer = LAYER_LIVE in text
    facts.append(f"exit={rc} layer_live={layer} validation_errors={len(errs)} sync_hazard_lines={hazards}")

    if a.arm == "canary":
        ok = layer and hazards > 0
        if not layer:
            problems.append("validation layer not live")
        if hazards == 0:
            problems.append("no SYNC-HAZARD reported: validation is not live or the canary exe is stale")
    else:
        if rc != 0:
            problems.append(f"engine exit {rc}")
        if not layer:
            problems.append("validation layer not live")
        if errs or hazards:
            problems.append(f"{len(errs)} validation errors, {hazards} SYNC-HAZARD lines")
        if a.arm == "imgui":
            b, af = out / "imgui_before.png", out / "imgui_after.png"
            if not (b.is_file() and af.is_file()):
                problems.append("imgui window grabs missing")
            else:
                frac = img_diff_fraction(b, af)
                facts.append(f"imgui: {frac * 100:.1f}% of window pixels changed (>24/255) between before/after F; see {af}")
                if "[UI_SCRIPT] complete" not in text and "step=2" not in text:
                    problems.append("F key never delivered (no UI_SCRIPT step result)")
                if frac < 0.02:
                    problems.append(f"demo window not visible: only {frac * 100:.2f}% pixels changed after F")
        else:
            for p, want in shots if a.arm == "resize" else []:
                sz = tga_size(p)
                facts.append(f"{p.name} pixel size {sz}")
                if sz is None:
                    problems.append(f"{p.name} missing: no fresh frame after the resize")
                elif tuple(sz) != tuple(want):
                    problems.append(f"{p.name} is {sz}, client is {want}: stale frame")
        ok = not problems
    for f in facts:
        print(f"[syncval-local] {f}")
    for pr in problems:
        print(f"[syncval-local] problem: {pr}")
    verdict = "PASS" if ok else "FAIL"
    if a.planted:
        # A failure only counts when the planted hazard itself is in it: unrelated findings must not make this pass.
        detected = (not ok) and hazards > 0
        print(f"[syncval-local] {a.arm} against the planted hazard: grader says {verdict}, sync_hazard_lines={hazards} -> "
              f"{'DETECTED' if detected else 'MISSED (the planted hazard did not make the grader fail)'}")
        return 0 if detected else 1
    print(f"[syncval-local] {a.arm}: {verdict} log={log}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

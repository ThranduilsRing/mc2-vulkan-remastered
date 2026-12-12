#!/usr/bin/env python3
"""GAMEPLAY-04.2 scripted pick repro (box `gpu:` row): can a player pick/attack an enemy mech standing under trees/props?

    gpu:python3 tools/box/pick_repro.py discover            # boot mc2_01, dump lance/enemy/tree/building layout + a screenshot
    gpu:python3 tools/box/pick_repro.py trials [--n-tree 8]  # 12 trials: tree x8 (4 yaws x 2 distances), prop x2, empty-ground x2

Every trial uses a REAL click: the engine's own scripted input player (MC2_INPUT_SCRIPT `click X Y r`) feeds the mouse, so
MIF.UpdateTarget -> findObjectByMouse -> handleOrders run for real. `order attack` is never used (it bypasses picking).
Evidence per trial (MC2_DIAG_TAGS=PICK jsonl + UI-command acks): staging acks, enemy blip/contact, hover coordinates for the
enemy AND the occluder, the PICK candidate/winner events at the click coordinates, and the attacker's attackTarget afterwards.
Verdict per trial: PASS (winner == enemy and attack target == enemy), REPRODUCED(<predicate>) or INCONCLUSIVE(<why>).
Needs $I (install dir) and $OUT (report dir) from box_run. Writes $OUT/pick_repro/{trials.json,summary.txt,diag.jsonl,game.log,ack.txt}.
"""
import argparse, json, os, re, subprocess, sys, time
from pathlib import Path

def _cc_kw(redirected=False):
    """Console-child rule (scripts/console_child.py): no console window from a consoleless parent."""
    try:
        import os as _os, sys as _sys
        from pathlib import Path as _P
        for _d in [_P(__file__).resolve().parent, *_P(__file__).resolve().parents, _P("A:/Games/mc2-maintools")]:  # drive-path: ok PC-only maintools fallback
            if (_d / "scripts" / "console_child.py").is_file():
                _sys.path.insert(0, str(_d / "scripts")); break
        import console_child
        return console_child.child_kwargs(redirected=redirected)
    except Exception:
        return {"creationflags": 0x08000000} if __import__("os").name == "nt" else {}


I = Path(os.environ.get("I") or os.environ.get("INSTALL") or ".")
OUT = Path(os.environ.get("OUT") or "/tmp/pick_repro_out") / "pick_repro"


class Game:
    def __init__(self, w, h, mission, extra_env=None):
        OUT.mkdir(parents=True, exist_ok=True)
        self.cmdf, self.ackf, self.scrf = OUT / "ui.txt", OUT / "ui.txt.ack", OUT / "input.script"
        self.diag, self.log = OUT / "diag.txt", OUT / "game.log"
        for f in (self.cmdf, self.scrf, self.diag):
            f.write_text("")
        self.ackf.unlink(missing_ok=True)
        env = dict(os.environ, MC2_WIDTH=str(w), MC2_HEIGHT=str(h), MC2_DEV_SHELL="1", MC2_UI_COMMAND_FILE=str(self.cmdf),
                   MC2_SMOKE_FIXED_TIMESTEP="1", MC2_DEV="1", MC2_SMOKE_MODE="1", MC2_NO_CURSOR_GRAB="1", MC2_TEST_SPAWN="1",
                   MC2_DIAG_TAGS="PICK,CMD_VERB", MC2_DIAGNOSTIC_TRACE_FILE=str(self.diag), MC2_INPUT_SCRIPT=str(self.scrf))
        env.update(extra_env or {})
        argv = ["xvfb-run", "-a", "-s", f"-screen 0 {w}x{h}x24", "./mc2", "--profile", "stock", "--mission", mission, "--duration", "1500"]
        self.fp = open(self.log, "w")
        self.proc = subprocess.Popen(argv, cwd=str(I), env=env, stdout=self.fp, stderr=subprocess.STDOUT, start_new_session=True, **_cc_kw(True))  # background-launch: allow Linux box xvfb child, no console window exists there
        self.ackoff = 0
        self.frame = 0

    def alive(self):
        return self.proc.poll() is None

    def cmd(self, line, timeout=40):
        """append one UI-command line, wait for ITS ack; returns (result_line, body_lines). Raises on timeout/death."""
        with open(self.cmdf, "a") as f:
            f.write(line + "\n")
        t0 = time.time()
        key = f"] {line} -> "
        while time.time() - t0 < timeout:
            if not self.alive():
                raise RuntimeError(f"game died before ack of {line!r}")
            txt = self.ackf.read_text(errors="replace") if self.ackf.exists() else ""
            lines = txt.splitlines()
            for i, l in enumerate(lines):
                if i < self.ackoff:
                    continue
                if key in l and l.startswith("[f="):
                    body = []
                    for b in lines[i + 1:]:
                        if b.startswith("[f="):
                            break
                        body.append(b)
                    self.ackoff = i + 1 + len(body)
                    m = re.match(r"\[f=(\d+)\]", l)
                    self.frame = int(m.group(1)) if m else self.frame
                    return l, body
            time.sleep(0.25)
        raise TimeoutError(f"no ack for {line!r}")

    def script(self, line):
        with open(self.scrf, "a") as f:
            f.write(line + "\n")

    def wait_frames(self, n, timeout=60):
        """block until the render frame counter advanced n frames (polled through mission_status acks)"""
        _, _ = self.cmd("mission_status")
        start = self.frame
        t0 = time.time()
        while self.frame - start < n and time.time() - t0 < timeout:
            time.sleep(0.4)
            self.cmd("mission_status")
        return self.frame - start >= n

    def diag_events(self, off):
        """PICK events appended since byte offset off -> (events, new offset)"""
        data = self.diag.read_bytes()
        ev = []
        for l in data[off:].decode("utf-8", "replace").splitlines():
            try:
                j = json.loads(l)
            except ValueError:
                continue
            ev.append(j)
        return ev, len(data)

    def stop(self):
        try:
            os.killpg(self.proc.pid, 15)
            self.proc.wait(timeout=15)
        except Exception:
            try:
                os.killpg(self.proc.pid, 9)
            except Exception:
                pass
        self.fp.close()


def parse_units(body):
    out = []
    for l in body:
        m = re.search(r"id=(\d+) name=(\S+) class=(\S+) team=(-?\d+) cmdr=(-?\d+) pos=\(([-\d.]+),([-\d.]+),([-\d.]+)\) hp=([\d.]+) sel=(\d) gui=(\d) inView=(\d)(.*)\]", l)
        if m:
            g = m.groups()
            out.append(dict(id=int(g[0]), name=g[1], cls=g[2], team=int(g[3]), cmdr=int(g[4]), x=float(g[5]), y=float(g[6]), z=float(g[7]),
                            hp=float(g[8]), gui=int(g[10]), inView=int(g[11]), flags=g[12].strip()))
    return out


def parse_trees(body):
    out = []
    for l in body:
        m = re.search(r"tree id=(-?\d+) pos=\(([-\d.]+),([-\d.]+),([-\d.]+)\) d=([\d.]+)", l)
        if m:
            out.append(dict(id=int(m.group(1)), x=float(m.group(2)), y=float(m.group(3)), z=float(m.group(4)), d=float(m.group(5))))
    return out


def screen_of(note_line):
    m = re.search(r"screen=\((-?\d+),(-?\d+)\) w=([-\d.]+)", note_line)
    return (int(m.group(1)), int(m.group(2)), float(m.group(3))) if m else None


def boot(g, timeout=240):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if not g.alive():
            raise RuntimeError("game exited during boot; see game.log")
        try:
            g.cmd("mission_status", timeout=4)
            return True
        except TimeoutError:
            pass
    raise TimeoutError("mission never went live")


def settle_hover(g, pid, tries=12):
    """hover <pid> until two consecutive projections agree (the camera goal-seek has settled); returns (x, y, w) in 800x600 script space"""
    prev = None
    for _ in range(tries):
        l, _b = g.cmd(f"hover {pid}")
        cur = screen_of(l)
        if cur and prev and abs(cur[0] - prev[0]) <= 1 and abs(cur[1] - prev[1]) <= 1:
            return cur
        prev = cur
        g.wait_frames(20)
    return None


def discover(g, a):
    boot(g)
    g.cmd("skip_intro")
    g.wait_frames(60)
    rep = {}
    _, b = g.cmd("list player"); pl = parse_units(b); rep["player"] = pl
    _, b = g.cmd("list enemy"); en = parse_units(b); rep["enemy"] = en
    _, b = g.cmd("list buildings"); rep["buildings_raw"] = b[:60]
    if pl:
        cx = sum(u["x"] for u in pl) / len(pl); cy = sum(u["y"] for u in pl) / len(pl)
        _, b = g.cmd(f"trees_near {cx:.1f} {cy:.1f} 700"); rep["trees_near_lance"] = parse_trees(b)
    for e in en[:6]:
        _, b = g.cmd(f"trees_near {e['x']:.1f} {e['y']:.1f} 500"); e["trees"] = parse_trees(b)[:10]
    (OUT / "discover.json").write_text(json.dumps(rep, indent=1))
    if pl:
        g.cmd(f"camera {pl[0]['x']:.1f} {pl[0]['y']:.1f} 0 900 25")
        g.wait_frames(90)
        g.cmd("screenshot disc_pitch25"); g.wait_frames(10)
        g.cmd(f"camera {pl[0]['x']:.1f} {pl[0]['y']:.1f} 0 900 12")
        g.wait_frames(90)
        g.cmd("screenshot disc_pitch12"); g.wait_frames(10)
    print(json.dumps({k: (len(v) if isinstance(v, list) else v) for k, v in rep.items()}))
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mode", choices=["discover", "trials"])
    ap.add_argument("--mission", default="mc2_01")
    ap.add_argument("--size", default="1920x1080")
    ap.add_argument("--plan", default="", help="trials: JSON plan file written by the discover analysis")
    a = ap.parse_args()
    w, h = (int(x) for x in a.size.split("x"))
    g = Game(w, h, a.mission)
    try:
        if a.mode == "discover":
            rc = discover(g, a)
        else:
            import pick_trials  # tools/box/pick_trials.py (kept apart so discover stays tiny)
            rc = pick_trials.run(g, a, OUT)
    finally:
        shots = Path(I) / "dev_shell_out"
        if shots.is_dir():
            for f in shots.glob("*.tga"):
                try:
                    from PIL import Image
                    Image.open(f).save(OUT / (f.stem + ".png")); f.unlink()
                except Exception:
                    subprocess.call(["ffmpeg", "-loglevel", "error", "-y", "-i", str(f), str(OUT / (f.stem + ".png"))], **_cc_kw()); f.unlink()
        g.stop()
        if g.ackf.exists():
            (OUT / "ack.txt").write_text(g.ackf.read_text(errors="replace"))
    return rc


if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    sys.exit(main())

#!/usr/bin/env python3
"""Player-path harness: launch the game the way a player does and drive the real front end with scripted input.

Every other smoke boots straight into `--mission` under MC2_SMOKE_MODE (movie decode skipped) or uses MC2_BOOT_TO_* shortcuts, so
none of them exercises "main menu -> New Campaign -> mission 1 -> first comm video" or "main menu -> Load Game -> resume". This
runner does, with NO OS input: the engine's scripted input player (MC2_INPUT_SCRIPT, GameOS/gameos/gos_input.cpp) feeds mouse
position/buttons and keys into the same state gos_GetMouseInfo / gos_GetKeyStatus report, so the real GUI hit-testing and button
handlers run and the window can stay unfocused, minimised or parked off-screen (nofocus.spawn).

Scenario files live in tests/player_path/<name>.pp, one line each:
  #! timeout 600            hard wall-clock limit for the whole scenario (seconds)
  #! expect <regex>         a log line that must appear (all must)
  #! forbid <regex>         a log line that must NOT appear
  #! differ A B FRAC        captures {out}/A.tga and {out}/B.tga must differ in at least FRAC of sampled bytes (proves the camera moved, e.g. the intro pan)
  #! watch                  play-path gate: FAIL on a MAIN_STALL, a missing EXIT_REASON, a crash bundle, a frame over 250 ms after load; the run ends by WM_CLOSE (clean exit required)
  #! env K=V                engine env this scenario needs (a boot shortcut, a log gate; {out} in the value is the evidence directory); --env on the command line wins
  #! needs PATH             install-relative file/dir that must exist (the owner's mods, launcher_env.json); a gate install without it FAILS, never passes unprepared
  #! nonblank NAME          capture {out}/NAME.tga must be a drawn screen (not missing, flat, or a white/black wash)
  #! save NAME              the run must write savegame/NAME (new or rewritten) and it must parse as a campaign save; a screenshot is no save
  focuscycle N [hold_s]     harness-side: N alt-tab cycles as window messages (minimise/restore without activation); the window must answer after each
  await <regex> [seconds]   harness-side: wait until a log line matches (default 120 s), then continue
  setup save <src> <name>   harness-side: copy a fixture save into the profile savegame folder before launch
  <anything else>           forwarded to the engine script player (wait N | move X Y | click X Y [l|r] | key NAME | shot PATH | mark TEXT ...)
  {out} in a line is replaced by the evidence directory.
The last engine command should be `mark done`; the runner ends the game after seeing it. Result: PASS/FAIL per scenario, JSON in
<out>/<scenario>/result.json, exit code 0 only if every scenario passed.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
from smoke_lib import crash_delta, fingerprint, nofocus  # noqa: E402
from smoke_lib import via_menu  # noqa: E402

SCEN_DIR = ROOT / "tests" / "player_path"
from smoke_lib.paths import PROOF_ROOT

DEFAULT_PROOFS = Path((PROOF_ROOT + '/player-path'))
STRIP_ENV = via_menu.STRIP_ENV + ("MC2_BOOT_TO_BAY", "MC2_BOOT_VIDEO", "MC2_MENU_CANARY_SKIP_INTRO", "MC2_INPUT_SCRIPT")
ATTACHED = r"^\[INPUT_SCRIPT v1\] frame=\d+ cmd=mark harness-attached$"
ORPHAN_RECORD = "[CRASHBUNDLE] Reason: unclean exit: session pid "
DEFAULT_FORBID = [r"^CRASH:", r"MC2 Remastered Crash Report", r"requireOwner"]
REAL_SAVE_DIR = Path.home() / ".mechcommander2" / "savegame"   # the player's saves: a run must never write here
# owner 12-17 12:25: seconds-scale waits (an await under a minute, the exit after WM_CLOSE) are 5x: load-tolerant (worst seen: 5.8 s load
# gaps, 12 s main-thread stalls). Minute-scale ones (scenario wall clock, attach, longer awaits, mark done) keep their written values: the
# worst completed scenario ran 266 s of its 600 s (mods_switch, E:/mc2-live/proofs/merge-1217-104148/g1/gate.log).
LOAD_FACTOR = 5
SECONDS_SCALE_S = 60


def load_wait(secs: float) -> float:
    return secs * LOAD_FACTOR if secs < SECONDS_SCALE_S else secs


def real_saves_snapshot() -> dict:
    return {f.name: (f.stat().st_mtime_ns, f.stat().st_size) for f in REAL_SAVE_DIR.glob("*")} if REAL_SAVE_DIR.is_dir() else {}


def saves_snapshot(save_dir: Path) -> dict:
    return {f.name: (f.stat().st_mtime_ns, f.stat().st_size) for f in save_dir.glob("*")} if save_dir.is_dir() else {}


def campaign_save_problem(path: Path) -> str:
    """'' when `path` reads as a whole campaign save (FITini ... FITend with [Version] VersionNumber and [General] PilotCount/CampaignFile)."""
    try:
        lines = [ln.strip() for ln in path.read_bytes().decode("latin-1").splitlines() if ln.strip()]
    except OSError as e:
        return f"unreadable ({e})"
    if not lines or lines[0] != "FITini" or lines[-1] != "FITend":
        return "not a whole FIT file (FITini ... FITend)"
    for want in ("[Version]", "[General]"):
        if want not in lines:
            return f"no {want} block"
    for rx in (r"l VersionNumber = \d+", r"l PilotCount = \d+", r'st CampaignFile = "[^"]+"'):
        if not any(re.fullmatch(rx, ln) for ln in lines):
            return f"no /{rx}/ line"
    return ""


def save_problems(save_dir: Path, names: list, before: dict) -> list:
    """The `#! save` checks: each named save exists, was written during this run (not left from `before`) and parses."""
    now = saves_snapshot(save_dir)
    problems = []
    for name in names:
        if name not in now:
            problems.append(f"save {name} was not written (no {save_dir / name})")
        elif before.get(name) == now[name]:
            problems.append(f"save {name} is unchanged since before the run: this run did not write it")
        else:
            why = campaign_save_problem(save_dir / name)
            if why:
                problems.append(f"save {name} does not parse as a campaign save: {why}")
    return problems


def require_save_redirect(env: dict, out: Path) -> Path:
    """MC2_SAVE_DIR must point inside this run's evidence dir (never the player's savegame folder), or the run is refused."""
    d = env.get("MC2_SAVE_DIR", "")
    if not d:
        raise SystemExit("[PLAYER_PATH] REFUSED: MC2_SAVE_DIR is not set (the run would write the player's saves)")
    dp, op = Path(d).resolve(), out.resolve()
    if dp == REAL_SAVE_DIR.resolve() or op not in dp.parents:
        raise SystemExit(f"[PLAYER_PATH] REFUSED: MC2_SAVE_DIR={d} is not a per-run directory under {out}")
    return dp


def diff_fraction(a: Path, b: Path) -> float:
    """Fraction of sampled bytes that differ between two same-size TGA captures (header skipped); -1.0 when a file is missing or the sizes differ."""
    try:
        da, db = a.read_bytes()[18:], b.read_bytes()[18:]
    except OSError:
        return -1.0
    if len(da) != len(db) or not da:
        return -1.0
    step = 97
    n = len(da[::step])
    return sum(1 for x, y in zip(da[::step], db[::step]) if abs(x - y) > 8) / n


def parse_scenario(path: Path) -> dict:
    sc = {"name": path.stem, "timeout": 600.0, "expect": [], "forbid": list(DEFAULT_FORBID), "differ": [], "steps": [], "setup": [],
          "watch": False, "nonblank": [], "needs": [], "saves": [], "env": {}}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("#!"):
            key, _, val = line[2:].strip().partition(" ")
            if key == "timeout":
                sc["timeout"] = float(val)
            elif key == "expect":
                sc["expect"].append(val.strip())
            elif key == "forbid":
                sc["forbid"].append(val.strip())
            elif key == "watch":
                sc["watch"] = True
            elif key == "needs":
                sc["needs"].append(val.strip())
            elif key == "env":
                name, sep, value = val.strip().partition("=")
                if not sep or not name:
                    raise ValueError(f"{path.name}: '#! env' wants K=V, got {val!r}")
                sc["env"][name] = value
            elif key == "nonblank":
                sc["nonblank"].append(val.strip())
            elif key == "save":
                sc["saves"].append(val.strip())
            elif key == "differ":
                a, b, frac = val.split()
                sc["differ"].append((a, b, float(frac)))
            continue
        if line.startswith("#"):
            continue
        if line.startswith("setup "):
            sc["setup"].append(line[6:].split())
        else:
            sc["steps"].append(line)
    return sc


def build_env(extra: dict, script: Path) -> dict:
    env = dict(os.environ)
    for k in STRIP_ENV:
        env.pop(k, None)
    env["MC2_LOG"] = "1"                      # stdout is live; otherwise it goes to NUL and no marker survives
    env["MC2_NO_CURSOR_GRAB"] = "1"
    tags = env.get("MC2_DIAG_TAGS") or "GPU_CULL,LIGHTBAKE_PROOF,ANIM_GATE,TerrainLOD_prod,CONFIG,BUILD,DEVICE,SHADER_COMPILE"
    if tags != "*":
        tags = ",".join(dict.fromkeys(tags.split(",") + ["FIRST60", "CAMPAIGN_PICKER", "MISSION",
                                                        "MAIN_STALL", "SLOW_LOAD", "EXIT_REASON", "HITCH", "PRESENT_THREAD"]))
    env["MC2_DIAG_TAGS"] = tags
    env["MC2_INPUT_SCRIPT"] = str(script)
    env.update(extra)
    # The scripts wait in frames, tuned at menu 90 / mission 165 FPS; missions are uncapped by default now.
    if "FrameRateLimit=" not in env.get("MC2_OPTIONS_OVERRIDE", ""):
        env["MC2_OPTIONS_OVERRIDE"] = ",".join(filter(None, (env.get("MC2_OPTIONS_OVERRIDE", ""), "FrameRateLimit=4")))
    return env


def fingerprint_problems(text: str, exe: Path) -> list:
    """Refuse a run whose exe does not carry the build fingerprint of the worktree HEAD (as smoke does): a seed exe proves nothing."""
    if os.environ.get("MC2_SMOKE_REQUIRE_FINGERPRINT", "1") == "0":
        return []
    try:
        lines, bad = fingerprint.check_fingerprint(fingerprint.parse_fingerprint(text), None, repo_root=ROOT,
                                                   reference=fingerprint.resolve_reference(ROOT), exe_path=exe)
    except Exception as exc:  # an unverifiable exe is a failed verification
        return [f"[DEPLOY_FINGERPRINT] check failed: {exc}"]
    return [l for l in lines if "MISMATCH" in l or "absent" in l or "unavailable" in l] or (["[DEPLOY_FINGERPRINT] not OK"] if bad else [])


def run_scenario(exe: Path, sc: dict, out: Path, extra_env: dict, show_window: bool = True, warn_hitches: bool = False) -> dict:
    from smoke_lib import playpath_checks as ppc
    out = out.resolve()
    extra_env = {**{k: v.replace("{out}", str(out)) for k, v in sc.get("env", {}).items()}, **extra_env}
    out.mkdir(parents=True, exist_ok=True)
    missing = [n for n in sc["needs"] if not (exe.parent / n).exists()]
    if missing:
        res = {"scenario": sc["name"], "result": "FAIL", "problems": [f"install not prepared, missing: {', '.join(missing)}"], "wall_s": 0.0, "exit_code": None,
               "lease": None, "videos_opened": [], "captures": [], "log": "", "env": {}, "failure_class": "HARNESS"}
        (out / "result.json").write_text(json.dumps(res, indent=1), encoding="utf-8")
        return res
    for stale in [*out.glob("*.tga"), *out.glob("*.png")]:
        stale.unlink()   # this run's own capture outputs: an earlier run's image must never satisfy nonblank/differ
    script = out / "input.script"
    script.write_text("mark harness-attached\n", encoding="utf-8")
    Path(str(script) + ".resume").unlink(missing_ok=True)   # a relaunched child resumes from this checkpoint; a fresh run starts at 0
    if "MC2_SAVE_DIR" in extra_env:
        raise SystemExit("[PLAYER_PATH] REFUSED: --env MC2_SAVE_DIR is owned by the harness")
    SAVE_DIR = out / "savegame"
    SAVE_DIR.mkdir(parents=True, exist_ok=True)
    real_before = real_saves_snapshot()
    saves_before = None
    for s in sc["setup"]:
        if s[0] == "save" and len(s) == 3:
            src = ROOT / "tests" / "player_path" / "fixtures" / s[1]
            for f in src.parent.glob(src.name + ".*") if not src.exists() else [src]:
                shutil.copy2(f, SAVE_DIR / (s[2] + f.suffix if src.suffix == "" else s[2] + ".fit"))
    saves_before = saves_snapshot(SAVE_DIR)   # after the setup copies: a fixture save is not one this run wrote
    lease = via_menu.lease_check()
    env = dict(build_env(extra_env, script), MC2_SAVE_DIR=str(SAVE_DIR))
    trace = exe.resolve().parent / "debug_state" / "diagnostic_trace.jsonl"
    trace0 = ppc.trace_size(trace)
    crashes = crash_delta.Watch(exe.resolve().parent)
    require_save_redirect(env, out)
    t0 = time.perf_counter()
    proc = nofocus.spawn(via_menu.game_argv(exe.resolve()), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1,
                         errors="replace", cwd=str(exe.resolve().parent), env=env, show_window=show_window)
    windows = os.name == "nt"
    lines: list[tuple[float, str]] = []
    lock = threading.Lock()

    children: list = []   # relaunched mc2.exe processes (a mod change relaunches the game; the child keeps the pipe and the script)

    def pump():
        for raw in proc.stdout:
            text_line = raw.rstrip("\r\n")
            m = re.search(r"\[CAMPAIGN_PICKER\] relaunch child pid=(\d+)", text_line)
            with lock:
                if windows and m and all(c.pid != int(m.group(1)) for c in children):
                    children.append(ppc.Proc(int(m.group(1))))
                lines.append((time.perf_counter() - t0, text_line))

    def game_alive() -> bool:
        if proc.poll() is None:
            return True
        if not windows:
            return False
        if not children:
            th.join(timeout=1.0)   # the relaunch line may still be in the pipe
        if not children or not children[-1].alive():
            # a relaunch whose pid line never arrived: follow the newest game's own mc2.exe child, so it is driven and ended, never orphaned
            for pid in ppc.child_pids(children[-1].pid if children else proc.pid):
                with lock:
                    if all(c.pid != pid for c in children):
                        children.append(ppc.Proc(pid))
        return bool(children) and children[-1].alive()

    def cur_pid() -> int:
        return children[-1].pid if children else proc.pid

    th = threading.Thread(target=pump, daemon=True)
    th.start()
    fail = ""
    cursor = 0
    done = False
    steps = [s.replace("{out}", str(out).replace("\\", "/")) for s in sc["steps"]]
    deadline = t0 + sc["timeout"]

    def find(rx, start, until, progress_grace=0):
        pat = re.compile(rx)
        while True:
            with lock:
                snap = lines[start:]
            for i, (_, text) in enumerate(snap, start + 1):
                if pat.search(text):
                    return i
            start += len(snap)
            if progress_grace and snap:
                until = min(deadline, max(until, t0 + snap[-1][0] + progress_grace))
            if not game_alive():
                th.join(timeout=1)   # drain the terminated engine's final lines
                with lock:
                    snap = lines[start:]
                for i, (_, text) in enumerate(snap):
                    if pat.search(text):
                        return start + i + 1
                return -1
            if time.perf_counter() >= until:
                return -2
            time.sleep(0.2)

    # The engine must read and execute the probe. A slow boot gets more time while
    # logs arrive, with the scenario's wall clock as the hard cap.
    attached = find(ATTACHED, 0, min(deadline, t0 + 120), progress_grace=120)
    if attached < 0:
        fail = ("input attachment timed out" if attached == -2
                else f"game exited (rc={proc.returncode}) before input attachment")
    else:
        cursor = attached
    for step in steps if attached >= 0 else ():
        if not game_alive():
            fail = f"game exited early rc={proc.returncode} before step '{step}'"
            break
        if step.startswith("focuscycle "):
            parts = step.split()
            fc = ppc.focus_cycle(cur_pid(), int(parts[1]), float(parts[2]) if len(parts) > 2 else 2.0)
            if fc:
                fail = "; ".join(fc)
                break
            continue
        if step.startswith("await "):
            rest = step[6:]
            m = re.match(r"(.*?)(?:\s+(\d+(?:\.\d+)?))?$", rest)
            rx, secs = m.group(1), load_wait(float(m.group(2) or 120))
            r = find(rx, cursor, min(deadline, time.perf_counter() + secs))
            if r < 0:
                fail = (f"game exited (rc={proc.returncode}) while awaiting /{rx}/" if r == -1 else f"timeout awaiting /{rx}/ after {secs:.0f}s")
                break
            cursor = r
            continue
        with open(script, "a", encoding="utf-8", newline="\n") as f:
            f.write(step + "\n")
        if step.startswith("mark done"):
            r = find(r"cmd=mark done", cursor, min(deadline, time.perf_counter() + 600))
            if r < 0:
                fail = f"game exited (rc={proc.returncode}) before the script finished" if r == -1 else "timeout before the script finished"
            else:
                done = True
            break
    quit_problem = ""
    if done and sc["watch"]:   # the player closes the window: the game must leave on its own, cleanly
        # the engine drops a quit while it thinks it is unfocused: the player is at the window, so regain focus first
        with open(script, "a", encoding="utf-8", newline="\n") as f:
            f.write("focus gained\nwait 30\nmark closing\n")
        find(r"cmd=mark closing", cursor, time.perf_counter() + 30)
        ppc.close_window(cur_pid())
        end = time.perf_counter() + load_wait(45)
        while game_alive() and time.perf_counter() < end:
            time.sleep(0.5)
        if game_alive():
            quit_problem = f"the game did not exit within {load_wait(45):.0f} s of WM_CLOSE (hung)"
    rc = children[-1].code() if children else proc.poll()
    rc = rc if rc is not None else proc.poll()
    if not fail and not done:
        fail = "script ended without `mark done`"
    for ch in children:
        ch.terminate()   # processes this harness learned of from its own game's relaunch line
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=10)
    th.join(timeout=5)
    with lock:
        all_lines = list(lines)
    (out / "game.log").write_text("\n".join(f"{t:9.3f} {x}" for t, x in all_lines), encoding="utf-8", errors="replace")
    # On Windows, the next boot logs the orphan record from our terminated
    # attempt. Keep it in game.log without evaluating it as a new crash.
    text = "\n".join(x for _, x in all_lines if not x.startswith(ORPHAN_RECORD))
    problems = [fail] if fail else []
    if quit_problem:
        problems.append(quit_problem)
    pids = {proc.pid} | {c.pid for c in children}
    new_crashes = [path for path, _ in crashes.new_real()]
    if sc["watch"]:
        problems += ppc.exit_problems(ppc.trace_events(trace, trace0), pids, ppc.hitch_ms(text), new_crashes,
                                     gate_load=warn_hitches, check_exit=attached != -2)
    else:
        problems += [f"crash bundle {d}" for d in new_crashes]
    fault = crash_delta.log_crash(text)
    if fault:
        problems.append(f"engine fault: {fault[0]}")
    elif "VK_ERROR_DEVICE_LOST" in text:
        fault = True
        problems.append("engine fault: VK_ERROR_DEVICE_LOST")
    for name in sc["nonblank"]:
        bp = ppc.blank_problem(out / f"{name}.tga")
        if bp:
            problems.append(f"screen {name}: {bp}")
    problems += fingerprint_problems(text, exe)
    if rc is not None and rc != 0:   # rc is only set when the game left by itself; harness termination below leaves it None
        problems.append(f"exit code {rc} (0x{rc & 0xFFFFFFFF:08X})")
    for m in re.finditer(r"\[SAVELOAD\] op=\S+ file=(\S+)", text):
        fp = Path(m.group(1).replace("//", "/"))
        if SAVE_DIR.resolve() not in fp.resolve().parents:
            problems.append(f"save redirect not active: [SAVELOAD] wrote {fp} outside {SAVE_DIR}")
    if real_saves_snapshot() != real_before:
        problems.append(f"the player's savegame folder {REAL_SAVE_DIR} changed during the run (save redirect broken)")
    problems += save_problems(SAVE_DIR, sc["saves"], saves_before)
    for rx in sc["expect"]:
        if not re.search(rx, text, re.M):
            problems.append(f"missing expected /{rx}/")
    for rx in sc["forbid"]:
        mm = re.search(rx, text, re.M)
        if mm:
            problems.append(f"forbidden /{rx}/ matched: {mm.group(0)[:100]}")
    for a, b, frac in sc["differ"]:
        got = diff_fraction(out / f"{a}.tga", out / f"{b}.tga")
        if got < frac:
            problems.append(f"captures {a} vs {b} differ {got:.3f} < {frac} (camera did not move / capture missing)")
    shots = sorted(str(p) for p in out.glob("*.tga")) + sorted(str(p) for p in out.glob("*.png"))
    for ch in children:
        ch.close()
    failure_class = None
    if problems:
        failure_class = ("HARNESS" if attached == -2 and rc is None and not new_crashes and not fault
                         else "PRODUCT")
    res = {"scenario": sc["name"], "attached_s": all_lines[attached - 1][0] if attached > 0 else None, "relaunches": len(children), "result": "FAIL" if problems else "PASS", "problems": problems, "wall_s": round(time.perf_counter() - t0, 1),
           "exit_code": rc, "failure_class": failure_class, "lease": lease, "videos_opened": [m.group(1) for m in re.finditer(r"\[VIDEO\] init: opened (\S+)", text)],
           "captures": shots, "log": str(out / "game.log"), "env": {k: v for k, v in extra_env.items()}}
    (out / "result.json").write_text(json.dumps(res, indent=1), encoding="utf-8")
    return res


# --fresh-options deletes options.cfg: never on the owner's play install, the golden copy or an owner-test install.
OWNER_OPTION_INSTALLS = ("mc2-win64-v0.4", "mc2-win64-v0.4c")


def owner_options_install(inst) -> bool:
    p = Path(inst).resolve()
    return p.name.lower() in OWNER_OPTION_INSTALLS or any(part.lower().startswith("owner-test") for part in p.parts)


def times_frames(sc: dict, warn_hitches: bool) -> bool:
    """Is a time part of the verdict? Only a `watch` scenario fails on a frame over 250 ms, and not in the merge gate (10 s there). Such a run has the
    card alone; every other one is clicks and log lines and shares it (owner 12-23)."""
    return bool(sc["watch"]) and not warn_hitches


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--install", required=True, help="install dir holding mc2.exe (a lane install; never the owner's)")
    ap.add_argument("--scenario", default="all", help="scenario name (tests/player_path/<name>.pp), comma list, or all")
    ap.add_argument("--out", default="", help="evidence root (default E:/mc2-live/proofs/player-path/<stamp>)")  # drive-path: ok PC path in user-facing help
    ap.add_argument("--env", action="append", default=[], metavar="K=V", help="extra engine env (e.g. MC2_SIM_OVERLAP=0)")
    ap.add_argument("--fresh-options", action="store_true", help="delete <install>/options.cfg before each scenario (the gate install only): rules/mods a scenario ACCEPTs are saved there and must not steer the next one")
    ap.add_argument("--warn-hitches", action="store_true", help="merge gate only: report slow frames as WARN; nightly keeps FAIL")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--scenario-dir", default="", help="directory of .pp scenarios (default tests/player_path; mod-only scripts live in tests/player_path_mods so the stock sweeps never run them)")
    a = ap.parse_args(argv)
    scen_dir = Path(a.scenario_dir) if a.scenario_dir else SCEN_DIR
    names = sorted(p.stem for p in scen_dir.glob("*.pp"))
    if a.list:
        print("\n".join(names))
        return 0
    want = names if a.scenario == "all" else [s.strip() for s in a.scenario.split(",") if s.strip()]
    bad = [n for n in want if n not in names]
    if bad:
        print(f"unknown scenario(s) {bad}; have {names}", file=sys.stderr)
        return 2
    inst = Path(a.install)
    if "owner-test" in str(inst).replace("\\", "/"):
        print("refusing to launch the owner's install", file=sys.stderr)
        return 2
    if a.fresh_options and owner_options_install(inst):
        print(f"refusing --fresh-options on {inst}: it would delete the owner's options.cfg", file=sys.stderr)
        return 2
    exe = inst / ("mc2.exe" if os.name == "nt" else "mc2")
    if not exe.exists():
        print(f"no {exe.name} in {inst}", file=sys.stderr)
        return 2
    extra = dict(e.split("=", 1) for e in a.env)
    root = Path(a.out) if a.out else DEFAULT_PROOFS / time.strftime("%Y%m%d-%H%M%S")
    if any(times_frames(parse_scenario(scen_dir / f"{n}.pp"), a.warn_hitches) for n in want):
        os.environ["MC2_HOST_LEASE_EXCLUSIVE"] = "1"   # one lease serves the whole run
    results = []
    retry_used = False
    for n in want:
        scenario = parse_scenario(scen_dir / f"{n}.pp")
        if os.name != "nt" and (scenario["watch"] or any(s.startswith("focuscycle ") for s in scenario["steps"])):
            print(f"{n}: window-message steps require Windows", file=sys.stderr)
            return 2
        attempts = []
        for attempt in range(2):
            if a.fresh_options:
                (inst / "options.cfg").unlink(missing_ok=True)
            out = root / n if not attempt else root / n / "retry"
            r = run_scenario(exe, scenario, out, extra, warn_hitches=a.warn_hitches)
            attempts.append(r)
            kind = r.get("failure_class")
            label = f"FAIL {kind}" if kind else r["result"]
            print(f"[PLAYER_PATH] {n}: {label} wall={r['wall_s']}s videos={len(r['videos_opened'])} {'; '.join(r['problems'])}", flush=True)
            if kind != "HARNESS" or retry_used:
                break
            retry_used = True
            print(f"[PLAYER_PATH] {n}: retrying HARNESS failure once", flush=True)
        results.append(dict(r, attempts=attempts))
    (root / "summary.json").write_text(json.dumps(results, indent=1), encoding="utf-8")
    failures = {r.get("failure_class") or "HARNESS" for r in results if r["result"] == "FAIL"}
    verdict = ("FAIL PRODUCT" if "PRODUCT" in failures else "FAIL HARNESS") if failures else "PASS"
    print(f"[PLAYER_PATH] {verdict} evidence={root}", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

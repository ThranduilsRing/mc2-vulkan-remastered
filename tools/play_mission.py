#!/usr/bin/env python3
"""Run the player brain through the off-screen/headless mission harness."""
import argparse
from math import hypot
import os
from pathlib import Path
import re
from shutil import copy2
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
from smoke_lib.paths import INSTALL_ROOT
from sim_determinism import headless_exit_ok
from smoke_lib.host_os import file_lock

DEFAULT_INSTALL = (INSTALL_ROOT + '/claude-player-brain-l1')
ISSUE_10_MINUTES = 20
# The stock FITs have no mission time limit. Allow twenty minutes unless the
# mission ends sooner. These authored objectives release the late waves.
ISSUE_10_OBJECTIVES = {"mc2_03": (2, 3), "mc2_17": (5,), "mc2_18": (6,)}
# These maps are centered on the origin. Terrain::worldToCell uses 128/3
# world units per cell, with rows increasing southward.
CELLS_PER_WORLD_UNIT = 3 / 128


# WarriorStatus values carried in the [MOVER v2] order field: 3 ejected, 4 dead.
WARRIOR_GONE_STATUSES = (3, 4)
# A unit that dies must first have closed on its waypoint by two terrain cells, or its death hides a stall.
MOVED_MIN_UNITS = 2 / CELLS_PER_WORLD_UNIT


# mc2_17 Steiner guard Highlanders (brain mc2_17_EC1_Stein_Guard_1/2). Their waypoint is the retreat patrol point, which the
# brain issues only on LiaoSonAttack; until then they sit in their start state or run coreGuard at (-5653,-1301), and a guard
# order confines the unit to 45 m of its post (warrior_move.cpp). Dying while holding that post is not a stalled move.
HOLDING_GUARD_PARTS = {"mc2_17": (38, 39)}


def patrol_cell(x, y):
    return int(x * CELLS_PER_WORLD_UNIT // 1), int(-y * CELLS_PER_WORLD_UNIT // 1)

# Stock mission FIT part, spawn position, and ABL waypoint (world units).
# Runtime part IDs are reassigned at load. Mt. Cho gives us a patrol control
# because the report identifies no units there.
ISSUE_10_WAYPOINTS = {
    "mc2_03": [(11, "Mobile HQ", -917, -6251, -1728, -3008),
               (14, "Cargo Truck", -619, -6251, -1728, -3008),
               (15, "Ordnance Truck", -704, -6251, -1728, -3008),
               (16, "Fuel Truck", -789, -6251, -1728, -3008),
               (33, "Starslayer", -6208, -2069, -5312, -1216)],
    "mc2_16": [(part, name, 7445, y, 5184, -2539) for part, name, y in (
        (28, "Shadow Cat", -3648), (29, "JaegerMech", -3733), (38, "Hetzer", -3861))],
    "mc2_17": [(8, "Highlander (center)", -5483, -832, -5056, -1770),
               (38, "Highlander (guard)", -5739, -1173, -6636, -661),
               (39, "Highlander (guard)", -5013, -789, -6636, -661),
               *[(part, "Liao wave", x, -7445, x, y) for part, x, y in (
                   (29, 448, -6976), (30, 491, -6976), (31, 405, -6976), (32, 661, -6890),
                   (33, 533, -6976), (34, 704, -6890), (35, 747, -6890), (36, 619, -6890),
                   (37, 363, -6976))]],
    "mc2_18": [(part, name, x, 7531, x - 213, 5142) for part, name, x in (
        (16, "Hunchback", 4587), (17, "Hunchback", 4544), (18, "Sha Yu", 4629),
        (19, "Sha Yu", 4459), (20, "Sha Yu", 4501), (43, "Sha Yu", 4672))],
    "mc2_19": [(47, "Starslayer (hangar patrol)", 1643, -5568, -1045, -5568)],
    "mc2_20": [(28, "Starslayer (MOG escort)", -6165, 3008, -5823, 789),
               (29, "Starslayer (MOG escort)", -5995, 3179, -5653, 960)],
}


def check_waypoints(text, mission, ai, seconds):
    """Match the spawn to its runtime ID and apply TacticalOrder::status's same-cell test."""
    samples = {}
    time = float("inf")
    for match in re.finditer(
        r"\[MOVER v2 begin\] t=([\d.]+)|\[MOVER v2\] id=(\d+) name=\S+ team=-?\d+ "
        r"pos=([-\d.]+),([-\d.]+),[^\n]*?(?:\border=(\d+)/[^\n]*?\bpstep=(-?\d+)/(\d+)|$)",
        text, re.MULTILINE,
    ):
        if match[1]:
            time = float(match[1])
        elif time <= seconds:
            samples.setdefault(int(match[2]), []).append(
                (time, float(match[3]), float(match[4]), int(match[5] or 0), int(match[7] or 0), int(match[6] or 0))
            )
    passed = True
    for part, name, spawn_x, spawn_y, x, y in ISSUE_10_WAYPOINTS[mission]:
        matches = []
        for mover_id, positions in samples.items():
            _, first_x, first_y = positions[0][:3]
            if hypot(first_x - spawn_x, first_y - spawn_y) <= 2:
                matches.append(mover_id)
        mover_id = matches[0] if len(matches) == 1 else None
        positions = samples.get(mover_id, ())
        goal = patrol_cell(x, y)
        arrival = next((t for t, px, py, *_ in positions if patrol_cell(px, py) == goal), None)
        closest = min((hypot(px - x, py - y) for _, px, py, *_ in positions), default=float("inf"))
        travel = max((hypot(px - spawn_x, py - spawn_y) for _, px, py, *_ in positions), default=0)
        orders = ",".join(map(str, sorted({p[3] for p in positions})))
        steps = max((p[4] for p in positions), default=0)
        first_order = next((t for t, _, _, order, *_ in positions if order), None)
        print(f"[SCRIPTED_MOVE] {mission} ai={ai} part={part} mover={mover_id} unit={name!r} waypoint={x},{y} "
              f"arrival={arrival} closest={closest:.1f} travel={travel:.1f} orders={orders} steps={steps} "
              f"first_order={first_order} last={positions[-1][0] if positions else None} "
              f"verdict={'PASS' if arrival is not None else 'NO_ARRIVAL'}", flush=True)
        # A unit the player's lance ejects or destroys en route cannot arrive: that is combat, not a stalled
        # move. Before its death it must have walked its path (path step advanced) and closed on the waypoint by
        # two cells, measured only up to the death sample: drifting away, bouncing in place or being teleported
        # with a frozen path all stay failures.
        gone = next((t for t, _, _, status, *_ in positions if status in WARRIOR_GONE_STATUSES), None)
        alive = [p for p in positions if gone is not None and p[0] <= gone]
        closest_alive = min((hypot(p[1] - x, p[2] - y) for p in alive), default=float("inf"))
        stepped = max((p[5] for p in alive), default=0) > 0
        moved = stepped and hypot(spawn_x - x, spawn_y - y) - closest_alive >= MOVED_MIN_UNITS
        holding = gone is not None and part in HOLDING_GUARD_PARTS.get(mission, ())
        ok = arrival is not None or (gone is not None and moved) or holding
        print(f"[SCRIPTED_MOVE_RESULT] {mission} ai={ai} part={part} gone_at={gone} moved={moved} holding={holding} ok={ok}", flush=True)
        passed &= ok
    return passed


def parse_report(text):
    rows = {}
    verdict = None
    for line in text.splitlines():
        if "[MISSION_OBJECTIVES v1]" in line:
            fields = dict(re.findall(r"(\w+)=([^\s]+)", line))
            rows[int(fields["id"])] = fields
        if "[MISSION_VERDICT v1]" in line:
            verdict = line[line.index("[MISSION_VERDICT v1]"):]
    return verdict, rows


def run_mission(mission, install, seconds, batch=False, invulnerable=False, sim_speed=1, goto=None, mod=None, ai=None, scripted_moves=False, any_mission=False, seed=42):
    """One lock covers snapshot, rewrite, run and restore of options.cfg: overlapping batches on one install would otherwise snapshot each other's temporary AI rule as the original and leave it installed."""
    if ai is None:
        return _run_mission(mission, install, seconds, batch, invulnerable, sim_speed, goto, mod, ai, scripted_moves, any_mission, seed)
    with open(Path(install) / ".play_mission_options.lock", "a+b") as fh, file_lock(fh):
        return _run_mission(mission, install, seconds, batch, invulnerable, sim_speed, goto, mod, ai, scripted_moves, any_mission, seed)


def _run_mission(mission, install, seconds, batch, invulnerable, sim_speed, goto, mod, ai, scripted_moves=False, any_mission=False, seed=42):
    env = dict(os.environ, MC2_PLAY_MISSION="1",
               MC2_PLAY_MISSION_SKIP_CINEMATICS="1", MC2_PLAY_MISSION_SECONDS=str(seconds),
               MC2_RNG_SEED=str(seed), MC2_SMOKE_SEED=str(seed), MC2_DETERMINISTIC_RNG="1",
               MC2_SMOKE_FIXED_TIMESTEP="1")
    env.pop("MC2_PLAY_MISSION_INVULNERABLE", None)
    if invulnerable:
        env["MC2_PLAY_MISSION_INVULNERABLE"] = "1"
        env["MC2_BRIDGE_MOVER_STATE"] = "1"
    if goto:
        env["MC2_PLAY_MISSION_GOTO"] = goto
    elif scripted_moves:
        env.pop("MC2_PLAY_MISSION_GOTO", None)
    if mod:  # "NAME:deps:boot" -> explicit mod mission without touching smoke_missions.txt
        name, deps, boot = (mod.split(":") + ["", ""])[:3]
        env.update(MC2_ACTIVE_MOD=name, MC2_MOD_DEPS=deps, MC2_BOOT_TO_BAY=boot, MC2_MENU_CANARY_SKIP_INTRO="1")
    # The harness owns install leasing, process priority, timeouts and cleanup.
    exe = "mc2.exe"
    if scripted_moves:
        exe = "mc2_scripted_moves.exe" if os.name == "nt" else "mc2_scripted_moves"
    cmd = [sys.executable, str(ROOT / "scripts/run_smoke.py"), "--exe",
           str(Path(install) / exe), "--mission", mission,
           "--headless", "--ticks", str((seconds + 2) * 30), "--sim-speed", str(sim_speed),
           "--duration", str(seconds + 30), "--keep-logs", "--wait-timeout", "1200"]
    if mod or any_mission:
        cmd.append("--allow-any-mission")
    if scripted_moves:
        env.update(MC2_BRAIN_FREEZE_TRACE="1", MC2_BRIDGE_MOVER_STATE="1")
        if objectives := ISSUE_10_OBJECTIVES.get(mission):
            env["MC2_PLAY_MISSION_GOTO"] = "complete:" + ",".join(map(str, objectives))
        cmd.append("--allow-any-mission")
    xdg_config = None
    options = Path(install) / "options.cfg"
    original = options.read_bytes() if ai is not None else None
    if ai is not None:
        env.pop("MC2_BRAIN_POLICY", None)
        cmd.append("--allow-nondefault-rules")
        text = re.sub(r"(?im)^\s*l\s+GameRulesAI\s*=.*$", "", original.decode("latin1"))
        text = text.replace("[MechCommander2]", "[MechCommander2]\r\nl GameRulesAI = " + str(int(ai == "smarter")), 1)
        options.write_bytes(text.encode("latin1"))
        if os.name != "nt":
            # Off Windows the engine reads options.cfg from its XDG config dir, into which the install's file is copied once
            # (skip_existing): a stale copy there would ignore the AI choice written above, so give the run an empty config dir.
            xdg_config = tempfile.mkdtemp(prefix="play_mission_xdg_")
            env["XDG_CONFIG_HOME"] = xdg_config
    sys.path.insert(0, str(ROOT / "scripts"))
    import console_child
    try:
        result = subprocess.run(cmd, cwd=ROOT, env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, errors="replace",
                                **console_child.child_kwargs(redirected=True))
    finally:
        if original is not None:
            options.write_bytes(original)
        if xdg_config:
            shutil.rmtree(xdg_config, ignore_errors=True)
    text = result.stdout
    artifacts = re.findall(r"^\[runner\] artifacts: (.+)$", text, re.MULTILINE)
    if artifacts:
        log = Path(artifacts[-1].strip()) / (mission + ".log")
        if log.exists():
            text += "\n" + log.read_text(encoding="utf-8", errors="replace")
    verdict, rows = parse_report(text)
    clean = result.returncode == 0 or headless_exit_ok(result.returncode, text)
    clean = clean and not re.search(r"\[ABL_(?:FALLBACK|FATAL)\]", text)
    if ai is not None:
        expected = "player-smarter-magic-1.45" if ai == "smarter" else "player-stock"
        policies = re.findall(r"^\[BRAIN_POLICY\].*", text, re.MULTILINE)
        clean = clean and any(re.search(r"policy=legacy reason=" + re.escape(expected) + r"$", line) for line in policies)
        for line in policies:
            print(line, flush=True)
    if scripted_moves:
        objectives = ISSUE_10_OBJECTIVES.get(mission, ())
        states = {ident: rows.get(ident, {}).get("state", "unobserved") for ident in objectives}
        for line in dict.fromkeys(text.splitlines()):
            if line.startswith("Mission test completed objective "):
                print(line, flush=True)
        arrived = check_waypoints(text, mission, ai, seconds)
        passed = (clean and arrived and bool(verdict) and all(state == "PASS" for state in states.values())
                  and "[BRAIN_FREEZE_TRACE] wid=" in text)
        print(f"[SCRIPTED_RUN] {mission} ai={ai} verdict={'PASS' if passed else 'FAIL'} "
              f"budget={seconds} prerequisites={states} {verdict}", flush=True)
        for path in artifacts:
            print("log:", Path(path.strip()) / (mission + ".log"), flush=True)
        if not clean:
            print("\n".join(result.stdout.splitlines()[-8:]), file=sys.stderr)
        return passed
    verdict = verdict or "[MISSION_VERDICT v1] verdict=ERROR reason=no_engine_verdict"
    if not clean:
        verdict = re.sub(r"verdict=\w+", "verdict=ERROR", verdict) + " reason=harness_failed"
    print(f"{verdict} mission={mission}", flush=True)
    if not batch or ai is not None:
        print("id  text_key  state    primary hidden")
        for ident, row in sorted(rows.items()):
            print(f"{ident:<3} {row['text_key']:<9} {row['state']:<8} {row['primary']:<7} {row['hidden']}")
        for path in artifacts:
            print("log:", Path(path.strip()) / (mission + ".log"))
    if not clean or "reason=no_engine_verdict" in verdict:
        print("\n".join(result.stdout.splitlines()[-8:]), file=sys.stderr)
    primary = [r for r in rows.values() if r.get("primary") == "true"]
    return ("verdict=PASS " in verdict and clean
            and (ai is None or bool(primary) and all(r["state"] == "PASS" for r in primary)))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    missions = ap.add_mutually_exclusive_group(required=True)
    missions.add_argument("--mission")
    missions.add_argument("--batch", nargs="+", help="mission names, or issue-10 for the scripted-movement regression under both AI rules")
    ap.add_argument("--install", default=DEFAULT_INSTALL)
    ap.add_argument("--only", metavar="MISSION[,MISSION]", help="with --batch issue-10: run only these scripted-move missions (triage)")
    ap.add_argument("--ai", choices=("smarter", "stock"), help="select and verify warrior AI, restoring options.cfg after each run")
    ap.add_argument("--minutes", type=float)
    # headless already runs uncapped; sim-speed only helps windowed runs
    ap.add_argument("--sim-speed", type=int, choices=(1, 2, 3, 4), default=1, help="fixed 1/30 s sim steps per drawn frame (1 = old behaviour)")
    ap.add_argument("--invulnerable", action="store_true", help="keep the player alive (tests objective completion, not brain skill)")
    ap.add_argument("--goto", metavar="X,Y", help="order the player lance to this world position (dev gate MC2_PLAY_MISSION_GOTO)")
    ap.add_argument("--allow-any-mission", action="store_true", help="play a mission outside smoke_missions.txt (converted MC1 stems, mc1_*)")
    ap.add_argument("--mod", metavar="NAME:DEPS:BOOT", help="run an explicit mod mission, e.g. MC2X-DEE:mc2x-compat:campaign (bypasses the allow-list, which stays unchanged)")
    ap.add_argument("--seed", type=int, default=42, help="deterministic mission RNG seed")
    args = ap.parse_args(argv)
    scripted_moves = args.batch == ["issue-10"]
    minutes = args.minutes if args.minutes is not None else (ISSUE_10_MINUTES if scripted_moves else 5)
    if minutes <= 0 or not minutes < float("inf"):
        ap.error("--minutes must be finite and positive")
    names = [name for item in (args.batch or [args.mission]) for name in item.split(",") if name]
    if not names:
        ap.error("--batch must contain at least one mission")
    seconds = max(1, round(minutes * 60))
    if args.only is not None and not scripted_moves:
        ap.error("--only applies to --batch issue-10 only")
    if scripted_moves:
        only = [m.strip() for m in args.only.split(",") if m.strip()] if args.only is not None else None
        if only is not None:
            unknown = [m for m in only if m not in ISSUE_10_WAYPOINTS]
            if not only or unknown:
                ap.error(f"--only names no issue-10 mission: {unknown or args.only!r} (known: {', '.join(ISSUE_10_WAYPOINTS)})")
        scripted_missions = [m for m in ISSUE_10_WAYPOINTS if only is None or m in only]
        install = Path(args.install).resolve()
        profile = install / "mods/magic-brain-1.45/data/missions/corebrain.abx"
        if os.name != "nt" and not profile.is_file():
            from deploy_payload import magic_brain_payload
            for source, relative, _ in magic_brain_payload(ROOT, install):
                target = install / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                copy2(source, target)
        passed = sum(run_mission(mission, install, seconds,
                                 batch=True, invulnerable=True,
                                 ai=ai, scripted_moves=True, **({"seed": args.seed} if args.seed != 42 else {}))
                     for ai in ("stock", "smarter") for mission in scripted_missions)
        return 0 if passed == 2 * len(scripted_missions) else 1
    passed = sum(run_mission(name, args.install, seconds, bool(args.batch), **({"seed": args.seed} if args.seed != 42 else {}), **({"ai": args.ai} if args.ai else {}), **({"invulnerable": True} if args.invulnerable else {}), **({"sim_speed": args.sim_speed} if args.sim_speed != 1 else {}), **({"goto": args.goto} if args.goto else {}), **({"mod": args.mod} if args.mod else {}), **({"any_mission": True} if args.allow_any_mission else {})) for name in names)
    if args.batch:
        print(f"[MISSION_BATCH v1] passed={passed} failed={len(names) - passed} total={len(names)}", flush=True)
    return 0 if passed == len(names) else 1


if __name__ == "__main__":
    raise SystemExit(main())

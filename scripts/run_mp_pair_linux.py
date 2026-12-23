#!/usr/bin/env python3
"""Lockstep pair runner: Linux headless or rendered lobby peers (slot.sh N --game), or Windows headless peers on the PC."""
from __future__ import annotations

import argparse
from contextlib import ExitStack
import copy
import itertools
import json
import math
import os
from pathlib import Path
import re
import select
import socket
import subprocess
import sys
import time

from run_mp_loopback_proof import (COMPLETE_TICK_CAP, COMPLETE_TIMEOUT, HOOK_GATE, ClientShim, LobbyDriver, arguments, compare_traces,
                                   fixture_orders, hook_receipt_errors, hook_spec, hook_tags, read_trace)
from smoke_lib.runner import FORCED_ENV, SOFT_ENV, POPPED_ENV, unregistered_ambient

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



def peer_command(args, root, slot):
    env = os.environ.copy()
    for key in unregistered_ambient(env):
        env.pop(key, None)
    env.update(FORCED_ENV)
    for key, value in SOFT_ENV.items():
        env.setdefault(key, value)
    for key in (*POPPED_ENV, "MC2_COMMAND_REPLAY_PLAY", "MC2_COMMAND_REPLAY_RECORD"):
        env.pop(key, None)
    # Developer mode: a player-run exe ignores every non-player MC2_* gate (Gates/gate_env_policy).
    env["MC2_DEV"] = "1"
    env.update(MC2_SMOKE_FIXED_TIMESTEP="1", MC2_SIM_IDENTITY_TRACE="1",
               MC2_FORCE_ALL_VISIBLE="0", MC2_DETERMINISTIC_RNG="1", MC2_RNG_SEED=str(getattr(args, "seed", 12345)),
               MC2_DIAGNOSTIC_TRACE_FILE=str(root / "diagnostic.jsonl"),
               MC2_SAVE_DIR=str(root / "saves"),
               MC2_CAMERA_PARK=("2450,-2100,0,60,1200@30" if slot == 0
                                else "2450,-2100,90,50,1200@30"))
    if getattr(args, "win_after_sec", 0):
        env.update(MC2_SOAK_AUTOWIN="1", MC2_SOAK_WIN_AFTER_SEC=str(getattr(args, "win_after_sec", 0)))
    if getattr(args, "complete_mission", False):
        # The mission must end by its own objectives: the soak autowin gates use presence semantics, so "0" would still arm them.
        for key in [k for k in env if k.startswith("MC2_SOAK_AUTOWIN") or k == "MC2_SOAK_WIN_AFTER_SEC"]:
            del env[key]
    if getattr(args, "mission", None):
        # --mission / --sweep: stock data only. Without MC2_ACTIVE_MOD the game reads ActiveMod and ModDeps from options.cfg and a launcher
        # JSON could set either again, so both mod variables go and the launcher file is off. No soak win unless --win-after-sec asks for it.
        for key in [k for k in env if k in ("MC2_ACTIVE_MOD", "MC2_MOD_DEPS")
                    or (not getattr(args, "win_after_sec", 0) and (k.startswith("MC2_SOAK_AUTOWIN") or k == "MC2_SOAK_WIN_AFTER_SEC"))]:
            del env[key]
        env["MC2_LAUNCHER_ENV_JSON"] = "0"
    if args.combat:
        env["MC2_CAMERA_PARK"] = "3000,1900,0,60,1700@30"
    argv = [str(peer_exe(args.install)), "--mission", getattr(args, "mission", None) or "mc2_01", "--profile", "tier1",
            "--duration", str(args.timeout), "--ticks", str(args.ticks),
            "--host" if slot == 0 else "--join", f"127.0.0.1:{args.port + slot}",
            "--mp-user-dir", str(root)]
    if args.lobby:
        # Two rendered peers need short frames to finish the lobby handshake.
        lobby_width, lobby_height = os.environ.get("MC2_PAIR_LOBBY_RES", "640x360").split("x")
        option = argv.index("--host" if slot == 0 else "--join")
        del argv[option:option + 2]
        env.update(MC2_BOOT_TO_SCREEN="mainmenu", MC2_MENU_CANARY_SKIP_INTRO="1",
                   MC2_DIAG_TAGS="COOP_UI", MC2_WIDTH=lobby_width, MC2_HEIGHT=lobby_height,
                   MC2_INPUT_SCRIPT=str(root / "lobby.script"))
        (root / "lobby.script").write_text("wait 180\n", encoding="utf-8")
    else:
        argv.append("--headless")
    hook_tags(env, Path(root))
    return argv, env


def peer_exe(install):
    """The engine binary in an install: mc2.exe on the Windows PC, mc2 on Linux."""
    return install / ("mc2.exe" if sys.platform == "win32" else "mc2")


def require_same_seed(envs):
    seeds = {env.get("MC2_RNG_SEED") for env in envs}
    if len(seeds) != 1 or None in seeds:
        raise RuntimeError(f"peers must share one MC2_RNG_SEED, got {sorted(map(str, seeds))}")


def stale_mc2_processes(proc_root=None):
    """Pids of running processes named mc2 (a leftover peer would hold the ports or the user dir).

    Windows reads the process table through psutil (mc2.exe; this also refuses while the owner's game runs);
    Linux, or an explicit proc_root, scans /proc/<pid>/comm."""
    if proc_root is None and sys.platform == "win32":
        import psutil
        return [proc.pid for proc in psutil.process_iter(["name"])
                if (proc.info.get("name") or "").lower() == "mc2.exe"]
    proc_root = Path("/proc") if proc_root is None else proc_root
    found = []
    for entry in proc_root.glob("[0-9]*"):
        try:
            if (entry / "comm").read_text(encoding="utf-8", errors="replace").strip() == "mc2":
                found.append(int(entry.name))
        except OSError:
            pass
    return found


def preflight_complete(args):
    """Refuse a complete-mission run when ports port and port+1 are taken or an mc2 process is already running."""
    for port in (args.port, args.port + 1):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            try:
                probe.bind(("127.0.0.1", port))
            except OSError as exc:
                raise RuntimeError(f"port {port} is not free: {exc}") from exc
    stale = stale_mc2_processes()
    if stale:
        raise RuntimeError(f"stale mc2 processes running: {stale}")


def orders_kind(args):
    """What the peers are sent: "file" (order files or a plan), "own" (--mission: each side moves its own units) or "fixture" (the mc2_01
    fixture). A verdict from before 240 may also say "none": a --mission run without orders."""
    if getattr(args, "complete_mission", False):
        return "file"
    if getattr(args, "mission", None):
        return "file" if getattr(args, "host_orders", None) else "own"
    return "fixture"


OWN_ORDER_STEP, OWN_MOVE, OWN_MOVED = 300, 120, 100  # units stop up to about 14 short of a target 170 away (12-22 moved.txt)
OWN_MOVE_TICKS = 600  # below this the second player's units have no unit row after their first order


def own_orders(slot, ticks):
    """Orders that name no unit: the game knows which units this side owns and where they are. Out and back, so nobody walks into the enemy.
    The second player starts at step 300: the unit row of that step still shows its units where they began."""
    script = ["30 0 rejectother"]
    for n, tick in enumerate(range(300 if slot else 30, ticks - 4, OWN_ORDER_STEP)):
        step = -OWN_MOVE if n % 2 else OWN_MOVE
        script.append(f"{tick} 0 ownmove {step} {step}")
    return "\n".join(script) + "\n"


def peer_orders(args, slot):
    """Orders for one peer: the --complete-mission order files or --orders-plan, else the movement/combat fixture.
    --mission: the given order file byte for byte, or own_orders (no units are predicted from mission data)."""
    if getattr(args, "mission", None) and not getattr(args, "complete_mission", False):
        path = (getattr(args, "host_orders", None), getattr(args, "client_orders", None))[slot]
        return Path(path).read_bytes() if path else own_orders(slot, args.ticks).encode()
    if getattr(args, "complete_mission", False):
        if getattr(args, "orders_plan", None) and not (getattr(args, "host_orders", None), getattr(args, "client_orders", None))[slot]:
            return resolve_plan(args.orders_plan, getattr(args, "mission_fit", None) or args.install)[slot]
        path = (getattr(args, "host_orders", None), getattr(args, "client_orders", None))[slot] or COMPLETE_FIXTURE[slot]
        return Path(path).read_text(encoding="utf-8")
    return "\n".join(fixture_orders(slot, args.ticks, 0, args.combat)) + "\n"


# Part-id arithmetic mirrors GameObjectManager::calcPartId (code/objmgr_misc.cpp) with the constants in code/unitdesg.h and mclib/terrain.h.
MIN_MOVER_PART_ID, MAX_MOVERGROUPS, MOVERGROUP_COUNT = 512, 16, 12
MIN_TERRAIN_PART_ID, TERRAIN_STRIDE_STOCK = 4096, 720


def mover_part_id(commander, group, mate):
    """Part id of the mate-th unit of a commander's group (Mission::initCommanders)."""
    return MIN_MOVER_PART_ID + commander * MAX_MOVERGROUPS * MOVERGROUP_COUNT + group * MOVERGROUP_COUNT + mate


def terrain_part_id(row, col, stride=TERRAIN_STRIDE_STOCK):
    """Part id of the terrain object in a cell (ABL GetTerrainObjectPartID; stride = max(map width, 720))."""
    return MIN_TERRAIN_PART_ID + row * stride + col


def moverowner(index, count):
    """Mirror of mc2::net::moverOwner for the initial roster (code/net/lockstep.h)."""
    return 1 if count > 1 and index >= count // 2 else 0


def parse_fit(fit_text):
    """FITini text -> {section: {key: value}} (values stay strings; array and duplicate keys keep the last)."""
    sections, current = {}, None
    for line in fit_text.splitlines():
        line = line.strip()
        if line.startswith("[") and line.endswith("]"):
            current = sections.setdefault(line[1:-1], {})
        elif current is not None and "=" in line:
            head, value = line.split("=", 1)
            current[head.split()[-1]] = value.strip()
    return sections


def mission_model(fit_text):
    """Mission facts the order plans need: part positions/teams, group mates, objective conditions."""
    sec = parse_fit(fit_text)
    parts = {}
    for name, body in sec.items():
        if name.startswith("Part") and name[4:].isdigit() and "PositionX" in body:
            parts[int(name[4:])] = dict(team=int(body.get("TeamID", "0")), commander=int(body.get("CommanderID", "0")),
                                        x=float(body["PositionX"]), y=float(body["PositionY"]))
    mates = {}
    for name, body in sec.items():
        if name.startswith("Commander") and "Group:" in name and "Mates" in body:
            commander, group = name[len("Commander"):].split("Group:")
            mates[(int(commander), int(group))] = [int(v) for v in body["Mates"].split(",") if v.strip()]
    objectives = []
    for index in range(int(sec["Team0Objectives"]["NumObjectives"])):
        conditions = []
        for c in range(int(sec[f"Team0Objective{index}"]["NumConditions"])):
            body = sec[f"Team0Objective{index}Condition{c}"]
            conditions.append(dict(species=body["ConditionSpeciesString"].strip('"'),
                                   x=float(body.get("PositionX", body.get("TargetCenterX", "nan"))),
                                   y=float(body.get("PositionY", body.get("TargetCenterY", "nan"))),
                                   radius=float(body.get("TargetRadius", "0")),
                                   row=int(body["CellX"]) if "CellX" in body else None,  # the editor stores terrain row as CellX
                                   col=int(body["CellY"]) if "CellY" in body else None))
        objectives.append(conditions)
    return dict(parts=parts, mates=mates, objectives=objectives)


def part_id_at(model, x, y):
    """Part id of the non-player unit authored at (x, y); the part list is the only source of unit identity."""
    found = [n for n, p in model["parts"].items() if p["team"] != 0 and abs(p["x"] - x) < 1 and abs(p["y"] - y) < 1]
    if len(found) != 1:
        raise ValueError(f"{len(found)} enemy parts at ({x}, {y}), need exactly 1")
    for (commander, group), mates in model["mates"].items():
        if found[0] in mates:
            return mover_part_id(commander, group, mates.index(found[0]))
    raise ValueError(f"part {found[0]} belongs to no commander group")


def plan_targets(model, step, stride):
    """Targets named by one plan step: area -> (x, y) list, structure -> terrain part ids, enemies -> mover part ids."""
    if "area" in step:
        cond = model["objectives"][step["area"]][step.get("condition", 0)]
        return [(cond["x"], cond["y"])]
    if "structure" in step:
        cond = model["objectives"][step["structure"]][step.get("condition", 0)]
        if cond["species"] != "DestroySpecificStructure" or cond["row"] is None:
            raise ValueError(f"objective {step['structure']} condition has no structure cell")
        return [terrain_part_id(cond["row"], cond["col"], stride)]
    conditions = [c for c in model["objectives"][step["enemies"]] if c["species"] == "DestroySpecificEnemyUnit"]
    if not conditions:
        raise ValueError(f"objective {step['enemies']} has no DestroySpecificEnemyUnit conditions")
    return [part_id_at(model, c["x"], c["y"]) for c in conditions]


def resolve_plan(plan_path, fit_source):
    """Order-file text for (host, client) from a JSON plan (scripts/mp_orders): objectives become orders, nothing is hard-coded.

    fit_source: a mission .fit file, or an install directory holding data/missions/mc2_01.fit.
    A step is {tick, verb: move|attack|hunt, movers: [roster index], area|structure|enemies: objective index}. Enemy steps give mover
    movers[j % n] the j-th target at tick + (j // n) * spacing.
    """
    plan = json.loads(Path(plan_path).read_text(encoding="utf-8"))
    fit = Path(fit_source)
    if fit.is_dir():
        fit = next((c for c in (fit / "data" / "missions" / f"{plan['mission']}.fit", fit / "missions" / f"{plan['mission']}.fit") if c.is_file()), None)
        if fit is None:
            # Stock missions live in mission.fst: the verified stock tree (md5 against the shipped archive) is the only other source.
            sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "mc2data"))
            import stock_missions
            stock = stock_missions.stock_missions_dir_or_none([plan["mission"]])
            fit = stock / f"{plan['mission']}.fit" if stock else None
        if fit is None or not fit.is_file():
            raise FileNotFoundError(f"no verified {plan['mission']}.fit (install or stock tree); pass --mission-fit")
    model = mission_model(fit.read_text(encoding="utf-8", errors="replace"))
    roster, stride = plan["roster"], plan.get("terrain_stride", TERRAIN_STRIDE_STOCK)
    rows = [[], []]
    for step in plan["steps"]:
        targets, movers = plan_targets(model, step, stride), step["movers"]
        for j, target in enumerate(targets if "enemies" in step else targets * len(movers)):
            mover = movers[j % len(movers)] if "enemies" in step else movers[j]
            tick = step["tick"] + (j // len(movers) * step.get("spacing", 0) if "enemies" in step else 0)
            if step["verb"] == "move":
                body = f"move {target[0]:.3f} {target[1]:.3f}"
            else:
                body = f"{step['verb']} {target}"
            rows[moverowner(mover, roster)].append((tick, f"{tick} {mover} {body}"))
    return ["".join(line + "\n" for _, line in sorted(side, key=lambda row: row[0])) for side in rows]


def text(path):
    return path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""


# The engine logs no terminal outcome row yet (code/net/runtime.cpp writes IDENTITY/NETWORK/C/H/B only);
# strict mode reads "T <tick> <outcome...>" and this is the one place that prefix is defined.
TERMINAL_ROW = "T"
COMPLETE_FIXTURE = tuple(Path(__file__).resolve().parents[1] / "tests" / "unit" / "fixtures" / "mp_complete_mc2_01" / name
                         for name in ("host_orders.txt", "client_orders.txt"))


def strict_terminal_errors(peers):
    """Complete-mission check: equal H and C rows 1..T, one identical terminal row at the last H tick."""
    lines = [text(peer / "session.trace").splitlines() for peer in peers]
    hashes = [[l for l in rows if l.startswith("H ")] for rows in lines]
    terminals = [[(i, l.split()) for i, l in enumerate(rows) if l.split()[:1] == [TERMINAL_ROW]] for rows in lines]
    errors = []
    if hashes[0] != hashes[1]:
        errors.append(f"strict: H rows differ or unequal lengths ({len(hashes[0])} vs {len(hashes[1])})")
    if [[l for l in rows if l.startswith("C ")] for rows in lines][0] != [l for l in lines[1] if l.startswith("C ")]:
        errors.append("strict: C rows differ")
    for peer, found, rows, hs in zip(peers, terminals, lines, hashes):
        if len(found) != 1:
            errors.append(f"strict: {peer.name}: {len(found)} terminal rows, need exactly 1")
            continue
        index, fields = found[0]
        last = int(hs[-1].split()[1]) if hs else 0
        if len(fields) < 3 or not fields[1].isdigit() or int(fields[1]) != last:
            errors.append(f"strict: {peer.name}: terminal row {' '.join(fields)!r} not at last H tick {last}")
        if any(l.startswith("H ") for l in rows[index + 1:]):
            errors.append(f"strict: {peer.name}: H rows after the terminal row")
    if all(len(found) == 1 for found in terminals) and terminals[0][0][1][2:] != terminals[1][0][1][2:]:
        errors.append("strict: terminal outcomes differ between peers")
    return errors


def evaluate(peers, ticks, codes, combat=False, expected_codes=None, max_extra=2,
             loss=0, latency=0, cleanup=None, killed=None, strict=False, require_commands=None):
    result = dict(result="FAIL", ticks_reached=[], peer_exit_codes=codes,
                  first_divergent_tick=None, first_divergent_field=None,
                  equal_ticks=0, handshake=[], desync_lines=[], first_failing_line=None)
    hashes = []
    errors = []
    logs = []
    for peer in peers:
        trace = text(peer / "session.trace")
        combined = "\n".join(text(peer / name) for name in
                             ("launcher.log", "launcher.err.log", "stdout.log", "stderr.log", "diagnostic.jsonl", "session.trace"))
        logs.append(combined)
        result["handshake"].append([line for line in trace.splitlines()
                                    if line.startswith(("IDENTITY ", "NETWORK "))])
        result["desync_lines"].extend(line for line in combined.splitlines() if "[MP_DESYNC]" in line)
        try:
            rows, _ = read_trace(peer / "session.trace")
        except (OSError, ValueError) as exc:
            rows = {}
            errors.append(str(exc))
        hashes.append(rows)
        result["ticks_reached"].append(len(rows))
        refusal = next((line for line in combined.splitlines() if any(marker in line.lower()
                        for marker in ("sha-256 mismatch", "handshake refused", "protocol version mismatch"))), None)
        if refusal:
            errors.append(refusal)
            result["classification"] = "handshake refusal"
        if not any(line.startswith("NETWORK ") for line in trace.splitlines()):
            errors.append(f"{peer.name}: no NETWORK record (peer never connects)")
    for tick in range(1, min(max(rows, default=0) for rows in hashes) + 1):
        if any(tick not in rows for rows in hashes):
            errors.append(f"missing hash at tick={tick}")
            result["first_divergent_tick"] = tick
            result["first_divergent_field"] = "H tick"
            break
        if hashes[0][tick] != hashes[1][tick]:
            result["first_divergent_tick"] = tick
            index = next(i for i, pair in enumerate(itertools.zip_longest(
                hashes[0][tick], hashes[1][tick], fillvalue="<missing>")) if pair[0] != pair[1])
            result["first_divergent_field"] = f"H[{index + 2}]"
            result["divergent_values"] = [rows[tick][index] if index < len(rows[tick]) else "<missing>"
                                          for rows in hashes]
            break
        result["equal_ticks"] += 1
    result["simid_detail"] = [[line for line in log.splitlines() if "[SIMID]" in line][-20:] for log in logs]
    # Recorded kills exempt only that peer and the signal the runner sent.
    crashed = [i for i, code in enumerate(codes)
               if code is not None and code < 0
               and not ((cleanup or [False, False])[i] and code in (-15, -9))
               and not (i == killed and code == -9)]
    if crashed or codes != (expected_codes if expected_codes is not None else [0, 0]):
        errors.append(f"peer exit codes: {codes}")
    if result["desync_lines"]:
        errors.append(result["desync_lines"][0])
        result["classification"] = "desync"
    try:
        result["comparison"] = compare_traces(*peers, ticks, combat=False, max_extra=max_extra,
                                              require_commands=not strict if require_commands is None else require_commands)
    except (OSError, ValueError, IndexError) as exc:
        errors.append(f"{type(exc).__name__}: {exc}")
    try:
        if combat:
            common = min(max(rows, default=0) for rows in hashes)
            battle = [[line for line in text(peer / "session.trace").splitlines()
                       if line.startswith("B ") and int(line.split()[1]) <= common] for peer in peers]
            counts = [{f"{slot}:{event}": sum(r[2] == str(slot) and r[3] == event
                       and (event == "fire" or float(r[6]) > 0) for r in map(str.split, rows))
                       for slot in (0, 1) for event in ("fire", "damage")} for rows in battle]
            both = all(all(count.values()) for count in counts)
            result["combat_evidence"] = dict(per_peer=counts, both_groups=both)
            if battle[0] != battle[1]:
                raise ValueError("combat rows differ")
            if not all(sum(counts[0][f"{slot}:{event}"] for slot in (0, 1))
                       for event in ("fire", "damage")):
                raise ValueError("combat requires firing and positive damage")
            if not (loss or latency) and not both:
                raise ValueError("combat requires firing and damage from both owned groups")
    except (OSError, ValueError, IndexError) as exc:
        errors.append(f"{type(exc).__name__}: {exc}")
    if strict:
        errors.extend(strict_terminal_errors(peers))
    if result["first_divergent_tick"] is not None:
        errors.insert(0, f"first divergent tick={result['first_divergent_tick']} field={result['first_divergent_field']}")
        result["classification"] = "desync"
    result["errors"] = errors
    result["first_failing_line"] = errors[0] if errors else None
    if crashed and result.get("classification") != "desync":
        result["classification"] = "crash"
    result.setdefault("classification", "peer never connects" if any("no NETWORK" in e for e in errors)
                      else "transport stop" if any("STOP MP peer" in log for log in logs)
                      else "headless or path defect" if errors else "connected")
    result["result"] = "FAIL" if errors else "PASS"
    return result


def peak_rss(pid):
    # VmHWM is the kernel high-water mark (Windows: the peak working set), sampled while each owned PID exists.
    if sys.platform == "win32":
        import psutil
        try:
            return psutil.Process(pid).memory_info().peak_wset // 1024
        except psutil.Error:  # The peer may exit between poll() and the read.
            return 0
    try:
        status = text(Path(f"/proc/{pid}/status"))
    except OSError:  # The peer may exit between poll() and the /proc read.
        return 0
    for line in status.splitlines():
        if line.startswith("VmHWM:"):
            return int(line.split()[1])
    return 0


def stop(processes):
    for proc in processes:
        if proc.poll() is None:
            proc.terminate()
    try:
        for proc in processes:
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
    except BaseException:
        for proc in processes:
            if proc.poll() is None:
                proc.kill()
            proc.wait()
        raise


def run_pair(args):
    # The PC has no slot.sh: Windows runs headless peers only (no window, no GPU lease); the rendered lobby pair stays Linux only.
    if sys.platform != "linux" and not (sys.platform == "win32" and not args.lobby):
        raise RuntimeError("Linux only (Windows: headless peers only, no --lobby)")
    complete = getattr(args, "complete_mission", False)
    args.install = args.install.resolve()
    args.out = args.out.resolve()
    if complete:
        preflight_complete(args)
    args.out.mkdir(parents=True, exist_ok=False)
    peers = [args.out / "session" / name for name in ("host", "client")]
    for slot, peer in enumerate(peers):
        peer.mkdir(parents=True)
        (peer / "saves").mkdir()
        orders = peer_orders(args, slot)
        if isinstance(orders, bytes):
            (peer / "orders.txt").write_bytes(orders)
        else:
            (peer / "orders.txt").write_text(orders, encoding="utf-8")
    processes, peak, network, offsets = [], [0, 0], [None, None], [0, 0]
    started = time.monotonic()
    failure = None
    shim = ClientShim(args.loss, args.latency, args.jitter)
    events, ticks, exits, cleanup = [], [0, 0], [None, None], [False, False]
    killed = None
    transport_exit = None
    last_tick_wall = [None, None]
    lobby = LobbyDriver(peers) if args.lobby else None
    try:
        with ExitStack() as logs:
            relay = logs.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
            relay.bind(("127.0.0.1", args.port + 1))
            upstream, client = ("127.0.0.1", args.port), None
            commands = [peer_command(args, peer, slot) for slot, peer in enumerate(peers)]
            if complete:
                require_same_seed([env for _, env in commands])
            for (argv, env), peer in zip(commands, peers):
                log = logs.enter_context((peer / "launcher.log").open("w", encoding="utf-8"))
                err = logs.enter_context((peer / "launcher.err.log").open("w", encoding="utf-8"))
                # background-launch: allow Linux headless peers under slot.sh --game, or Windows --headless peers (console_child, no window); only owned PIDs are stopped
                processes.append(subprocess.Popen(argv, cwd=args.install, env=env, stdout=log, stderr=err, **_cc_kw(True)))
            while True:
                if lobby:
                    lobby.pump()
                now = time.monotonic()
                elapsed = now - started
                if elapsed > args.timeout:
                    raise TimeoutError("pair exceeded proof timeout")
                for slot, (peer, proc) in enumerate(zip(peers, processes)):
                    peak[slot] = max(peak[slot], peak_rss(proc.pid))
                    path = peer / "session.trace"
                    if path.exists():
                        with path.open(encoding="utf-8", errors="replace") as trace:
                            trace.seek(offsets[slot])
                            while line := trace.readline():
                                if not line.endswith("\n"):
                                    break
                                offsets[slot] = trace.tell()
                                if line.startswith("NETWORK ") and network[slot] is None:
                                    network[slot] = elapsed
                                if line.startswith("H "):
                                    tick = int(line.split()[1])
                                    if tick > ticks[slot]:
                                        ticks[slot] = tick
                                        last_tick_wall[slot] = elapsed
                    if proc.poll() is not None and exits[slot] is None:
                        exits[slot] = elapsed
                        # A fault victim must not cause us to terminate its survivor.
                        if proc.returncode == 3 and not (args.kill_peer or args.stall_ms):
                            transport_exit = elapsed if transport_exit is None else transport_exit
                        elif proc.returncode != 0 and not (args.kill_peer or args.stall_ms):
                            raise RuntimeError(f"{peer.name} exited {proc.returncode}")
                        if proc.returncode != 3 and ticks[slot] < args.ticks and not (args.kill_peer or args.stall_ms or getattr(args, "win_after_sec", 0) or complete):
                            raise RuntimeError(f"{peer.name} exited before tick target")
                if all(value is not None for value in exits):
                    break
                if transport_exit is not None and elapsed - transport_exit >= 20:
                    raise TimeoutError("transport shutdown exceeded 20 seconds")
                if args.stall_ms and not events and min(ticks) >= args.stall_tick:
                    shim.stall_until = now + args.stall_ms / 1000
                    events.append(dict(event="stall", ticks=ticks.copy(), wall=elapsed, ms=args.stall_ms))
                if events and events[-1]["event"] == "stall" and now >= shim.stall_until:
                    events.append(dict(event="resume", ticks=ticks.copy(), wall=elapsed))
                if args.kill_peer and killed is None and min(ticks) >= args.kill_tick:
                    killed = 0 if args.kill_peer == "host" else 1
                    if processes[killed].poll() is not None:
                        raise RuntimeError("kill target exited before injection")
                    processes[killed].kill()
                    events.append(dict(event="kill", peer=args.kill_peer, pid=processes[killed].pid,
                                       ticks=ticks.copy(), wall=elapsed))
                injection = next((e for e in events if e["event"] in ("kill", "stall")), None)
                if injection and elapsed - injection["wall"] > 20 and (args.kill_peer or any(p.returncode == 3 for p in processes)):
                    raise TimeoutError("fault shutdown exceeded 20 seconds")
                for packet, destination in shim.ready(now):
                    try:
                        relay.sendto(packet, destination)
                    except ConnectionResetError:
                        pass   # Windows reports an ICMP port-unreachable from a peer that is not listening yet as a socket error
                if select.select([relay], [], [], 0.005)[0]:
                    try:
                        packet, source = relay.recvfrom(65535)
                    except ConnectionResetError:
                        continue
                    if source == upstream:
                        if client is not None:
                            shim.enqueue(packet, client, time.monotonic())
                    else:
                        if client is not None and client != source:
                            raise ValueError("unexpected third peer at client shim")
                        client = source
                        shim.enqueue(packet, upstream, time.monotonic())
    except (OSError, ValueError, RuntimeError, TimeoutError, KeyboardInterrupt) as exc:
        failure = f"{type(exc).__name__}: {exc}"
    finally:
        cleanup = [proc.poll() is None for proc in processes]
        stop(processes)
    codes = [proc.returncode for proc in processes]
    codes.extend([None] * (2 - len(codes)))
    receipt = dict(events=events, cleanup_kill=cleanup, exit_wall_seconds=exits,
                   last_tick_wall=last_tick_wall, faults=shim.receipt())
    result = evaluate_run(args, peers, codes, ticks, receipt)
    if lobby:
        (args.out / "menu-flow.json").write_text(json.dumps(
            dict(steps=lobby.steps, actions=lobby.actions), indent=2) + "\n", encoding="utf-8")
        if lobby.steps != [4, 3]:
            failure = failure or "incomplete lobby flow: expected steps [4, 3]"
    if failure:
        result.update(result="FAIL", runner_error=failure)
        result["first_failing_line"] = result["first_failing_line"] or failure
    result.update(wall_seconds=time.monotonic() - started, peak_rss_kib=peak,
                  rendezvous_seconds=max(network) if all(n is not None for n in network) else None,
                  pids=[proc.pid for proc in processes], requested_ticks=args.ticks, combat=args.combat)
    result.update(receipt)
    result["first_failure"] = first_failure(result, peers)
    if result["result"] == "FAIL":
        result["peer_stdio"] = {p.name: {
            "stdout": (text(p / "stdout.log") + text(p / "launcher.log"))[-4096:],
            "stderr": (text(p / "stderr.log") + text(p / "launcher.err.log"))[-4096:]} for p in peers}
    (args.out / "verdict.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{result['result']} ticks={result['ticks_reached']} equal={result['equal_ticks']} "
          f"wall={result['wall_seconds']:.2f}s verdict={args.out / 'verdict.json'}", flush=True)
    return result


def autowin_errors(peers):
    """A forced soak win is not a completed mission: its telemetry in a peer log fails complete-mission mode."""
    return [f"{peer.name}: forced soak win telemetry ({marker}) in a complete-mission run"
            for peer in peers for marker in ("[SOAK] autowin", "[SOAK] campaign-complete")
            if any(marker in text(peer / name) for name in ("stdout.log", "launcher.log"))]


def mission_identity_errors(peers, mission):
    """A --mission row counts only when both traces name that mission on their IDENTITY line."""
    errors = []
    for peer in peers:
        named = [line.split("mission=", 1)[1].split()[0] for line in text(peer / "session.trace").splitlines()
                 if line.startswith("IDENTITY ") and "mission=" in line]
        if named != [mission]:
            errors.append(f"{peer.name}: trace names mission {named or 'none'}, asked {mission}")
    return errors


def refused_order_errors(peers):
    """--mission: an R row is an order the game refused (runtime.cpp writes it on refusal); equal refusals on both peers still fail."""
    return [f"{peer.name}: refused order: {line}" for peer in peers
            for line in text(peer / "session.trace").splitlines() if line.split()[:1] == ["R"]][:2]


def unit_rows(peer, last):
    """{step: {number: fields}} from the U rows of one trace, up to step last. fields is None for a unit that is gone."""
    rows = {}
    for line in text(peer / "session.trace").splitlines():
        words = line.split()
        if words[:1] != ["U"] or int(words[1]) > last:
            continue
        fields = None
        if words[3] != "gone":
            fields = dict(word.split("=", 1) for word in words[3:])
            fields["pos"] = tuple(float(v) for v in fields["pos"].split(","))
        rows.setdefault(int(words[1]), {})[int(words[2])] = fields
    return rows


def own_order_evidence(peers, ticks):
    """240: (errors, facts) of a run with own orders. Equal steps alone also pass when one player has no unit, sent no order or never moved,
    so each side has to show: a usable unit, only own units selected, a refused order for the other's unit, and from OWN_MOVE_TICKS steps up
    an own order in the agreed stream and a unit that walked."""
    errors, rows = [], [unit_rows(peer, ticks) for peer in peers]
    if rows[0] != rows[1]:
        step = next(s for s in sorted({*rows[0], *rows[1]}) if rows[0].get(s) != rows[1].get(s))
        errors.append(f"units: the two traces differ at step {step}")
    start = rows[0].get(1, {})
    facts = dict(units=[0, 0], usable=[0, 0], moved="not checked" if ticks < OWN_MOVE_TICKS else [{}, {}])
    if not start:
        return [*errors, "units: no unit rows (U) in the host trace"], facts
    for slot, peer in enumerate(peers):
        lines = text(peer / "session.trace").splitlines()
        owned = {n: unit for n, unit in start.items() if unit and unit["owner"] == str(slot)}
        usable = {n: unit for n, unit in owned.items() if unit["usable"] == "1"}
        facts["units"][slot], facts["usable"][slot] = len(owned), len(usable)
        if not usable:
            errors.append(f"{peer.name}: this player has no usable unit ({len(owned)} owned)")
        selected = next((line.split("movers=", 1)[1] for line in lines if line.startswith(f"SELECTED slot={slot} ")), None)
        if selected != ",".join(str(n) for n, _ in sorted(usable.items())):
            errors.append(f"{peer.name}: selected at the start {selected!r}, own usable units {sorted(usable)}")
        refusals = [line for line in lines if line.startswith(f"OWNERSHIP slot={slot} ")]
        if not any(line.endswith(" rejected") for line in refusals):
            errors.append(f"{peer.name}: no refused order for the other player's unit ({refusals[0] if refusals else 'no OWNERSHIP row'})")
        if ticks < OWN_MOVE_TICKS:
            continue
        source = (100 + slot).to_bytes(4, "little").hex()  # code/net/lockstep.h peerSourceBase; bytes 8..11 of an order
        orders = [line.split() for line in lines if line.startswith("C ") and line.split()[2][16:24] == source]
        refused = {(words[1]) for words in map(str.split, lines) if words[:1] == ["R"] and words[2] == str(100 + slot)}
        if not any(words[1] not in refused for words in orders):
            errors.append(f"{peer.name}: no accepted order of this player in the agreed steps")
        for n, unit in usable.items():
            later = [row[n]["pos"] for step, row in rows[0].items() if step > 1 and row.get(n)]
            facts["moved"][slot][str(n)] = (round(max(math.dist(unit["pos"], pos) for pos in later), 1) if later else "unknown")
        if usable and not any(isinstance(d, float) and d >= OWN_MOVED for d in facts["moved"][slot].values()):
            errors.append(f"{peer.name}: no unit moved {OWN_MOVED} units on its own order: {facts['moved'][slot]}")
    return errors, facts


BUILD_LINE = re.compile(r"\[BUILD_FINGERPRINT v1\]\s+sha=(\S+)\s+dirty=(\d)")


def build_fingerprints(peers):
    """[(sha, dirty)] of each peer's exe from its [BUILD_FINGERPRINT v1] line, None for a peer without one."""
    found = []
    for peer in peers:
        match = next((m for name in ("stdout.log", "launcher.log") for m in [BUILD_LINE.search(text(peer / name))] if m), None)
        found.append([match.group(1), match.group(2) == "1"] if match else None)
    return found


def build_errors(builds):
    """Both peers must name one clean build, so a row says which exe it measured."""
    if any(b is None for b in builds):
        return ["build: a peer log has no [BUILD_FINGERPRINT v1] line"]
    if builds[0][0] != builds[1][0]:
        return [f"build: peers run different exes {builds[0][0]} and {builds[1][0]}"]
    if any(dirty for _, dirty in builds):
        return [f"build: {builds[0][0]} is a dirty build"]
    return []


PEER_LOSS = ("STOP MP peer disconnected", "STOP MP peer stalled")


def first_failure(result, peers):
    """The cause of a failed row, in order: a differing step; a STOP line that is not a peer loss, from either peer; a T row before the
    asked steps; the runner's own error; a peer-loss STOP; a peer without a trace; the first evaluation error."""
    if result["result"] == "PASS":
        return None
    if result.get("first_divergent_tick") is not None:
        return f"first differing step {result['first_divergent_tick']} {result['first_divergent_field']}"
    stops = [(peer.name, line.strip()) for peer in peers for name in ("session.trace", "stdout.log", "launcher.log")
             for line in text(peer / name).splitlines() if line.lstrip().startswith("STOP ")]
    real = next((f"{name}: {line}" for name, line in stops if not line.startswith(PEER_LOSS)), None)
    if real:
        return real
    terminal = next((f"{peer.name}: mission ended at step {line.split()[1]}: {line.strip()}" for peer in peers
                     for line in text(peer / "session.trace").splitlines()
                     if line.split()[:1] == [TERMINAL_ROW] and len(line.split()) > 1 and line.split()[1].isdigit()
                     and int(line.split()[1]) < result.get("requested_ticks", 0)), None)
    if terminal:
        return terminal
    if result.get("runner_error"):
        return f"runner: {result['runner_error']}"
    if stops:
        return f"{stops[0][0]}: {stops[0][1]}"
    missing = next((peer.name for peer in peers if not (peer / "session.trace").is_file()), None)
    if missing:
        return f"{missing}: no session.trace (the peer ended before it wrote one)"
    return result.get("first_failing_line")


def evaluate_run(args, peers, codes, ticks, receipt):
    events, cleanup, exits = (receipt[key] for key in ("events", "cleanup_kill", "exit_wall_seconds"))
    killed = next((0 if e["peer"] == "host" else 1 for e in events
                   if e["event"] == "kill" and e["peer"] == args.kill_peer), None)
    stopped_stall = args.stall_ms and codes == [3, 3]
    expected = codes if killed is not None or stopped_stall else None
    complete = getattr(args, "complete_mission", False)
    compared = min(ticks) if expected or complete or getattr(args, "win_after_sec", 0) else args.ticks
    orders = getattr(args, "orders", None) or orders_kind(args)
    result = evaluate(peers, compared, codes, args.combat, expected, args.ticks if expected else 2,
                      args.loss, args.latency, cleanup, killed, strict=complete,
                      require_commands=None if orders != "none" else False)
    errors = result["errors"]
    mission = getattr(args, "mission", None)
    result.update(mission=mission or "mc2_01", orders=orders, build=build_fingerprints(peers))
    if mission:
        # A wrong mission, a refused order or a wrong build is a FAIL even when the runner limit cut the pair off.
        result["run_errors"] = (mission_identity_errors(peers, mission) + refused_order_errors(peers)
                                + build_errors(result["build"]))
        errors.extend(result["run_errors"])
    if orders == "own":
        own_errors, result["own_orders"] = own_order_evidence(peers, min(compared, *ticks))
        errors.extend(own_errors)
    if complete:
        errors.extend(autowin_errors(peers))
        # The tick and wall caps are failure limits: the mission must end by itself below them.
        if min(ticks) >= args.ticks:
            errors.append("mission end was not reached before the tick cap")
        result["mission_end_tick"] = min(ticks)
    if getattr(args, "win_after_sec", 0):
        # The mission must end on its own, before the tick cap, on both peers.
        for peer in peers:
            if not any("[SOAK] autowin" in text(peer / name) for name in ("stdout.log", "launcher.log")):
                errors.append(f"{peer.name}: mission never reached its end (no autowin record)")
        if min(ticks) >= args.ticks:
            errors.append("mission end was not reached before the tick cap")
        result["mission_end_tick"] = min(ticks)
    if args.kill_peer:
        survivor = 1 - killed if killed is not None else None
        if survivor is None or codes[survivor] != 3 or cleanup[survivor]:
            errors.append("survivor did not exit independently with code 3 after kill injection")
        elif not any(marker in text(peers[survivor] / "session.trace") for marker in
                     ("STOP MP peer disconnected", "STOP MP peer stalled")):
            errors.append("survivor missing peer-loss diagnostic")
        if min(ticks) < args.kill_tick:
            errors.append("incomplete pre-kill hashes")
    if args.stall_ms:
        if not any(e["event"] == "stall" for e in events):
            errors.append("stall was not injected")
        if stopped_stall and any("STOP MP peer stalled" not in text(p / "session.trace") for p in peers):
            errors.append("both stalled peers must report STOP MP peer stalled")
        if not stopped_stall and not any(e["event"] == "resume" for e in events):
            errors.append("stall did not resume")
    if expected:
        injection = next(e for e in events if e["event"] in ("kill", "stall")) if events else None
        shutdown = max(exits) - injection["wall"] if injection and all(v is not None for v in exits) else None
        result["peer_loss_shutdown_seconds"] = shutdown
        if shutdown is None or shutdown > 20 or any(cleanup):
            errors.append("fault shutdown was not independent within 20 seconds")
    if args.loss and not receipt["faults"]["dropped"]:
        errors.append("loss injection did not drop a datagram")
    if spec := hook_spec(peers):
        hook_errors, result["watch_hook"] = hook_receipt_errors(peers, spec)
        errors.extend(hook_errors)
    result.update(result="FAIL" if errors else "PASS", first_failing_line=errors[0] if errors else None)
    return result


def ports_free(port):
    for p in (port, port + 1):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            try:
                probe.bind(("127.0.0.1", p))
            except OSError:
                return False
    return True


def machine_busy(limit=95.0, wait=60):
    """True when the CPU stays above limit percent for wait seconds (a row then counts as NOT RUN, never FAIL)."""
    try:
        import psutil
    except ImportError:
        return False
    deadline = time.monotonic() + wait
    while psutil.cpu_percent(interval=1) > limit:
        if time.monotonic() >= deadline:
            return True
    return False


RUNNER_LIMIT = "TimeoutError: pair exceeded proof timeout"


def runner_cutoff(result, limit):
    """Why a pair the runner itself stopped at its wall limit is NOT RUN, or None. Only while the pair was still stepping within 10 s
    of the limit; a differing step, a game STOP line, a hang, a pair that never stepped, a wrong mission, a refused order and a
    wrong build stay FAIL."""
    # first_failure ranks a differing step, a game STOP line and an early T row above the runner's error.
    if result.get("runner_error") != RUNNER_LIMIT or result.get("first_failure") != f"runner: {RUNNER_LIMIT}":
        return None
    if result.get("run_errors"):
        return None
    walls = [w for w in result.get("last_tick_wall") or [] if w is not None]
    if not walls or max(walls) < limit - 10:
        return None
    load = result.get("rendezvous_seconds")
    return (f"runner limit {limit} s reached at {result.get('equal_ticks', 0)} equal steps"
            + (f", loading took {load:.0f} s" if load is not None else ""))


def sweep_row(mission, result=None, reason=None, seconds=0.0, limit=0):
    """One table row; a row without a game run, or one the runner cut off, says NOT RUN and why, never PASS or FAIL."""
    row = dict(mission=mission, orders="own", units=None, seconds=round(seconds, 1))
    cutoff = runner_cutoff(result, limit) if result is not None else None
    if result is None or cutoff:
        return dict(row, result="NOT RUN", steps_equal=None if result is None else result.get("equal_ticks"), first_diff=None,
                    exit_codes=None if result is None else result.get("peer_exit_codes"), first_error=reason or cutoff,
                    build=None if result is None else result.get("build"))
    diff = None if result["first_divergent_tick"] is None else f"{result['first_divergent_tick']} {result['first_divergent_field']}"
    row = dict(row, orders=result.get("orders", "none"), units=(result.get("own_orders") or {}).get("units"),
               result=result["result"], steps_equal=result["equal_ticks"],
               steps_reached=result["ticks_reached"], first_diff=diff, exit_codes=result["peer_exit_codes"],
               first_error=result.get("first_failure") if result["result"] != "PASS" else None, build=result.get("build"))
    if row["result"] == "PASS" and (row["steps_equal"] or 0) < SWEEP_TICKS:
        row.update(result="FAIL", first_error=f"only {row['steps_equal']} equal steps, {SWEEP_TICKS} required")
    return row


def sweep_table(rows):
    lines = ["| mission | result | orders | units host/second | build | steps equal | first differing step, field | exit codes | first failure "
             "| seconds |", "|---|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        build = ",".join(sorted({b[0] + ("+dirty" if b[1] else "") for b in r.get("build") or [] if b})) or "-"
        error = (r["first_error"] or "").replace("|", "/").replace("\n", " ")[:200]
        units = "/".join(map(str, r["units"])) if r.get("units") else "unknown"
        lines.append(f"| {r['mission']} | {r['result']} | {r['orders']} | {units} | {build} | {r['steps_equal']} | {r['first_diff'] or '-'} | "
                     f"{r['exit_codes']} | {error} | {r['seconds']} |")
    lines.append("")
    lines.append(f"PASS: both peers started this mission (IDENTITY rows) and kept {SWEEP_TICKS} equal steps, and each player "
                 f"had a usable unit that walked {OWN_MOVED} units on that player's order. "
                 "NOT RUN: no game, or the runner's own wall limit ended a pair that was still stepping.")
    return "\n".join(lines) + "\n"


def write_sweep(out, rows):
    (out / "sweep.json").write_text(json.dumps(rows, indent=2) + "\n", encoding="utf-8")
    (out / "sweep.md").write_text(sweep_table(rows), encoding="utf-8")


def sweep_out_used(out):
    """An --out that already holds a sweep: its rows would be overwritten and every pair folder refused."""
    return (out / "sweep.json").exists() or any(out.glob("mc2_[0-9][0-9]"))


def run_sweep(args):
    """All 24 stock missions, each side moving its own units, one pair at a time: SWEEP_TICKS steps, args.sweep_seconds wall limit each. Goes on after a
    failure, writes both tables after every row, ends on Ctrl-C; only the peers run_pair started are stopped (it owns its Popen handles)."""
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    rows = []
    for number in range(1, 25):
        mission = f"mc2_{number:02d}"
        started = time.monotonic()
        stop_sweep = False
        if not ports_free(args.port):
            rows.append(sweep_row(mission, reason=f"ports {args.port} and {args.port + 1} taken"))
        elif machine_busy():
            rows.append(sweep_row(mission, reason="PC too busy (CPU above 95% for 60 s)"))
        else:
            one = copy.copy(args)
            one.mission, one.ticks, one.timeout, one.out = mission, SWEEP_TICKS, args.sweep_seconds, out / mission
            one.host_orders = one.client_orders = None
            one.win_after_sec = 0
            try:
                result = run_pair(one)
            except Exception as exc:   # the runner broke (out folder, launch, evaluation): no verdict, and one broken row does not end the sweep
                rows.append(sweep_row(mission, reason=f"runner error, no verdict: {type(exc).__name__}: {exc}",
                                      seconds=time.monotonic() - started))
            else:
                if (result.get("runner_error") or "").startswith("KeyboardInterrupt"):
                    rows.append(sweep_row(mission, reason="interrupted (Ctrl-C)", seconds=time.monotonic() - started))
                    stop_sweep = True
                else:
                    rows.append(sweep_row(mission, result, seconds=time.monotonic() - started, limit=args.sweep_seconds))
        write_sweep(out, rows)
        print(f"{mission}: {rows[-1]['result']}", flush=True)
        if stop_sweep:
            break
    print(sweep_table(rows), flush=True)
    return rows


SWEEP_TICKS, SWEEP_SECONDS = 1800, 780


def refuse(message):
    """A refused option set: the message on stderr and exit code 2, never the code 1 of a pair that failed."""
    print(message, file=sys.stderr)
    raise SystemExit(2)


def mission_options(argv):
    """Pull --mission / --sweep / --sweep-seconds out of argv: the shared parser (run_mp_loopback_proof) is not edited."""
    ap = argparse.ArgumentParser(add_help=False, allow_abbrev=False)
    ap.add_argument("--mission", help="stock mission mc2_01..mc2_24 for both peers; each side moves its own units unless "
                                      "--host-orders and --client-orders are given")
    ap.add_argument("--sweep", action="store_true", help="every stock mission with own orders, one pair at a time, 1800 steps, "
                                                         "--sweep-seconds each (--ticks and --timeout are not used)")
    ap.add_argument("--sweep-seconds", type=int, default=SWEEP_SECONDS)
    own, rest = ap.parse_known_args(sys.argv[1:] if argv is None else argv)
    return own, rest


def mission_refusal(args):
    """Why this option set is refused for --mission / --sweep, or None."""
    if args.mission is not None and not re.fullmatch(r"mc2_(0[1-9]|1[0-9]|2[0-4])", args.mission):
        return f"--mission must be mc2_01..mc2_24, got {args.mission!r}"
    if args.lobby and (args.sweep or (args.mission or "mc2_01") != "mc2_01"):
        return "--lobby always starts mc2_01 (main menu code): do not combine with --sweep or another --mission"
    if args.sweep:
        if args.mission:
            return "--sweep runs every mission; do not combine with --mission"
        if not 1 <= args.sweep_seconds <= 86400:
            return f"--sweep-seconds must be 1..86400, got {args.sweep_seconds}"
        if args.win_after_sec:
            return "--sweep needs 1800 real steps per mission; do not combine with --win-after-sec"
        if (args.complete_mission or args.lobby or args.kill_peer or args.stall_ms or args.combat or args.compare_only
                or args.loss or args.latency or args.jitter):
            return "--sweep runs plain headless pairs (no complete-mission, lobby, fault injection, combat or compare-only)"
        if args.host_orders or args.client_orders or args.orders_plan or args.mission_fit:
            return "--sweep sends its own orders: one mission's order files or plan do not fit the other 23"
        if sweep_out_used(args.out):
            return f"--out {args.out} already holds a sweep; pick a new folder"
    if args.mission and not args.complete_mission:
        if bool(args.host_orders) != bool(args.client_orders):
            return "--mission sends both order files or none: give --host-orders and --client-orders together"
        if args.combat:
            return "--mission sends no attack orders: do not combine with --combat"
        if args.orders_plan:
            return "--orders-plan is resolved only with --complete-mission"
        if args.mission_fit:
            return "--mission loads the stock mission: --mission-fit names other mission data"
    if args.complete_mission and not (args.host_orders and args.client_orders) and plan_mission(args) != (args.mission or "mc2_01"):
        return f"--complete-mission order plan is for {plan_mission(args)}, not {args.mission or 'mc2_01'}"
    return None


def plan_mission(args):
    """The mission an order plan was written for (the empty --complete-mission fixture belongs to mc2_01)."""
    if getattr(args, "orders_plan", None):
        return json.loads(Path(args.orders_plan).read_text(encoding="utf-8"))["mission"]
    return "mc2_01"


def main(argv=None):
    own, rest = mission_options(argv)
    args = arguments(rest, combat_ticks=3600, lobby_ticks=900)
    args.mission, args.sweep, args.sweep_seconds = own.mission, own.sweep, own.sweep_seconds
    reason = mission_refusal(args)
    if reason:
        refuse(reason)
    if (args.role != "both" or args.address != "127.0.0.1"
            or args.render != ("both" if args.lobby else "none") or args.wall_clock or args.force_desync
            or args.client_install != args.install or args.kill_peer == "both"):
        raise SystemExit("Linux pair supports headless or --lobby --render both loopback peers")
    if args.complete_mission and (args.lobby or args.kill_peer or args.stall_ms or args.win_after_sec or args.combat):
        raise SystemExit("--complete-mission runs headless without lobby, fault injection, combat policy or --win-after-sec")
    if args.lobby and (args.loss or args.latency or args.jitter or args.stall_ms or args.kill_peer):
        raise SystemExit("Lobby peers connect directly on 23460; fault injection requires headless peers")
    if args.compare_only:
        original = json.loads((args.out / "verdict.json").read_text(encoding="utf-8"))
        if args.mission and original.get("mission") not in (None, args.mission):
            refuse(f"--compare-only: the verdict is for {original['mission']}, not {args.mission}")
        if (args.mission or original.get("mission") not in (None, "mc2_01")) and "orders" not in original:
            refuse("--compare-only: a --mission verdict without an orders field predates r7; run the pair again")
        # The run's mission and orders come from its verdict: a run without orders is judged as one.
        args.orders = original.get("orders")
        if args.orders in ("none", "own", "file") and not args.complete_mission:
            args.mission = args.mission or original.get("mission")
        peers = [args.out / "session" / name for name in ("host", "client")]
        result = evaluate_run(args, peers, original["peer_exit_codes"], original["ticks_reached"], original)
        # Only the superseded combat policy may be removed from the original failures.
        result["errors"].extend(e for e in original["errors"] if "combat requires firing and damage from both owned groups" not in e
                                and e not in result["errors"])
        if original.get("runner_error"):
            result["errors"].append(original["runner_error"])
        # Rebuild from current evaluation; stale failure diagnostics are not inputs.
        result.update(requested_ticks=args.ticks, combat=args.combat,
                      loss=args.loss, latency=args.latency, jitter=args.jitter,
                      stall_ms=args.stall_ms, stall_tick=args.stall_tick,
                      kill_peer=args.kill_peer, kill_tick=args.kill_tick)
        for key in ("events", "cleanup_kill", "exit_wall_seconds", "faults"):
            result[key] = original[key]
        result.update(result="FAIL" if result["errors"] else "PASS",
                      first_failing_line=next(iter(result["errors"]), None))
        (args.out / "verdict.reeval.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    elif args.sweep:
        rows = run_sweep(args)
        return 0 if all(row["result"] == "PASS" for row in rows) else 1
    else:
        result = run_pair(args)
    return 0 if result["result"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())

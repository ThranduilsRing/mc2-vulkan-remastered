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
import struct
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
    if getattr(args, "cameras", None):
        env["MC2_CAMERA_PARK"] = args.cameras[slot]   # --play: one side films its own units, the other the enemy it hunts
    if getattr(args, "detail", False):
        env["MC2_SIM_IDENTITY_TRACE_DETAIL"] = "1"   # the --play probe pair only: [SIMID bits] rows name every unit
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
    """What the peers are sent: "file" (order files or a plan), "own" (--mission without order files: each side orders the units the game
    says it owns, code/net/runtime.cpp ownmove and rejectother) or "fixture" (the mc2_01 fixture)."""
    if getattr(args, "complete_mission", False):
        return "file"
    if getattr(args, "play_orders", None):
        return "play"
    if getattr(args, "mission", None):
        return "file" if getattr(args, "host_orders", None) else "own"
    return "fixture"


def own_orders(slot, ticks):
    """The own-order script of one side: a foreign order to refuse, then a move of about 170 units out (+120,+120) and back. The second
    player's first move starts at step 300, so the unit row of step 300 shows its unit still in place. Rows past the run are left out."""
    rows = [(30, "rejectother"), (60 if slot == 0 else 300, "ownmove 120 120"), (900 if slot == 0 else 1200, "ownmove -120 -120")]
    return "".join(f"{tick} 0 {verb}\n" for tick, verb in rows if tick < ticks)


def peer_orders(args, slot):
    """Orders for one peer: the --complete-mission order files or --orders-plan, else the movement/combat fixture.
    --mission: the given order file byte for byte, or the own-order script (no units are predicted from mission data)."""
    if getattr(args, "orders", None) == "none":
        return ""
    if getattr(args, "play_orders", None):
        return args.play_orders[slot]
    if getattr(args, "mission", None) and not getattr(args, "complete_mission", False):
        path = (getattr(args, "host_orders", None), getattr(args, "client_orders", None))[slot]
        return Path(path).read_bytes() if path else own_orders(slot, args.ticks)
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
        # A fresh user dir has no options.cfg and the game crashes at startup reading it (code/mechcmd2.cpp:694-717 ignores the failed open;
        # reported in the hand-in): the stock empty block lets the pair start.
        (peer / "options.cfg").write_text("FITini \n\n[MechCommander2]\n", encoding="utf-8")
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
    cut_wall = 0.0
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
                loaded = max(network) if all(n is not None for n in network) else None   # NETWORK follows "LOADED both peers"
                if not uses_limits(args):
                    if elapsed > args.timeout:
                        raise TimeoutError("pair exceeded proof timeout")
                elif loaded is None and elapsed > getattr(args, "load_seconds", LOAD_SECONDS):
                    raise LoadLimit(f"loading exceeded {getattr(args, 'load_seconds', LOAD_SECONDS)} s")
                elif loaded is not None and elapsed - loaded > getattr(args, "play_seconds", PLAY_SECONDS):
                    cut_wall = loaded + getattr(args, "play_seconds", PLAY_SECONDS)
                    raise PlayLimit(f"play exceeded {getattr(args, 'play_seconds', PLAY_SECONDS)} s after loading")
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
    if cutoff := runner_cutoff(result, peers, cut_wall):
        # The PC was too slow, which is no fault of the game: NOT RUN with the reason, never FAIL.
        result.update(result="NOT RUN", not_run=cutoff, label=None)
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


UNIT_ROW = re.compile(r"UNIT (\d+) (\d+) part=(\d+) kind=(\w+) owner=(\d) usable=(\d) pos=(-?[\d.]+),(-?[\d.]+)$")
MOVE_STEPS, MOVE_UNITS = 600, 100.0


def own_order_errors(peers, ticks):
    """--mission without order files: each side needs, in its own trace, a usable unit it owns, an order of its own (C row from source
    100 for the host, 101 for the second player, bytes 8 to 11 of the row, without an R row), one refused foreign order, only its own
    units selected, the same unit rows as the other side and, from MOVE_STEPS steps on, a unit that came more than MOVE_UNITS from its
    start. A run that cannot show one of these says so; none of them passes by absence."""
    errors, rows = [], []
    for slot, peer in enumerate(peers):
        lines = text(peer / "session.trace").splitlines()
        units = [m.groups() for m in map(UNIT_ROW.match, lines) if m and int(m.group(1)) <= ticks]
        rows.append([line for line in lines if line.startswith("UNIT ") and int(line.split()[1]) <= ticks])
        mine = {int(u[1]) for u in units if u[0] == "1" and int(u[4]) == slot}
        usable = {int(u[1]) for u in units if u[0] == "1" and int(u[4]) == slot and u[5] == "1"}
        who = f"{peer.name}: "
        if not usable:
            errors.append(who + f"no usable unit owned by slot {slot}" + ("" if units else " (no UNIT rows)"))
        sent = [l for l in lines if l.startswith("C ") and len(l.split()) > 2 and int.from_bytes(bytes.fromhex(l.split()[2])[8:12], "little") == 100 + slot]
        if not sent:
            errors.append(who + f"no order from source {100 + slot}")
        if any(l.startswith("R ") and l.split()[2] == str(100 + slot) for l in lines):
            errors.append(who + f"an own order was refused (R row, source {100 + slot})")
        if not any(l.startswith(f"OWNERSHIP slot={slot} ") and l.endswith(" rejected") for l in lines):
            errors.append(who + ("no foreign unit to refuse an order for" if any(l.startswith("REJECTOTHER ") for l in lines)
                                 else "no refused foreign order"))
        picked = next((l.split("units=")[1] for l in lines if l.startswith(f"SELECTED slot={slot} ")), None)
        if picked is None:
            errors.append(who + "no SELECTED row")
        else:
            chosen = set() if picked == "none" else {int(n) for n in picked.split(",")}
            if chosen - mine or usable - chosen:
                errors.append(who + f"selected units {sorted(chosen)}, owned usable units {sorted(usable)}")
        if ticks >= MOVE_STEPS and usable:
            start = {int(u[1]): (float(u[6]), float(u[7])) for u in units if u[0] == "1"}
            far = max((math.dist(start[int(u[1])], (float(u[6]), float(u[7]))) for u in units
                       if int(u[1]) in usable and int(u[0]) > 1 and int(u[1]) in start), default=None)
            if far is None:
                errors.append(who + "moved: unknown, no unit row after the start")
            elif far <= MOVE_UNITS:
                errors.append(who + f"no unit moved more than {MOVE_UNITS:.0f} units (farthest {far:.1f})")
    if rows[0] != rows[1]:
        errors.append("unit rows differ between the sides")
    return errors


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
    race = not (expected or complete or args.kill_peer or args.stall_ms) and end_race(peers, codes, cleanup)
    compared = min(ticks) if expected or complete or race or getattr(args, "win_after_sec", 0) else args.ticks
    orders = getattr(args, "orders", None) or orders_kind(args)
    result = evaluate(peers, compared, codes, args.combat, expected, args.ticks if expected else 2,
                      args.loss, args.latency, cleanup, killed, strict=complete,
                      require_commands=None if orders != "none" else False)
    errors = result["errors"]
    if race:   # one game 0, the other 3 after "MP peer disconnected": the end race of brief 219, judged by the steps below
        errors[:] = [e for e in errors if not e.startswith("peer exit codes")]
        if result["equal_ticks"] < args.ticks - 1:
            errors.append(f"end race after only {result['equal_ticks']} of {args.ticks} equal steps")
    mission = getattr(args, "mission", None)
    result.update(mission=mission or "mc2_01", orders=orders, build=build_fingerprints(peers))
    if orders == "own":
        result["own_order_errors"] = own_order_errors(peers, compared)
        errors.extend(result["own_order_errors"])
    if mission:
        # A wrong mission, a refused order or a wrong build is a FAIL even when the runner limit cut the pair off.
        # --play: orders to units that died are refused on both sides alike (play_report compares the rows)
        result["run_errors"] = (mission_identity_errors(peers, mission) + ([] if getattr(args, "play", False) else refused_order_errors(peers))
                                + build_errors(result["build"]))
        errors.extend(result["run_errors"])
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
    if getattr(args, "play", False):
        result["play"] = play_report(peers, compared)
        errors.extend(result["play"]["errors"])
    result["end_race"] = bool(race and not errors)
    result.update(result="FAIL" if errors else "END RACE" if race else "PASS", first_failing_line=errors[0] if errors else None)
    if "play" in result:
        result["label"] = play_label(result["play"]) if not errors else None
    result["columns"] = columns(result, peers, args.ticks, codes)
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


LOAD_SECONDS, PLAY_SECONDS, PLAY_TICKS = 600, 180, 3600
PHASE_LINE = re.compile(r"^\[MISSION\]\s+t=\s*[\d.]+s\s+phase=(\w+)", re.M)


class LoadLimit(TimeoutError):
    """The runner's limit for loading (until both games wrote NETWORK)."""


class PlayLimit(TimeoutError):
    """The runner's limit for play, counted from the end of loading."""


def uses_limits(args):
    """The two limits (loading, play) hold for --mission, --sweep and --play; every other mode keeps --timeout as one limit."""
    return bool(getattr(args, "mission", None)) and not getattr(args, "complete_mission", False)


def load_phase(peer):
    """The last load phase a game logged ([MISSION] lines only; [TIME] and [LOAD_PUMP v1] lines carry phase= too)."""
    found = PHASE_LINE.findall(text(peer / "stdout.log"))
    return found[-1] if found else "none"


def stop_lines(peers):
    return [line.strip() for peer in peers for name in ("session.trace", "stdout.log", "launcher.log")
            for line in text(peer / name).splitlines() if line.lstrip().startswith("STOP ")]


def runner_cutoff(result, peers, cut_wall):
    """Why a pair the runner itself stopped at its loading or play limit is NOT RUN, or None (then it stays FAIL).
    Loading: both games still running, no STOP line, and not both at mission_ready (loaded, but never connected).
    Play: the pair was still stepping within 10 s of the limit and nothing else failed (a differing step, a STOP line, a wrong
    mission or build, a hang)."""
    error = result.get("runner_error") or ""
    if error.startswith("LoadLimit:"):
        phases = [load_phase(peer) for peer in peers]
        # A wrong build is a FAIL even at the limit; the mission IDENTITY line may not exist yet, so only the build is judged here.
        if (not all(result.get("cleanup_kill") or [False]) or stop_lines(peers) or set(phases) == {"mission_ready"}
                or build_errors(result.get("build") or [None, None])):
            return None
        return f"loading limit reached, last phase host {phases[0]} client {phases[1]}"
    if not error.startswith("PlayLimit:") or result.get("first_failure") != f"runner: {error}" or result.get("run_errors"):
        return None
    walls = [w for w in result.get("last_tick_wall") or [] if w is not None]
    if not walls or max(walls) < cut_wall - 10 or min(result.get("ticks_reached") or [0]) >= result.get("requested_ticks", 0):   # all steps done and a hang at exit is a FAIL
        return None
    load = result.get("rendezvous_seconds")
    return (f"play limit reached at {result.get('equal_ticks', 0)} equal steps, still stepping"
            + (f", loading took {load:.0f} s" if load is not None else ""))


def end_race(peers, codes, cleanup):
    """One game left with 0, the other with 3 after exactly "STOP MP peer disconnected", neither stopped by the runner (brief 219)."""
    if sorted(-1 if c is None else c for c in codes) != [0, 3] or any(cleanup):
        return False
    return any(line.strip() == "STOP MP peer disconnected" for line in text(peers[codes.index(3)] / "session.trace").splitlines())


def combat_counts(peer, upto):
    """Shots and damage per side from the B rows (side = column 2); rows with damage 0 are not counted."""
    out = [dict(shots=0, damage=0.0), dict(shots=0, damage=0.0)]
    for row in map(str.split, text(peer / "session.trace").splitlines()):
        if len(row) > 6 and row[0] == "B" and row[1].isdigit() and int(row[1]) <= upto and row[2] in ("0", "1"):
            side = out[int(row[2])]
            if row[3] == "fire":
                side["shots"] += 1
            elif row[3] == "damage" and float(row[6]) > 0:
                side["damage"] += float(row[6])
    return out


def columns(result, peers, asked, codes):
    """The three separate columns of a row: steps equal, combat seen, clean end."""
    counts = combat_counts(peers[0], min(result["ticks_reached"] or [0]))
    end = ("end race (219)" if result.get("end_race") else "clean" if list(codes) == [0, 0]
           else f"no: exit codes {list(codes)}")
    return dict(steps_equal=f"{result['equal_ticks']} of {asked}", combat_seen=any(side["shots"] for side in counts),
                shots=[side["shots"] for side in counts], damage=[round(side["damage"], 1) for side in counts], clean_end=end)


PLAY_UNITS, PLAY_FAR, PLAY_REPEAT = 300.0, 1000.0, 900
UNIT_HEAD = re.compile(r"UNIT (\d+) (\d+) part=(\d+) kind=\w+ owner=(\d) usable=(\d) pos=(-?[\d.]+),(-?[\d.]+)$")
SIMID_BITS = re.compile(r"\[SIMID bits\] simframe=(\d+) id=(\d+) team=(\d+) px=([0-9a-f]{8}) py=([0-9a-f]{8})")


def hex_float(bits):
    return struct.unpack(">f", bytes.fromhex(bits))[0]


def play_plan(trace_text, stdout_text, ticks):
    """Orders and cameras for --play from what the game itself wrote before the start: the UNIT rows of step 1 (roster index, part,
    owner, position) and the [SIMID bits] rows of a probe pair (every unit's id, team, position; the floats are hex bits). Each side
    sends its usable units at enemies (team 1) that stand at least PLAY_FAR units from its centre: a move at step 40, a hunt at step 60
    and again every PLAY_REPEAT steps at the next enemy; the second side starts at a different enemy. None when a side has no usable
    unit or no such enemy exists. Rows are sorted by step."""
    units = [m.groups() for m in map(UNIT_HEAD.match, trace_text.splitlines()) if m and m.group(1) == "1"]
    own = {int(u[2]) for u in units}
    first = {}
    for m in SIMID_BITS.finditer(stdout_text):
        first.setdefault(int(m.group(2)), (int(m.group(3)), hex_float(m.group(4)), hex_float(m.group(5))))
    orders, cameras, firsts = [], [], []
    for side in (0, 1):
        mine = [(int(u[1]), float(u[5]), float(u[6])) for u in units if int(u[3]) == side and u[4] == "1"]
        if not mine:
            return None
        cx, cy = sum(m[1] for m in mine) / len(mine), sum(m[2] for m in mine) / len(mine)
        near = sorted((math.dist((x, y), (cx, cy)), pid, x, y) for pid, (team, x, y) in first.items() if team == 1 and pid not in own)
        near = [e for e in near if e[0] >= PLAY_FAR]
        if not near:
            return None
        shift = 1 if firsts and len(near) > 1 and near[0][1] == firsts[0] else 0   # the two sides never start at one enemy
        near = near[shift:] + near[:shift]
        firsts.append(near[0][1])
        rows = []
        for j, (index, _, _) in enumerate(mine):
            rows.append((40 + 2 * j, f"{40 + 2 * j} {index} move {near[0][2]:.1f} {near[0][3]:.1f}"))
            for k, tick in enumerate(range(60, ticks, PLAY_REPEAT)):
                rows.append((tick + 2 * j, f"{tick + 2 * j} {index} hunt {near[k % len(near)][1]}"))
        orders.append("".join(line + "\n" for _, line in sorted(rows, key=lambda r: r[0])))
        cameras.append(f"{cx:.0f},{cy:.0f},0,60,1200@30" if side == 0 else f"{near[0][2]:.0f},{near[0][3]:.0f},90,50,1200@30")
    return dict(orders=orders, cameras=cameras, first_targets=firsts)


def play_report(peers, upto):
    """Per side: shots, damage, orders sent / skipped / refused and, for each unit usable at step 1, the farthest distance from its start
    (UNIT rows) and whether it still lives (usable in its last row). errors: C, R or B rows that differ between the sides."""
    traces = [text(peer / "session.trace").splitlines() for peer in peers]
    errors = [f"{name} rows differ between the sides" for name, key in (("combat", "B "), ("refused-order", "R "), ("order", "C "))
              if [l for l in traces[0] if l.startswith(key) and int(l.split()[1]) <= upto]
              != [l for l in traces[1] if l.startswith(key) and int(l.split()[1]) <= upto]]
    rows = [m.groups() for m in map(UNIT_HEAD.match, traces[0]) if m and int(m.group(1)) <= upto]
    counts = combat_counts(peers[0], upto)
    sides = []
    for slot in (0, 1):
        units = {}
        for tick, _, part, owner, usable, x, y in rows:
            if int(owner) != slot:
                continue
            unit = units.setdefault(int(part), dict(start=(float(x), float(y)) if tick == "1" and usable == "1" else None, far=0.0, alive=False))
            if unit["start"]:
                unit["far"] = max(unit["far"], math.dist(unit["start"], (float(x), float(y))))
                unit["alive"] = usable == "1"
        mine = traces[slot]
        sides.append(dict(shots=counts[slot]["shots"], damage=round(counts[slot]["damage"], 1),
                          units={p: dict(far=round(u["far"], 1), alive=u["alive"]) for p, u in units.items() if u["start"]},
                          sent=sum(1 for l in mine if l.startswith("C ") and len(l.split()) > 2
                                   and int.from_bytes(bytes.fromhex(l.split()[2])[8:12], "little") == 100 + slot),
                          skipped=sum(1 for l in mine if l.startswith("HUNT_SKIP ")),
                          refused=sum(1 for l in mine if l.startswith("R ") and l.split()[2] == str(100 + slot))))
    return dict(sides=sides, errors=errors)


def play_label(report):
    """PLAYED when both sides fired and did damage and every living unit covered PLAY_UNITS (a side without a living unit needs one that
    did before it died); IN STEP ONLY, with the causes, otherwise. The caller leaves the label empty for a run that lost step."""
    causes = []
    for slot, side in enumerate(report["sides"]):
        if not side["units"]:
            causes.append(f"side {slot}: not measured, no unit rows")
            continue
        if not (side["shots"] and side["damage"]):
            causes.append(f"side {slot}: shots {side['shots']}, damage {side['damage']}")
        alive = [u for u in side["units"].values() if u["alive"]]
        if not any(u["far"] >= PLAY_UNITS for u in side["units"].values()) or any(u["far"] < PLAY_UNITS for u in alive):
            causes.append(f"side {slot}: farthest " + ",".join(str(u["far"]) for u in side["units"].values()))
    return dict(label="PLAYED" if not causes else "IN STEP ONLY", causes=causes)


def run_play(args):
    """--play: a 64-step probe pair without orders gives the units and enemies, then the real pair gets orders and cameras from them.
    A probe that is not PASS is returned as it is, and no unit rows or no enemy is NOT RUN: no second pair starts."""
    probe = copy.copy(args)
    probe.play, probe.ticks, probe.detail, probe.out, probe.orders = False, 64, True, args.out / "probe", "none"   # no orders: the probe only reads rows
    args.out.mkdir(parents=True, exist_ok=True)
    found = run_pair(probe)
    if found["result"] not in ("PASS", "END RACE"):   # 64 steps can end in the end race of brief 219
        return found
    host = probe.out / "session" / "host"
    plan = play_plan(text(host / "session.trace"), text(host / "stdout.log"), args.ticks)
    if plan is None:
        return dict(found, result="NOT RUN", not_run="no usable unit on a side, or no enemy 1000 units away, in the probe rows; no pair started")
    (args.out / "play-plan.json").write_text(json.dumps(plan, indent=2) + "\n", encoding="utf-8")
    one = copy.copy(args)
    one.out, one.play_orders, one.cameras = args.out / "play", plan["orders"], plan["cameras"]
    return dict(run_pair(one), probe=str(probe.out), plan=plan)


def sweep_row(mission, result=None, reason=None, seconds=0.0):
    """One table row; a row without a game run, or one the runner cut off, says NOT RUN and why, never PASS or FAIL."""
    row = dict(mission=mission, orders="own", seconds=round(seconds, 1))
    if result is None or result["result"] == "NOT RUN":
        return dict(row, result="NOT RUN", steps_equal=None if result is None else result.get("equal_ticks"), first_diff=None,
                    exit_codes=None if result is None else result.get("peer_exit_codes"), first_error=reason or result.get("not_run"),
                    build=None if result is None else result.get("build"), combat=None, clean_end=None)
    diff = None if result["first_divergent_tick"] is None else f"{result['first_divergent_tick']} {result['first_divergent_field']}"
    cols = result.get("columns") or {}
    row = dict(row, orders=result.get("orders", "own"), result=result["result"], steps_equal=result["equal_ticks"],
               steps_reached=result["ticks_reached"], first_diff=diff, exit_codes=result["peer_exit_codes"],
               first_error=result.get("first_failure") if result["result"] not in ("PASS", "END RACE") else None, build=result.get("build"),
               combat=cols.get("shots"), clean_end=cols.get("clean_end"))
    if row["result"] == "PASS" and (row["steps_equal"] or 0) < SWEEP_TICKS:
        row.update(result="FAIL", first_error=f"only {row['steps_equal']} equal steps, {SWEEP_TICKS} required")
    return row


def sweep_table(rows):
    lines = ["| mission | result | orders | build | steps equal | combat seen (shots per side) | clean end | first differing step, field | exit codes | first failure | seconds |",
             "|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        build = ",".join(sorted({b[0] + ("+dirty" if b[1] else "") for b in r.get("build") or [] if b})) or "-"
        error = (r["first_error"] or "").replace("|", "/").replace("\n", " ")[:200]
        lines.append(f"| {r['mission']} | {r['result']} | {r['orders']} | {build} | {r['steps_equal']} | {r.get('combat') or '-'} | {r.get('clean_end') or '-'} | {r['first_diff'] or '-'} | "
                     f"{r['exit_codes']} | {error} | {r['seconds']} |")
    lines.append("")
    lines.append(f"PASS: both peers started this mission (IDENTITY rows) and kept {SWEEP_TICKS} equal steps, each side moved a unit of its own and was refused one foreign order. "
                 "NOT RUN: no game, or the runner's loading or play limit ended a pair that was still stepping. "
                 "END RACE: all asked steps equal, one game left with 0 and the other with 3 after MP peer disconnected (brief 219); not a PASS.")
    return "\n".join(lines) + "\n"


def write_sweep(out, rows):
    (out / "sweep.json").write_text(json.dumps(rows, indent=2) + "\n", encoding="utf-8")
    (out / "sweep.md").write_text(sweep_table(rows), encoding="utf-8")


def sweep_out_used(out):
    """An --out that already holds a sweep: its rows would be overwritten and every pair folder refused."""
    return (out / "sweep.json").exists() or any(out.glob("mc2_[0-9][0-9]"))


def run_sweep(args):
    """All 24 stock missions without orders, one pair at a time: SWEEP_TICKS steps, the loading and play limits each. Goes on after a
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
            one.mission, one.ticks, one.out = mission, SWEEP_TICKS, out / mission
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
                    rows.append(sweep_row(mission, result, seconds=time.monotonic() - started))
        write_sweep(out, rows)
        print(f"{mission}: {rows[-1]['result']}", flush=True)
        if stop_sweep:
            break
    print(sweep_table(rows), flush=True)
    return rows


SWEEP_TICKS = 1800


def refuse(message):
    """A refused option set: the message on stderr and exit code 2, never the code 1 of a pair that failed."""
    print(message, file=sys.stderr)
    raise SystemExit(2)


def mission_options(argv):
    """Pull --mission / --sweep / --sweep-seconds out of argv: the shared parser (run_mp_loopback_proof) is not edited."""
    ap = argparse.ArgumentParser(add_help=False, allow_abbrev=False)
    ap.add_argument("--mission", help="stock mission mc2_01..mc2_24 for both peers, no orders unless --host-orders and --client-orders")
    ap.add_argument("--sweep", action="store_true", help="every stock mission without orders, one pair at a time, 1800 steps, "
                                                         "--load-seconds and --play-seconds each (--ticks and --timeout are not used)")
    ap.add_argument("--play", action="store_true", help="with --mission: both sides fight, 3600 steps; the row says PLAYED or IN STEP ONLY")
    ap.add_argument("--load-seconds", type=int, default=LOAD_SECONDS, help="limit for loading, until both games wrote NETWORK; over it is NOT RUN (with --mission, --sweep and --play the two limits replace --timeout)")
    ap.add_argument("--play-seconds", type=int, default=PLAY_SECONDS, help="limit for play after loading; over it while stepping is NOT RUN")
    own, rest = ap.parse_known_args(sys.argv[1:] if argv is None else argv)
    return own, rest


def mission_refusal(args):
    """Why this option set is refused for --mission / --sweep, or None."""
    if args.mission is not None and not re.fullmatch(r"mc2_(0[1-9]|1[0-9]|2[0-4])", args.mission):
        return f"--mission must be mc2_01..mc2_24, got {args.mission!r}"
    if not all(1 <= v <= 86400 for v in (args.load_seconds, args.play_seconds)):
        return f"--load-seconds and --play-seconds must be 1..86400, got {args.load_seconds} and {args.play_seconds}"
    if args.play:
        if not args.mission or args.sweep:
            return "--play needs one --mission and is not a --sweep"
        if (args.complete_mission or args.combat or args.lobby or args.kill_peer or args.stall_ms or args.win_after_sec or args.compare_only
                or args.host_orders or args.client_orders or args.orders_plan or args.mission_fit or args.loss or args.latency or args.jitter):
            return "--play makes its own orders: no complete-mission, combat, lobby, fault injection, win-after-sec, compare-only, order files or plan"
    if args.lobby and (args.sweep or (args.mission or "mc2_01") != "mc2_01"):
        return "--lobby always starts mc2_01 (main menu code): do not combine with --sweep or another --mission"
    if args.sweep:
        if args.mission:
            return "--sweep runs every mission; do not combine with --mission"
        if args.win_after_sec:
            return "--sweep needs 1800 real steps per mission; do not combine with --win-after-sec"
        if (args.complete_mission or args.lobby or args.kill_peer or args.stall_ms or args.combat or args.compare_only
                or args.loss or args.latency or args.jitter):
            return "--sweep runs plain headless pairs (no complete-mission, lobby, fault injection, combat or compare-only)"
        if args.host_orders or args.client_orders or args.orders_plan or args.mission_fit:
            return "--sweep sends no orders: one mission's order files or plan do not fit the other 23"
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
    args.mission, args.sweep, args.play = own.mission, own.sweep, own.play
    args.load_seconds, args.play_seconds = own.load_seconds, own.play_seconds
    if args.play:
        args.ticks = PLAY_TICKS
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
        if args.orders in ("own", "file") and not args.complete_mission:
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
        result.update(result="FAIL" if result["errors"] else result["result"],   # evaluate_run's END RACE stays
                      first_failing_line=next(iter(result["errors"]), None))
        (args.out / "verdict.reeval.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    elif args.sweep:
        rows = run_sweep(args)
        return 1 if any(row["result"] == "FAIL" for row in rows) else 0 if all(row["result"] == "PASS" for row in rows) else 4
    else:
        result = run_play(args) if args.play else run_pair(args)
        if args.play:
            print(f"label={(result.get('play') and result.get('label') or {}).get('label')} columns={result.get('columns')}", flush=True)
    return {"PASS": 0, "FAIL": 1}.get(result["result"], 4)   # NOT RUN and END RACE are neither a pass nor a failure: exit code 4


if __name__ == "__main__":
    raise SystemExit(main())

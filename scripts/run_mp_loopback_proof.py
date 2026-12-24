#!/usr/bin/env python3
"""Off-screen ENet co-op proof. Trigger: code/net/, tactical_order_queue.*, mission_update.cpp.

Both peers are headless by default; --render host/client/both adds off-screen
Vulkan captures under the existing GPU lease. Never requires the visible desktop.
"""
from __future__ import annotations
import argparse
import base64
import html
import json
import hashlib
import heapq
import ipaddress
import random
import select
import socket
from contextlib import ExitStack
import os
from pathlib import Path
import subprocess
import sys
import time

from smoke_lib import host_lease, nofocus, deploy_lease
from smoke_lib.runner import FORCED_ENV, SOFT_ENV, POPPED_ENV, QUIET_TAG_DEFAULTS, unregistered_ambient


COMPLETE_TICK_CAP = 108000  # 1 h at 30 Hz: a failure limit for --complete-mission, never a target
COMPLETE_TIMEOUT = 5400


def read_trace(path: Path) -> tuple[dict[int, tuple[str, ...]], list[str]]:
    hashes, orders = {}, []
    for line in path.read_text(encoding="utf-8").splitlines():
        fields = line.split()
        if fields and fields[0] == "H":
            if len(fields) != 7 or int(fields[1]) != len(hashes) + 1:
                raise ValueError(f"missing, duplicated or malformed hash: {line}")
            hashes[int(fields[1])] = tuple(fields[2:])
        elif fields and fields[0] in ("C", "R"):
            orders.append(line)
    return hashes, orders


def compare_traces(host: Path, client: Path, ticks: int, forced: int = 0, combat: bool = False,
                   max_extra: int = 2, require_commands: bool = True, roster: int = 0, strict_end: bool = False) -> dict:
    # 219: a pair that wrote its end (T rows) must agree on it exactly; the two extra steps below are for runs cut off by --ticks.
    # run_mp_pair_linux.py judges its T rows itself (evaluate(strict=...)).
    if strict_end and any(_terminal_rows(peer / "session.trace") for peer in (host, client)):
        if errors := strict_terminal_errors((host, client)):
            raise ValueError("; ".join(errors))
    a, commands_a = read_trace(host / "session.trace")
    b, commands_b = read_trace(client / "session.trace")
    expected = forced or ticks
    extra = 0 if forced else max_extra
    if not expected <= len(a) <= expected + extra or not expected <= len(b) <= expected + extra:
        raise ValueError(f"incomplete evidence: host={len(a)} client={len(b)} required={expected}")
    common = min(len(a), len(b))
    different = [tick for tick in range(1, common + 1) if a[tick] != b[tick]]
    if different != ([forced] if forced else []):
        raise ValueError(f"first divergent tick: {different[:1]}; expected {forced or 'none'}")
    commands_a = [line for line in commands_a if int(line.split()[1]) <= common]
    commands_b = [line for line in commands_b if int(line.split()[1]) <= common]
    if commands_a != commands_b or (require_commands and not commands_a):
        raise ValueError("peer command traces differ or no scripted orders were applied")
    for peer in (host, client):
        text = (peer / "session.trace").read_text(encoding="utf-8", errors="replace")
        marker = f"[MP_DESYNC] tick={forced} "
        if (forced and marker not in text) or (not forced and "[MP_DESYNC]" in text):
            raise ValueError(f"unexpected/missing desync verdict in {peer}")
    if roster:
        for slot, peer in enumerate((host, client)):
            marker = f"OWNERSHIP slot={slot} mover={0 if slot else roster // 2} rejected"
            if marker not in (peer / "session.trace").read_text(encoding="utf-8", errors="replace"):
                raise ValueError(f"missing ownership reject row in {peer}: {marker}")
    if roster:
        for slot, peer in enumerate((host, client)):
            text = (peer / "session.trace").read_text(encoding="utf-8", errors="replace")
            if f"GROUP slot={slot} group={slot} move" not in text:
                raise ValueError(f"missing group order row in {peer}")
    rng_states = len({a[tick][-1] for tick in range(1, expected + 1)})
    evidence = []
    if combat:
        for peer in (host, client):
            rows = [line.split() for line in (peer / "session.trace").read_text().splitlines() if line.startswith("B ")]
            counts = {f"{slot}:{event}": sum(int(r[1]) <= common and r[2] == str(slot) and r[3] == event
                      and (event == "fire" or float(r[6]) > 0) for r in rows)
                      for slot in (0, 1) for event in ("fire", "damage")}
            if not all(counts.values()):
                raise ValueError(f"combat requires firing and damage from both owned groups: {counts}")
            evidence.append(counts)
    return {"ticks": expected, "equal_ticks": common - bool(forced), "rng_states": rng_states,
            "combat": evidence, "uncompared_tail_ticks": [len(a) - common, len(b) - common],
            "commands": len(commands_a), "roster": roster, "first_divergent_tick": forced or None}


def trace_name(match: int) -> str:
    """The trace of a peer's n-th lobby match in one folder (code/net/runtime.cpp beginMission)."""
    return "session.trace" if match == 1 else f"session-{match}.trace"


def _trace_lines(path: Path) -> list[str]:
    return path.read_text(encoding="utf-8", errors="replace").splitlines() if path.exists() else []


def _terminal_rows(path: Path) -> list[str]:
    return [line for line in _trace_lines(path) if line.split()[:1] == ["T"]]


def strict_terminal_errors(peers, match: int = 1) -> list[str]:
    """As run_mp_pair_linux.strict_terminal_errors: equal H and C rows 1..T, one identical T row at the last H step, no H row after
    it, and no stop. A pair whose faster game cut the slower one off, or that ended on different steps or outcomes, fails here."""
    paths = [peer / trace_name(match) for peer in peers]
    lines = [_trace_lines(path) for path in paths]
    hashes = [[line for line in rows if line.startswith("H ")] for rows in lines]
    commands = [[line for line in rows if line.startswith("C ")] for rows in lines]
    terminals = [[(i, line.split()) for i, line in enumerate(rows) if line.split()[:1] == ["T"]] for rows in lines]
    errors = []
    if not hashes[0] or hashes[0] != hashes[1]:
        errors.append(f"strict: H rows differ, are empty or of unequal length ({len(hashes[0])} vs {len(hashes[1])})")
    if commands[0] != commands[1]:
        errors.append("strict: C rows differ")
    for peer, found, rows, hs in zip(peers, terminals, lines, hashes):
        if len(found) != 1:
            errors.append(f"strict: {peer.name}: {len(found)} terminal rows, need exactly 1")
            continue
        index, fields = found[0]
        last = int(hs[-1].split()[1]) if hs else 0
        if len(fields) != 3 or not fields[1].isdigit() or int(fields[1]) != last or fields[2] not in ("Won", "Lost", "Draw"):
            errors.append(f"strict: {peer.name}: terminal row {' '.join(fields)!r} not at last H step {last} with an outcome")
        if any(line.startswith("H ") for line in rows[index + 1:]):
            errors.append(f"strict: {peer.name}: H rows after the terminal row")
        if stops := [line for line in rows if line.startswith(("STOP ", "[MP_DESYNC]"))]:
            errors.append(f"strict: {peer.name}: {stops[0]}")
    if all(len(found) == 1 for found in terminals) and terminals[0][0][1][1:] != terminals[1][0][1][1:]:
        errors.append("strict: terminal step or outcome differs between peers")
    return errors


OUTCOMES = {"win": "Won", "loss": "Lost", "draw": "Draw"}


def compare_endings(peers, args) -> dict:
    """Every match of a --end-outcome run: strict end rows, the scripted end at the asked step on both games (a natural end
    with the same outcome proves nothing), the slowed client's delay row, and H rows equal to a main run up to that step."""
    endings = []
    for match in range(1, args.matches + 1):
        if errors := strict_terminal_errors(peers, match):
            raise ValueError(f"match {match}: " + "; ".join(errors))
        terminal = _terminal_rows(peers[0] / trace_name(match))[0].split()
        want = OUTCOMES[args.end_outcome]
        if terminal[2] != want or int(terminal[1]) != args.end_step + 1:
            raise ValueError(f"match {match}: ended {terminal[1:]}, asked for {want} at step {args.end_step + 1}")
        for peer in peers:
            requests = [line for line in _trace_lines(peer / trace_name(match)) if line.startswith("END_REQUEST ")]
            if requests != [f"END_REQUEST after={args.end_step} outcome={want}"]:
                raise ValueError(f"match {match}: {peer.name}: the scripted end did not run at step {args.end_step}: {requests}")
        if args.delay_ms and f"DELAY after={args.delay_from} ms={args.delay_ms}" not in _trace_lines(peers[1] / trace_name(match)):
            raise ValueError(f"match {match}: the client's {args.delay_ms} ms delay from step {args.delay_from} did not run")
        if args.baseline:
            # The main run has no end row: its H rows up to the asked step are the same orders' (the forced end acts after it).
            for peer in peers:
                expected = read_trace(args.baseline / peer.name / "session.trace")[0]
                actual = read_trace(peer / trace_name(match))[0]
                if len(expected) < args.end_step or any(expected[t] != actual[t] for t in range(1, args.end_step + 1)):
                    raise ValueError(f"match {match}: {peer.name}: H rows differ from the baseline run up to step {args.end_step}")
        endings.append(dict(match=match, tick=int(terminal[1]), outcome=terminal[2]))
    return dict(endings=endings)


def folder_hash(folder: Path) -> str:
    """One hash over the names and bytes of every file in a save folder (empty or missing: the hash of nothing)."""
    digest = hashlib.sha256()
    for path in sorted(folder.rglob("*")) if folder.exists() else ():
        if path.is_file():
            digest.update(path.relative_to(folder).as_posix().encode() + b"\0")
            digest.update(hashlib.sha256(path.read_bytes()).digest())
    return digest.hexdigest()


def _rows(peer: Path, tag: str) -> list[dict]:
    """The `[TAG] key=value ...` rows of a peer's stderr.log, in order."""
    rows = []
    for line in _trace_lines(peer / "stderr.log"):
        if line.startswith(tag + " "):
            rows.append(dict(word.split("=", 1) for word in line[len(tag) + 1:].split() if "=" in word))
    return rows


def lobby_end_errors(peers, endings) -> list[str]:
    """A lobby match end: the result page showed the trace's end, the menu came back, and the loaded campaign (C-Bills, resource
    points, force, inventory, price tables) at the menu equals the one at the lobby, on both games."""
    errors = []
    want = [(str(end["tick"]), end["outcome"]) for end in endings]
    for peer in peers:
        results = [(row.get("tick"), row.get("outcome")) for row in _rows(peer, "[MP_RESULT]")]
        menus = [row.get("tick") for row in _rows(peer, "[MP_MENU]")]
        if results != want or menus != [tick for tick, _ in want]:
            errors.append(f"{peer.name}: result pages {results} and menus {menus} do not match the ends {want}")
        campaign = _rows(peer, "[MP_CAMPAIGN]")
        stages = [row.get("stage") for row in campaign]
        if stages != ["lobby", "menu"] * len(endings):
            errors.append(f"{peer.name}: campaign rows {stages}, need lobby then menu for every match")
        for before, after in zip(campaign[::2], campaign[1::2]):
            if before.get("ready") != "1":
                errors.append(f"{peer.name}: the mech and price tables were not complete when the lobby opened (the host's files would build them): {before}")
            if {k: v for k, v in before.items() if k not in ("stage", "ready")} != {k: v for k, v in after.items() if k not in ("stage", "ready")}:
                errors.append(f"{peer.name}: the match changed the loaded campaign: {before} -> {after}")
    return errors


def missing_end_captures(peers, matches: int) -> list[str]:
    """The result page and the menu after it, by name, for every match and game (any other picture is from inside the mission)."""
    return [f"{peer.name}/{stage}-{match}" for peer in peers for match in range(1, matches + 1) for stage in ("result", "menu")
            if not any((peer / f"{stage}-{match}.{extension}").is_file() for extension in ("png", "tga"))]


HOOK_GATE = "MC2_MP_WATCH_HOOK"
HOOK_ECHO_TICKS = 60  # code/mp_watch_hook.h kEchoTicks


def hook_tags(env: dict, root: Path) -> None:
    """242: a run with the test-only watch hook turns on its print tag, so the receipt below can be read, and records the spec in the
    peer folder (watch_hook.spec), so a later --compare-only judges the receipt whatever its own environment holds."""
    if env.get(HOOK_GATE):
        tags = env.get("MC2_DIAG_TAGS") or QUIET_TAG_DEFAULTS
        if "MP_WATCH_HOOK" not in tags.split(","):
            env["MC2_DIAG_TAGS"] = tags + ",MP_WATCH_HOOK"
        root.mkdir(parents=True, exist_ok=True)
        (root / "watch_hook.spec").write_text(env[HOOK_GATE], encoding="utf-8")


def _recorded_specs(peers) -> list[tuple[str, str, str]]:
    """(peer, source, spec) for every hook spec a peer folder recorded: watch_hook.spec and the game's own [CONFIG v1] line."""
    marker = f"[CONFIG v1] name={HOOK_GATE} kind=string value=\""
    recorded = []
    for peer in peers:
        if (peer / "watch_hook.spec").exists():
            recorded.append((peer.name, "watch_hook.spec", (peer / "watch_hook.spec").read_text(encoding="utf-8").strip()))
        recorded += [(peer.name, "CONFIG line", line.split(marker, 1)[1].split('"', 1)[0])
                     for line in _peer_logs(peer).splitlines() if marker in line]
    return [row for row in recorded if row[2]]


def hook_spec(peers) -> str | None:
    """The hook spec a run was made with: the first one a peer folder recorded, else the current environment's. hook_receipt_errors
    fails a run whose recorded specs disagree."""
    return next((spec for _, _, spec in _recorded_specs(peers)), None) or os.environ.get(HOOK_GATE) or None


def _hook_fields(spec: str):
    """"<slot>:<mode>[:<tick>[:<part>]]" -> (slot, mode, tick, part) with the engine's defaults (code/mp_watch_hook.h), or None."""
    fields = spec.strip().split(":")
    try:
        if not 2 <= len(fields) <= 4:
            return None
        return int(fields[0]), fields[1], int(fields[2]) if len(fields) > 2 else 300, int(fields[3]) if len(fields) > 3 else 0
    except ValueError:
        return None


def _hook_row(line: str) -> dict:
    return dict(token.split("=", 1) for token in line.split("[MP_WATCH_HOOK v1]", 1)[1].split() if "=" in token)


def _peer_logs(peer: Path) -> str:
    return "\n".join((peer / name).read_text(encoding="utf-8", errors="replace") for name in
                     ("stderr.log", "launcher.log", "launcher.err.log", "stdout.log") if (peer / name).exists())


def hook_receipt_errors(peers, spec: str) -> tuple[list[str], dict]:
    """242: a run with MC2_MP_WATCH_HOOK passes only if the hook acted. The acting game printed its receipt (attack: at least one
    admitted order), both games printed the echo at least 60 steps after the hook step with the same next free watch number (the run
    did not end first: wall clock, --win-after-sec, a stop), no agreed order from the hook step on was refused in either game, and no
    player order was refused at the queue (those lines carry no step; in a headless pair only the hook gives player orders)."""
    fields = _hook_fields(spec)
    if not fields:
        return [f"{HOOK_GATE}={spec!r}: cannot read the spec"], {}
    slot, mode, tick, part = fields
    if slot not in (0, 1) or mode not in ("point", "attack") or tick < 0 or part < 0:
        return [f"{HOOK_GATE}={spec!r}: slot or mode the hook can never act on"], {}
    errors, receipt = [], dict(spec=spec, acted=None, echo=[], refused=[], pick=None)
    # Both games and every record of the run name the same hook: a receipt is only proof of the spec that was judged.
    errors += [f"{name}: its {source} names {HOOK_GATE}={other!r}, not {spec!r}" for name, source, other in _recorded_specs(peers)
               if _hook_fields(other) != fields]
    logs = [_peer_logs(peer) for peer in peers]
    # The hook step: both games print it with their own spec and pick. It must be this spec's slot, mode and step, and the pick its part.
    picks = []
    for peer, log in zip(peers, logs):
        row = next((_hook_row(line) for line in log.splitlines() if "[MP_WATCH_HOOK v1] slot=" in line), None)
        if not row or row.get("slot") != str(slot) or row.get("mode") != mode or not row.get("tick", "").isdigit() \
                or not tick <= int(row["tick"]) < tick + HOOK_ECHO_TICKS or (part and row.get("pick") != str(part)):
            errors.append(f"{peer.name}: the watch hook step does not match {spec!r}: {row}")
        picks.append(row.get("pick") if row else None)
    receipt["pick"] = picks[slot]
    acted = [line for line in logs[slot].splitlines() if f"[MP_WATCH_HOOK v1] acted slot={slot} mode={mode} " in line]
    orders = int(acted[0].rsplit("orders=", 1)[1].split()[0]) if acted else 0
    receipt["acted"] = acted[0] if acted else None
    if not acted or (mode == "attack" and orders < 1):
        errors.append(f"{peers[slot].name}: the watch hook never acted (no '[MP_WATCH_HOOK v1] acted' receipt with an admitted order)")
    targets = [_hook_row(line).get("part" if mode == "point" else "target_part") for line in logs[slot].splitlines()
               if f"[MP_WATCH_HOOK v1] {mode} part=" in line]
    if acted and (not targets or any(target != picks[slot] for target in targets)):
        errors.append(f"{peers[slot].name}: the watch hook acted on {targets}, not its pick {picks[slot]}")
    for peer, log in zip(peers, logs):
        echo = next((line for line in log.splitlines() if "[MP_WATCH_HOOK v1] local=" in line), None)
        echo_tick = int(echo.split("tick=", 1)[1].split()[0]) if echo else -1
        receipt["echo"].append(int(echo.split("next_wid=", 1)[1].split()[0]) if echo else None)
        if echo_tick < tick + HOOK_ECHO_TICKS:
            errors.append(f"{peer.name}: the run ended before the watch hook echo (step {tick + HOOK_ECHO_TICKS})")
        rejected = [line for line in log.splitlines() if "[ORDER_INGRESS v1] player_rejected" in line]
        trace = peer / "session.trace"
        for line in trace.read_text(encoding="utf-8", errors="replace").splitlines() if trace.exists() else ():
            row = line.split()
            if len(row) > 1 and row[0] == "R" and row[1].isdigit() and int(row[1]) >= tick:
                rejected.append(line)
        receipt["refused"] += [f"{peer.name}: {line}" for line in rejected]
    if None not in receipt["echo"] and len(set(receipt["echo"])) > 1:
        errors.append(f"next free watch number differs after the hook: {receipt['echo']}")
    if receipt["refused"]:
        errors.append(f"an order from the watch hook step on was refused: {receipt['refused'][0]}")
    return errors, receipt


def fixture_orders(slot: int, ticks: int, forced: int, combat: bool = False, roster: int = 0) -> list[str]:
    script = ["0 0 delay 1"] if slot else []
    if roster:
        # Co-op two lances (moverOwner halves): host owns units [0, n/2), client the rest. Each side orders its own
        # half and one unit of the other half is rejected.
        half = roster // 2
        script.append(f"0 {0 if slot else half} reject")
        for tick in range(0, ticks - 4, 300):
            # GAMEPLAY-05.3 s3: each side commands its lance through its commander group (group number = slot).
            script.append(f"{tick} {slot} gmove {2400 + (tick // 300 % 4) * 50} {-2000 - slot * 400}")
        if forced and slot:
            script.append(f"{forced} 0 desync")
        return script
    script.append(f"0 {1 - slot} reject")
    if combat:
        # Stock mc2_01 bandit mechs, identified by authored Part ID.
        script.extend(f"0 {mover} attack {704 + slot}" for mover in ((1, 2) if slot else (0,)))
        return script
    # Stay by the stock deployment, south of objective 0's airfield trigger.
    # The old positive-Y route walked all three mechs into the bandit force.
    for tick in range(0, ticks - 4, 300):
        for mover in ((1, 2) if slot else (0,)):
            x, y = (2800 + mover * 150, 1900) if combat else (2400 + (tick // 300 % 4) * 50, -2000 - mover * 100)
            script.append(f"{tick} {mover} move {x} {y}")
    if forced and slot:
        script.append(f"{forced} 0 desync")
    return script


# At the normal clock --duration counts from mission_ready, so the wait for the peer comes out of it (12-22: a laptop host
# took 23.5 s to rendezvous and the PC client stopped at step 8995 of 9000). Headroom for that wait:
RENDEZVOUS_HEADROOM_S = 60


def peer_start(install: str, directory: str, slot: int, port: int, ticks: int,
               timeout: int, rendered: bool, logs: ExitStack, address: str = "127.0.0.1", combat: bool = False,
               wall_clock: bool = False, lobby: bool = False, roster: int = 0):
    root = Path(directory)
    env = os.environ.copy()
    for key in unregistered_ambient(env):
        env.pop(key, None)
    env.update(FORCED_ENV)
    for key, value in SOFT_ENV.items():
        env.setdefault(key, value)
    for key in POPPED_ENV:
        env.pop(key, None)
    for key in ("MC2_COMMAND_REPLAY_PLAY", "MC2_COMMAND_REPLAY_RECORD"):
        env.pop(key, None)
    env.update(MC2_SMOKE_FIXED_TIMESTEP="1", MC2_SIM_IDENTITY_TRACE="1", MC2_FORCE_ALL_VISIBLE="0",
               MC2_DETERMINISTIC_RNG="1", MC2_RNG_SEED="12345",
               MC2_DIAGNOSTIC_TRACE_FILE=str(root / "diagnostic.jsonl"),
               MC2_SAVE_DIR=str(root / "saves"),
               MC2_CAMERA_PARK=("2450,-2100,0,60,1200@30" if slot == 0 else "2450,-2100,90,50,1200@30"))
    if wall_clock:
        # Presence gate: even the string "0" enables the virtual clock.
        env.pop("MC2_SMOKE_FIXED_TIMESTEP", None)
    if combat:
        env["MC2_CAMERA_PARK"] = "3000,1900,0,60,1700@30"
    if rendered:
        env.update(MC2_VISUAL_CAPTURE_FRAME=str(min(2400, ticks // 4)), MC2_VISUAL_CAPTURE_DIR=str(root))
    argv = [str(Path(install) / "mc2.exe"), "--mission", "mc2_01", "--profile", "tier1",
            "--duration", str(ticks // 30 + 10 + RENDEZVOUS_HEADROOM_S if wall_clock else timeout), "--ticks", str(ticks),
            "--host" if slot == 0 else "--join", f"{address}:{port}",
            "--mp-user-dir", str(root)]
    if roster:
        argv += ["--mp-roster", str(roster)]
    if not rendered:
        argv.append("--headless")
    if lobby:
        # Enter through the menu and real widgets; never pass --host/--join.
        option = argv.index("--host" if slot == 0 else "--join")
        del argv[option:option + 2]
        env.update(MC2_BOOT_TO_SCREEN="mainmenu", MC2_MENU_CANARY_SKIP_INTRO="1",
                   MC2_DIAG_TAGS="COOP_UI",
                   MC2_WIDTH="1920", MC2_HEIGHT="1080", MC2_INPUT_SCRIPT=str(root / "lobby.script"))
        # run_pair appends clicks at the real controls' reported hit regions.
        script = ["wait 180"]
        (root / "lobby.script").write_text("\n".join(script) + "\n", encoding="utf-8")
    hook_tags(env, root)
    log = logs.enter_context((root / "launcher.log").open("w", encoding="utf-8"))
    return nofocus.spawn(argv, env=env, cwd=install, stdout=log, stderr=subprocess.STDOUT)


STOP_ROW = "[MP_STOP v1] "


def since_stop(text: str) -> str:
    """The rows a game printed since it last came back to the menu from a match (all rows when it never did)."""
    return text[text.rfind(STOP_ROW):] if STOP_ROW in text else text


class LobbyDriver:
    """Advance real mouse scripts only as the menu exposes enabled controls.

    match_end (219): after the lobby of a match, wait for the result page row, take its picture, click Continue, wait for the
    menu row, take its picture; then the next match from the same processes reads only the rows after that menu row."""
    def __init__(self, peers, matches: int = 1, match_end: bool = False, dismiss=()):
        """dismiss: the slots whose game shows why the last match stopped (227); its OK comes first."""
        self.peers = peers
        self.matches, self.match_end, self.round = matches, match_end, 1
        self.offsets = [0, 0]
        self.ended = [dict(), dict()]   # per slot, for this round: result shot asked, continued, menu shot asked
        self.completed = [0, 0]
        self.save_hashes = [[], []]
        self.steps = [0, 0]
        self.listening = False
        self.actions = []
        self.names = [(["StopOK"] if slot in dismiss else []) + ["Multiplayer", "Host" if slot == 0 else "Join", "Ready"]
                      + (["Start"] if slot == 0 else []) for slot in (0, 1)]

    def menu_done(self) -> bool:
        return self.steps == [len(names) for names in self.names]

    @property
    def done(self) -> bool:
        return self.completed == [self.matches, self.matches]

    def _script(self, root: Path, text: str) -> None:
        with (root / "lobby.script").open("a", encoding="utf-8") as script:
            script.write(text)

    def _end(self, slot: int, root: Path, text: str) -> bool:
        state, n = self.ended[slot], self.round
        if "[MP_RESULT] " in text and "result" not in state:
            self._script(root, f"wait 30\nshot {root / f'result-{n}.tga'}\n")
            state["result"] = True
        elif "result" in state and "continue" not in state and (root / f"result-{n}.tga").exists():
            rows = [line for line in text.splitlines() if line.startswith("[COOP_UI] Continue ")]
            if not rows:
                return False
            x, y = map(float, rows[-1][len("[COOP_UI] Continue "):].split())
            if not (0 <= x <= 800 and 0 <= y <= 600):
                raise ValueError(f"invalid result page hit region: {rows[-1]}")
            self._script(root, f"click {x} {y}\nwait 30\n")
            self.actions.append(dict(slot=slot, control="Continue", x=x, y=y, match=n))
            state["continue"] = True
        elif "continue" in state and "menu" not in state and "[MP_MENU] " in text:
            self._script(root, f"wait 30\nshot {root / f'menu-{n}.tga'}\n")
            state["menu"] = True
        elif "menu" in state and self.completed[slot] < n and (root / f"menu-{n}.tga").exists():
            self.completed[slot] = n
            self.save_hashes[slot].append(folder_hash(root / "saves"))
        else:
            return False
        return True

    def pump(self) -> bool:
        """True when a script line was added (the run's still-limit starts again: menus and loads take no steps)."""
        acted = False
        if self.match_end and self.done:
            return acted
        for slot, root in enumerate(self.peers):
            path = root / "stderr.log"
            text = path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""
            text = since_stop(text[self.offsets[slot]:])
            if self.match_end and self.steps[slot] == (4 if slot == 0 else 3):
                acted |= self._end(slot, root, text)
                continue
            self.listening |= slot == 0 and "[COOP_UI] Listening " in text
            names, step = self.names[slot], self.steps[slot]
            if step == len(names) or (names[step] == "Join" and not self.listening):
                continue
            name = names[step]
            prefix = f"[COOP_UI] {name} "
            for line in reversed(text.splitlines()):
                if not line.startswith(prefix):
                    continue
                x, y = map(float, line[len(prefix):].split())
                if not (0 <= x <= 800 and 0 <= y <= 600):
                    raise ValueError(f"invalid lobby hit region: {line}")
                with (root / "lobby.script").open("a", encoding="utf-8") as script:
                    script.write(f"click {x} {y}\nwait 30\n")
                    if name == "Ready":
                        script.write(f"shot {root / 'lobby.tga'}\n")
                self.actions.append(dict(slot=slot, control=name, x=x, y=y, match=self.round))
                self.steps[slot] += 1
                acted = True
                break
        if self.match_end and self.completed == [self.round, self.round] and self.round < self.matches:
            # The next match: only rows after this menu row count (the menu prints its Multiplayer button again after it).
            for slot, root in enumerate(self.peers):
                text = (root / "stderr.log").read_text(encoding="utf-8", errors="replace")
                self.offsets[slot] = text.index("\n", text.rindex("[MP_MENU] ")) + 1
            self.round += 1
            self.steps, self.listening, self.ended = [0, 0], False, [dict(), dict()]
            acted = True
        return acted


class ClientShim:
    """Datagram faults below ENet, including ACK loss and retransmission delay."""
    def __init__(self, loss: float, latency: float, jitter: float):
        self.loss, self.latency, self.jitter = loss, latency, jitter
        self.random = random.Random(12345)
        self.pending = []
        self.received = self.dropped = self.forwarded = 0
        self.stall_until = 0.0
        self.minimum, self.maximum = float("inf"), 0.0

    def enqueue(self, packet, destination, now):
        self.received += 1
        if self.random.random() * 100 < self.loss:
            self.dropped += 1
            return
        delay = self.latency + self.random.uniform(-self.jitter, self.jitter)
        self.minimum, self.maximum = min(self.minimum, delay), max(self.maximum, delay)
        heapq.heappush(self.pending, (now + delay / 1000, self.received, packet, destination))

    def ready(self, now):
        while self.pending and self.pending[0][0] <= now and now >= self.stall_until:
            _, _, packet, destination = heapq.heappop(self.pending)
            self.forwarded += 1
            yield packet, destination

    def receipt(self):
        return dict(received=self.received, dropped=self.dropped, forwarded=self.forwarded,
                    delay_min_ms=self.minimum if self.received > self.dropped else None,
                    delay_max_ms=self.maximum)


def parser():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--install", required=True, type=Path)
    ap.add_argument("--role", choices=("host", "join", "both"), default="both")
    ap.add_argument("--endpoint", help="numeric host IP:port; join connects directly in single-role mode")
    ap.add_argument("--compare-only", action="store_true", help="compare out/session/{host,client} (session.trace and stderr.log) without launching")
    ap.add_argument("--client-install", type=Path, help="separate, privately writable client install")
    ap.add_argument("--allow-other-program", action="store_true", help="run although the two mc2.exe differ (a proof of the refusal itself)")
    ap.add_argument("--lease-wait", type=int, default=120, help="seconds to wait for the card of a rendered run when another lane holds it")
    ap.add_argument("--address", default="127.0.0.1", help="numeric local LAN IPv4 address")
    ap.add_argument("--loss", type=float, default=0, help="datagram loss percent in each direction")
    ap.add_argument("--latency", type=float, default=0, help="one-way added latency in ms")
    ap.add_argument("--jitter", type=float, default=0, help="uniform +/- latency jitter in ms")
    ap.add_argument("--stall-ms", type=int, default=0)
    ap.add_argument("--stall-tick", type=int, default=300)
    ap.add_argument("--kill-peer", choices=("host", "client", "both"))
    ap.add_argument("--kill-tick", type=int, default=600)
    ap.add_argument("--combat", action="store_true")
    ap.add_argument("--roster", type=int, default=0, help="co-op: top Team 0 up to N movers (even, 4..16); host orders the first half, client the second")
    ap.add_argument("--lobby", action="store_true", help="drive the rendered 1080p loopback lobby widgets")
    ap.add_argument("--end-outcome", choices=tuple(OUTCOMES),
                    help="219: both games end the mission with this outcome before step --end-step + 1; a lobby pair must then show "
                         "the result, reach the menu alive and keep its save folder and campaign")
    ap.add_argument("--end-step", type=int, default=300, help="completed step at which both games ask for the end")
    ap.add_argument("--delay-ms", type=int, default=0, help="the client's packets leave this much later (test shim, up to 250 ms)")
    ap.add_argument("--delay-from", type=int, default=None, help="completed step the delay starts at (default: 100 steps before the end)")
    ap.add_argument("--matches", type=int, default=1, help="lobby matches played by the same two processes")
    ap.add_argument("--baseline", type=Path, help="pair folder of an origin/main run of the same orders (--ticks = --end-step): equal H rows up to the end")
    ap.add_argument("--wall-clock", action="store_true", help="normal clock, at least 900 ticks, assert 30 Hz +/-5%%")
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--ticks", type=int)
    ap.add_argument("--port", type=int)
    ap.add_argument("--timeout", type=int, default=None, help="wall seconds (default 1200; 5400 with --complete-mission)")
    ap.add_argument("--render", choices=("none", "host", "client", "both"), default="none")
    ap.add_argument("--force-desync", type=int, default=0)
    ap.add_argument("--win-after-sec", type=float, default=0,
                    help="Linux pair: both peers end the mission (deterministic soak win) after this much scenario time; --ticks is only the cap")
    ap.add_argument("--complete-mission", action="store_true",
                    help="Linux pair: run to a natural mission end with strict terminal evaluation; --ticks and --timeout are failure caps only")
    ap.add_argument("--host-orders", type=Path, help="orders file for the host peer (--complete-mission; here both order files replace the mc2_01 movement fixture)")
    ap.add_argument("--client-orders", type=Path, help="orders file for the client peer (--complete-mission; here both order files replace the mc2_01 movement fixture)")
    ap.add_argument("--orders-plan", type=Path, help="JSON order plan resolved against the mission's objectives (scripts/mp_orders; --complete-mission)")
    ap.add_argument("--mission-fit", type=Path, help="mission .fit the plan resolves against (default: the install's data/missions)")
    ap.add_argument("--seed", type=int, default=12345, help="MC2_RNG_SEED for both peers")
    return ap


def arguments(argv=None, *, combat_ticks=18000, lobby_ticks=18000):
    ap = parser()
    args = ap.parse_args(argv)
    if args.timeout is None:
        args.timeout = COMPLETE_TIMEOUT if args.complete_mission else 1200
    if args.ticks is None and args.complete_mission:
        args.ticks = COMPLETE_TICK_CAP
    if args.ticks is None:
        args.ticks = lobby_ticks if args.lobby else combat_ticks if args.combat else 18000
    if args.port is None:
        args.port = 23460 if args.lobby else 23460 + 10 * int(os.environ.get("MC2_SLOT", "0"))
    if args.endpoint:
        try:
            args.address, port = args.endpoint.rsplit(":", 1)
            args.port = int(port)
        except ValueError:
            ap.error("endpoint must be numeric IPv4:port")
    try:
        ip = ipaddress.IPv4Address(args.address)
        if ip.is_unspecified or ip.is_multicast or ip.is_link_local or int(ip) == 0xffffffff:
            raise ValueError()
    except ValueError:
        ap.error("address must be a numeric unicast IPv4 address")
    if (args.ticks < 64 or not 0 <= args.force_desync <= args.ticks or not 1 <= args.port < 65535
            or args.timeout <= 0 or not 0 <= args.loss < 100
            or not 0 <= args.jitter <= args.latency < float("inf") or args.stall_ms < 0
            or (args.stall_ms and not 1 <= args.stall_tick < args.ticks)
            or (args.kill_peer and not 1 <= args.kill_tick < args.ticks)
            or (args.force_desync and (args.kill_peer or args.combat))):
        ap.error("invalid tick, port, timeout or fault bounds (jitter<=latency, loss<100)")
    if args.wall_clock and (args.ticks < 900 or args.force_desync or args.kill_peer or args.stall_ms
                           or (not args.combat and (args.loss or args.latency))):
        ap.error("wall-clock requires >=900 ticks; network faults require a combat cell")
    args.install = args.install.resolve()
    args.client_install = (args.client_install or args.install).resolve()
    if args.lobby and (args.role != "both" or args.render != "both" or not ip.is_loopback or args.port != 23460):
        ap.error("lobby proof requires --role both --render both and loopback port 23460")
    if args.lobby and (args.loss or args.latency or args.jitter or args.stall_ms):
        # Lobby games connect directly to each other: the relay would see nothing and the run would pass without the fault.
        ap.error("lobby games connect directly: --loss, --latency, --jitter and --stall-ms have no effect there (use --delay-ms)")
    if args.lobby and (args.kill_peer or args.force_desync):
        ap.error("a stopped lobby match goes back to the menu and does not end the game: use scripts/run_mp_lobby_stop_proof.py")
    if args.delay_from is None:
        args.delay_from = max(0, args.end_step - 100)
    if args.end_outcome:
        if (args.role != "both" or args.compare_only or args.force_desync or args.kill_peer or args.wall_clock
                or args.complete_mission or args.win_after_sec or args.matches < 1 or (args.matches > 1 and not args.lobby)
                or args.end_step < 64 or args.ticks <= args.matches * (args.end_step + 2)
                or not 0 <= args.delay_ms <= 250 or not 0 <= args.delay_from < args.end_step):
            ap.error("invalid match-end proof: a pair, --end-step >= 64, --ticks above all matches' steps, --delay-ms 0..250 "
                     "starting before the end, --matches > 1 only with --lobby")
    elif args.delay_ms or args.matches != 1 or args.baseline:
        ap.error("--delay-ms, --matches and --baseline belong to --end-outcome")
    if args.role != "both" and (args.loss or args.latency or args.stall_ms or args.kill_peer):
        ap.error("single-role mode requires direct transport without pair fault/pacing controls")
    if args.role == "both" and not args.compare_only and not ip.is_loopback and args.install == args.client_install:
        ap.error("LAN proof requires two isolated installs")
    return args


def normal_clock_end(trace: Path, ticks: int) -> bool:
    """A normal-clock peer that ends second stops with peer disconnected/stalled (rc 3) after its --ticks steps (as run_pair accepts)."""
    try:
        hashes, _ = read_trace(trace)
        lines = [line.strip() for line in trace.read_text(encoding="utf-8", errors="replace").splitlines() if line.strip()]
    except (OSError, ValueError):
        return False
    stops = [line for line in lines if line.startswith(("STOP ", "[MP_DESYNC]"))]
    return len(hashes) >= ticks and len(stops) == 1 and stops[0] in ("STOP MP peer disconnected", "STOP MP peer stalled")


def peer_orders_text(args, slot: int) -> str:
    """Orders of one peer: its --host-orders/--client-orders file as written, else the movement/combat fixture."""
    path = (args.host_orders, args.client_orders)[slot]
    end = getattr(args, "end_outcome", None)
    if path:
        rows = Path(path).read_text(encoding="utf-8").splitlines()
    else:
        rows = fixture_orders(slot, args.end_step if end else args.ticks, args.force_desync, args.combat, args.roster)
    if not end:
        return "\n".join(rows) + "\n"
    # 219: both games end the mission before the same step; the client is slowed for the steps before it (its own row step).
    rows.append(f"{args.end_step} 0 end {end}")
    if slot and args.delay_ms:
        rows.append(f"{args.delay_from} 0 delay {args.delay_ms}")
    rows.sort(key=lambda row: int(row.split()[0]) if row.split()[:1] and row.split()[0].isdigit() else -1)
    return "\n".join(rows) + "\n"


# GUARD mp-card-bound 12-23: six two-player runs of one lane were lost in 50 minutes. Its client folder held an older mc2.exe: the client stopped at
# once ("simulation code version mismatch"), the host waited alone for 600 s (code/net/runtime.cpp). Nothing said so: row_watchdog killed five of the
# runs after 180 s, the sixth kept the card for 604 s. So: two different programs are refused before the card is asked for (other_program), a game
# left alone is ended with the reason of the one that stopped, and the queue hears of a run only while a step or a log of its games moves.
START_LIMIT_S = 300.0   # a cold load is about 60 s: the host's door opens in this time, then both games take their first step in it
STEP_LIMIT_S = 120.0    # the slower game takes its next step in this time
STILL_LIMIT_S = 150.0   # no step and no line in any log; below the 180 s of row_watchdog and of the queue, so that this message is the one read
ALONE_LIMIT_S = 60.0    # one game has ended: the other notices in about 10 s


def card_limit(ticks: int) -> float:
    """The longest a pair may keep the card, whatever --timeout says: both loads and five times the length of the play (30 steps a second)."""
    return 2 * START_LIMIT_S + 5 * ticks / 30


def log_bytes(peers) -> int:
    """What the games have written so far: grows while one of them does anything it reports."""
    return sum(f.stat().st_size for peer in peers for f in (peer / "stderr.log", peer / "session.trace") if f.exists())


def stop_reason(peer: Path) -> str:
    path = peer / "session.trace"
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines() if path.exists() else []
    return next((line for line in reversed(lines) if line.startswith("STOP ")), "no STOP line, see its stderr.log")


def other_program(installs) -> str:
    """'' or why these two installs cannot play together: the games compare the hash of their own program and accept no other."""
    exes = [Path(install) / "mc2.exe" for install in installs]
    if exes[0] == exes[1] or not all(exe.exists() for exe in exes):
        return ""
    if len({hashlib.sha256(exe.read_bytes()).digest() for exe in exes}) == 1:
        return ""
    return f"{exes[0]} and {exes[1]} are different programs and refuse each other: deploy the same mc2.exe to both (or --allow-other-program)"


class CardWatch:
    """look() in the loop of a run: tells the queue and the row's watchdog that the games live, and ends a run that cannot get a verdict."""

    def __init__(self, ticks: int, timeout: float, rendered: bool, clock=time.monotonic):
        self.want, self.rendered, self.clock = ticks, rendered, clock
        self.limit = min(timeout, card_limit(ticks))
        self.started = self.stepped = self.moved = self.beaten = clock()
        self.at, self.alone, self.seen = 0, None, (0, 0)

    def stage(self) -> None:
        """The next game starts now: its load gets the whole START_LIMIT_S."""
        self.stepped = self.moved = self.clock()

    def look(self, step: int, written: int, waits_for: str = "both games take their first step", ended=()) -> None:
        """`ended`: the folders of the games that are over while another one still runs."""
        now = self.clock()
        if step > self.at:
            self.at, self.stepped = step, now
        if now - self.started > self.limit:
            raise ValueError(f"the games ended after {self.limit:.0f} s, the longest this run may take: step {self.at} of {self.want}")
        self.alone = (self.alone or now) if ended else None
        if ended and now - self.alone > ALONE_LIMIT_S:
            raise ValueError(f"{ended[0].name} ended at step {self.at} ({stop_reason(ended[0])}) and the other game played on alone for {ALONE_LIMIT_S:.0f} s")
        self.beat(written)
        still, stepless = now - self.moved, now - self.stepped
        if still > STILL_LIMIT_S or stepless > (STEP_LIMIT_S if self.at else START_LIMIT_S):
            what = f"no step after {self.at} of {self.want}" if self.at else f"not yet: {waits_for}"
            raise ValueError(f"the games stand still for {max(still, stepless):.0f} s ({what}); read both peer logs first, the same run again will end the same way")

    def beat(self, written: int) -> None:
        """Only a game that moves keeps the card: a runner that lives beside two frozen games says nothing."""
        now = self.clock()
        if (self.at, written) == self.seen:
            return
        self.seen, self.moved = (self.at, written), now
        if now - self.beaten < host_lease.HEARTBEAT_INTERVAL_S:
            return
        self.beaten = now
        print(f"[mp-proof] step {self.at} of {self.want}, {now - self.started:.0f} s", flush=True)
        if self.rendered:
            lost = host_lease.lost_lease()
            if lost:
                raise ValueError(f"VOID: the card was taken away ({lost}); this run says nothing about the game")
            host_lease.heartbeat()


def run_role(args, out):
    slot = 0 if args.role == "host" else 1
    peer = out / ("host" if slot == 0 else "client")
    peer.mkdir(parents=True, exist_ok=False)
    (peer / "orders.txt").write_text(peer_orders_text(args, slot), encoding="utf-8")
    proc = None
    try:
        with ExitStack() as logs:
            if args.render != "none":     # the card first (host_lease LOCK ORDER): the other way round every rendered role was a LockOrderError
                host_lease.acquire("mp LAN role proof", timeout_s=args.lease_wait)
                logs.callback(host_lease.release)
            deploy_lease.acquire_lease(str(args.install), intended_test="mp LAN role proof")
            logs.callback(deploy_lease.release_lease, str(args.install))
            proc = peer_start(str(args.install), str(peer), slot, args.port, args.ticks,
                              args.timeout, args.render != "none", logs, args.address, args.combat, args.wall_clock, roster=args.roster)
            # the other game is on another machine and may start later: only --timeout bounds this one, but the queue and the watchdog hear of it
            watch, began = CardWatch(args.ticks, args.timeout, args.render != "none"), time.monotonic()
            while proc.poll() is None:
                if time.monotonic() - began > args.timeout:
                    raise subprocess.TimeoutExpired("mp role", args.timeout)
                watch.beat(log_bytes([peer]))
                time.sleep(0.2)
            rc = proc.wait()
            if rc != (3 if args.force_desync else 0) and not (args.wall_clock and rc == 3 and normal_clock_end(peer / "session.trace", args.ticks)):
                raise ValueError(f"role exited {rc}; see peer logs")
            if "[SHUTDOWN] audio end" not in (peer / "stderr.log").read_text(errors="replace"):
                raise ValueError("engine shutdown incomplete")
            # 242: a hook run has no verdict here; --compare-only judges the hook receipt of both folders.
            result = dict(result="PENDING" if hook_spec([peer]) else "PASS", role=args.role, comparison="PENDING --compare-only")
    except (ValueError, OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        result = dict(result="FAIL", error=str(error))
    finally:
        if proc is not None:
            cleanup_kill = proc.poll() is None
            if cleanup_kill:
                proc.kill()
            proc.wait()
            (peer / "exit.json").write_text(json.dumps(dict(rc=proc.returncode, pid=proc.pid, cleanup_kill=cleanup_kill)))
    return result


PEER_LOSS_LIMIT_S = 40.0   # a dead peer is noticed after 15 to 30 s (code/net/session.h Timeouts), then the game shuts down


def peer_loss_error(rc: int, trace: str, seconds: float) -> str:
    """'' or why the surviving --host/--join game did not end as it must after its peer was killed."""
    if rc != 3 or not any(message in trace for message in ("STOP MP peer disconnected", "STOP MP peer stalled")):
        return "survivor did not stop cleanly with a peer-loss message"
    if seconds > PEER_LOSS_LIMIT_S:
        return f"survivor shutdown exceeded {PEER_LOSS_LIMIT_S:.0f} seconds: {seconds:.2f}"
    return ""


def run_pair(args, out, kill_peer=None):
    out.mkdir(parents=True, exist_ok=False)
    peers = [out / "host", out / "client"]
    installs = [args.install, args.client_install]
    for slot, directory in enumerate(peers):
        directory.mkdir()
        (directory / "orders.txt").write_text(peer_orders_text(args, slot), encoding="utf-8")
    processes = []
    started = time.monotonic()
    shim = ClientShim(args.loss, args.latency, args.jitter)
    events, ticks = [], [0, 0]
    progress = [[], []]
    end = getattr(args, "end_outcome", None)
    matches = getattr(args, "matches", 1)
    lobby_driver = LobbyDriver(peers, matches, bool(end)) if args.lobby else None
    saves_before = [folder_hash(peer / "saves") for peer in peers]
    alive_at_menu = False
    killed = None
    try:
        with ExitStack() as logs:
            other = "" if args.allow_other_program else other_program(installs)
            if other:
                raise ValueError(other)
            if args.render != "none":
                host_lease.acquire("mp LAN proof", timeout_s=args.lease_wait)
            started = time.monotonic()      # the wait for the card is no part of the run
            watch = CardWatch(args.ticks, args.timeout, args.render != "none")
            for install in dict.fromkeys(installs):
                deploy_lease.acquire_lease(str(install), intended_test="mp LAN proof")
                logs.callback(deploy_lease.release_lease, str(install))
            relay = logs.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
            relay.bind((args.address, args.port + 1))
            upstream, client = (args.address, args.port), None
            for slot, directory in enumerate(peers):
                if slot and not args.lobby:
                    # Wait until cold data reads and hashing finish and ENet is open.
                    identity_trace = peers[0] / "session.trace"
                    while not (identity_trace.exists() and "LISTENING\n" in identity_trace.read_text(encoding="utf-8")):
                        if processes[0].poll() is not None:
                            raise ValueError("host failed preparing simulation data")
                        watch.look(0, log_bytes(peers), "the host opens its door")
                        time.sleep(0.05)
                watch.stage()
                rendered = args.render == "both" or args.render == ("host" if slot == 0 else "client")
                processes.append(peer_start(str(installs[slot]), str(directory), slot, args.port + (0 if args.lobby else slot),
                    args.ticks, args.timeout, rendered, logs, args.address, args.combat, args.wall_clock, args.lobby, args.roster))
            offsets, next_look, round_seen, steps_before = [0, 0], 0.0, 1, 0
            while any(proc.poll() is None for proc in processes):
                now = time.monotonic()
                if end and args.lobby and any(proc.poll() is not None for proc in processes):
                    # 219: a lobby match ends at the menu of two living games; a game that closed itself is the fault.
                    gone = [peer.name for peer, proc in zip(peers, processes) if proc.poll() is not None]
                    raise ValueError(f"{', '.join(gone)} ended (rc {[proc.poll() for proc in processes]}) before both games were back at the menu")
                if lobby_driver:
                    if lobby_driver.pump():
                        watch.stage()   # the result page, the menu and the next lobby take no steps
                    if end and lobby_driver.done:
                        alive_at_menu = all(proc.poll() is None for proc in processes)
                        break
                    if lobby_driver.round != round_seen:
                        round_seen, offsets, steps_before, ticks = lobby_driver.round, [0, 0], steps_before + min(ticks), [0, 0]
                if now >= next_look:
                    next_look = now + 0.5
                    watch.look(steps_before + min(ticks), log_bytes(peers), ended=[peer for peer, proc in zip(peers, processes) if proc.poll() is not None])
                for slot, directory in enumerate(peers):
                    path = directory / trace_name(lobby_driver.round if lobby_driver else 1)
                    if path.exists():
                        with path.open(encoding="utf-8") as trace:
                            trace.seek(offsets[slot])
                            while line := trace.readline():
                                if not line.endswith("\n"):
                                    break
                                offsets[slot] = trace.tell()
                                if line.startswith("H "):
                                    ticks[slot] = int(line.split()[1])
                                    sample = (ticks[slot], now)
                                    if not progress[slot]:
                                        progress[slot] = [sample, sample]
                                    progress[slot][-1] = sample
                if args.stall_ms and not events and min(ticks) >= args.stall_tick:
                    shim.stall_until = now + args.stall_ms / 1000
                    events.append(dict(event="stall", ticks=ticks.copy(), wall=now-started, ms=args.stall_ms))
                if events and events[-1]["event"] == "stall" and now >= shim.stall_until:
                    events.append(dict(event="resume", ticks=ticks.copy(), wall=now-started))
                if kill_peer and killed is None and min(ticks) >= args.kill_tick:
                    killed = 0 if kill_peer == "host" else 1
                    processes[killed].kill()
                    events.append(dict(event="kill", peer=kill_peer, ticks=ticks.copy(), wall=now-started))
                for packet, destination in shim.ready(now):
                    relay.sendto(packet, destination)
                if select.select([relay], [], [], 0.005)[0]:
                    try:
                        packet, source = relay.recvfrom(65535)
                    except ConnectionResetError:
                        # Windows reports UDP ICMP after a killed peer; ENet owns the timeout.
                        continue
                    if source == upstream:
                        if client is not None:
                            shim.enqueue(packet, client, time.monotonic())
                    else:
                        if client is not None and source != client:
                            raise ValueError("unexpected third peer at client shim")
                        client = source
                        shim.enqueue(packet, upstream, time.monotonic())
            for directory, proc in zip(peers, processes):
                if not alive_at_menu:   # living games at the menu are closed by the cleanup below
                    proc.wait()
                    (directory / "exit.json").write_text(json.dumps({"rc": proc.returncode, "pid": proc.pid}), encoding="utf-8")
            if lobby_driver:
                (out / "menu-flow.json").write_text(json.dumps(lobby_driver.actions, indent=2), encoding="utf-8")
                if lobby_driver.steps != [4, 3]:
                    raise ValueError(f"incomplete menu flow: {lobby_driver.steps}")
            if end:
                result = compare_endings(peers, args)
                saves_after = [folder_hash(peer / "saves") for peer in peers]
                if saves_after != saves_before:
                    raise ValueError(f"a match changed the save folder: {saves_before} -> {saves_after}")
                if args.lobby:
                    if not alive_at_menu:
                        raise ValueError("both games must be alive at the menu after the last match")
                    for slot, hashes in enumerate(lobby_driver.save_hashes):
                        if hashes != [saves_before[slot]] * matches:
                            raise ValueError(f"{peers[slot].name}: the save folder changed by the menu of a match: {hashes}")
                    if errors := lobby_end_errors(peers, result["endings"]):
                        raise ValueError("; ".join(errors))
                    if missing := missing_end_captures(peers, matches):
                        raise ValueError("missing result/menu pictures: " + ", ".join(missing))
                    result.update(last_screens=["main_menu", "main_menu"], save_hashes_at_menus=lobby_driver.save_hashes)
                elif any(proc.returncode != 0 for proc in processes):
                    raise ValueError(f"a headless match end must close both games with 0: {[proc.returncode for proc in processes]}")
                result.update(alive_at_menu=alive_at_menu, saves_before=saves_before, saves_after=saves_after)
            elif kill_peer:
                if killed is None:
                    raise ValueError("kill tick was never reached")
                survivor = peers[1-killed]
                text = (survivor / "session.trace").read_text(encoding="utf-8")
                elapsed = time.monotonic() - started - next(e["wall"] for e in events if e["event"] == "kill")
                if error := peer_loss_error(processes[1-killed].returncode, text, elapsed):
                    raise ValueError(error)
                a, _ = read_trace(peers[0] / "session.trace")
                b, _ = read_trace(peers[1] / "session.trace")
                common = min(len(a), len(b))
                if "[MP_DESYNC]" in text or common < args.kill_tick or any(a[t] != b[t] for t in range(1, common + 1)):
                    raise ValueError("kill proof has incomplete or divergent pre-kill hashes")
                result = dict(equal_ticks=common, stop_message=[line for line in text.splitlines() if line.startswith("STOP ")])
                result["peer_loss_shutdown_seconds"] = round(elapsed, 3)
            else:
                if any(proc.returncode not in ((0, 3) if args.wall_clock else (3 if args.force_desync else 0,)) for proc in processes):
                    raise ValueError("a peer failed; see peer launcher/stderr logs")
                compared = args.ticks
                if args.wall_clock:
                    compared = min(len(read_trace(peer / "session.trace")[0]) for peer in peers)
                    if not args.combat and compared < args.ticks:
                        raise ValueError("wall-clock run did not reach the required tick count")
                result = compare_traces(*peers, compared, args.force_desync, args.combat, 12 if args.wall_clock else 2, roster=args.roster,
                                        strict_end=True)
                if args.wall_clock:
                    rates = [(last[0] - first[0]) / (last[1] - first[1]) if last[1] > first[1] else 0
                             for first, last in progress]
                    coverage = [last[1] - first[1] for first, last in progress]
                    if args.combat and min(coverage) < args.ticks / 30 - 0.5:
                        raise ValueError(f"combat did not cover the requested wall duration: {coverage}")
                    if not args.combat and not all(28.5 <= rate <= 31.5 for rate in rates):
                        raise ValueError(f"wall-clock pacing outside 30 Hz +/-5%: {rates}")
                    result["ticks_per_wall_second"] = rates
                    result["trace_wall_seconds"] = coverage
                if args.stall_ms and (not any(e["event"] == "resume" for e in events) or min(ticks) <= args.stall_tick + 30):
                    raise ValueError("stall was not injected and recovered")
            for slot, directory in enumerate(peers):
                if not alive_at_menu and slot != killed and "[SHUTDOWN] audio end" not in (directory / "stderr.log").read_text(encoding="utf-8", errors="replace"):
                    raise ValueError(f"engine shutdown incomplete in {directory}")
                if args.wall_clock and processes[slot].returncode == 3:
                    text = (directory / "session.trace").read_text(encoding="utf-8")
                    if not any(message in text for message in ("STOP MP peer disconnected", "STOP MP peer stalled")):
                        raise ValueError("unexpected stop during wall-clock proof")
            if args.loss and shim.dropped == 0:
                raise ValueError("loss injection did not drop a datagram")
            if spec := hook_spec(peers):
                hook_errors, result["watch_hook"] = hook_receipt_errors(peers, spec)
                if hook_errors:
                    raise ValueError(hook_errors[0])
            missing = [] if end and args.lobby else missing_captures(args.render, peers, killed)
            if missing:
                raise ValueError("requested off-screen capture is missing: " + ", ".join(missing))
            result.update(result="PASS", graceful_shutdown=not alive_at_menu)
    except (ValueError, OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        result = {"result": "FAIL", "error": str(error)}
    finally:
        for directory, proc in zip(peers, processes):
            cleanup_kill = proc.poll() is None
            if cleanup_kill:
                proc.kill()
            proc.wait()
            (directory / "exit.json").write_text(json.dumps(dict(rc=proc.returncode, pid=proc.pid,
                cleanup_kill=cleanup_kill)), encoding="utf-8")
        host_lease.release()
    result.update(peer_exit_codes=[proc.returncode for proc in processes], ticks=ticks,
                  wall_seconds=round(time.monotonic() - started, 2), address=args.address,
                  installs=[str(path) for path in installs], faults=shim.receipt(), events=events)
    result["traces"] = {}
    for directory in peers:
        for match in range(1, matches + 1):
            path = directory / trace_name(match)
            if path.exists():
                text = path.read_text(encoding="utf-8", errors="replace")
                result["traces"][directory.name if match == 1 else f"{directory.name}/{path.name}"] = dict(
                    sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                    network=[line for line in text.splitlines() if line.startswith(
                        ("IDENTITY ", "NETWORK ", "STOP ", "[MP_DESYNC]", "T ", "DELAY ", "END_REQUEST ", "END "))])
    (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def missing_captures(render: str, peers, killed=None) -> list[str]:
    """Peer directories selected by --render that hold no PNG (the peer killed by the fault run is exempt)."""
    wanted = {"host": (0,), "client": (1,), "both": (0, 1)}.get(render, ())
    return [peers[slot].name for slot in wanted if slot != killed and not any(peers[slot].rglob("*.png"))]


def linux_only_options(args) -> list[str]:
    """Options only the Linux pair runner implements; here they would be silently ignored."""
    used = [flag for flag, on in (("--complete-mission", args.complete_mission), ("--orders-plan", args.orders_plan),
                                  ("--mission-fit", args.mission_fit), ("--win-after-sec", args.win_after_sec)) if on]
    return used


def orders_refusal(args) -> str | None:
    """Why the order files given here are refused: both or none, and not beside the fixture options."""
    if bool(args.host_orders) != bool(args.client_orders):
        return "--host-orders and --client-orders go together: give both order files or none"
    if args.host_orders and (args.combat or args.force_desync or args.roster or args.lobby):
        return "--host-orders and --client-orders replace the fixture; do not combine with --combat, --force-desync, --roster or --lobby"
    return None


def main() -> int:
    args = arguments()
    refused = linux_only_options(args)
    if refused:
        print("run_mp_loopback_proof: " + ", ".join(refused) + " only supported by run_mp_pair_linux.py (not implemented here)", file=sys.stderr)
        return 2
    reason = orders_refusal(args)
    if reason:
        print("run_mp_loopback_proof: " + reason, file=sys.stderr)
        return 2
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=args.compare_only or args.role != "both")
    directions = ["client", "host"] if args.kill_peer == "both" else [args.kill_peer]
    if args.compare_only:
        try:
            peers = [args.out / "session/host", args.out / "session/client"]
            if missing := [peer.name for peer in peers if not (peer / "stderr.log").exists()]:
                # The game's stderr.log carries the run's settings and the hook receipt: a trace alone cannot show either.
                raise ValueError(f"--compare-only needs each peer's whole folder; no stderr.log in {', '.join(missing)}")
            watch_hook = None
            if spec := hook_spec(peers):
                hook_errors, watch_hook = hook_receipt_errors(peers, spec)
                if hook_errors:
                    raise ValueError(hook_errors[0])
            compared = args.ticks
            if args.wall_clock:
                # As run_pair: a normal-clock pair runs for --duration seconds, so both traces pass --ticks; compare the common steps.
                # Unlike run_pair no wall timing is at hand to show a combat run covered its duration: combat needs --ticks too.
                compared = min(len(read_trace(peer / "session.trace")[0]) for peer in peers)
                if compared < args.ticks:
                    raise ValueError("wall-clock run did not reach the required tick count")
            runs = [dict(result="PASS", **compare_traces(*peers, compared, args.force_desync, args.combat,
                                                         12 if args.wall_clock else 2, roster=args.roster, strict_end=True))]
            if watch_hook is not None:
                runs[0]["watch_hook"] = watch_hook
        except (ValueError, OSError) as error:
            runs = [dict(result="FAIL", error=str(error))]
    elif args.role != "both":
        runs = [run_role(args, args.out / "session")]
    else:
        runs = [run_pair(args, args.out / (direction or "session"), direction) for direction in directions]
    verdicts = {run["result"] for run in runs}
    result = dict(result="FAIL" if verdicts - {"PASS", "PENDING"} else "PENDING" if "PENDING" in verdicts else "PASS", runs=runs)
    (args.out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    images = []
    # The script's `shot` writes TGA (the result and menu pictures of a match end): shown as PNG where Pillow is at hand.
    for tga in args.out.rglob("*.tga"):
        if not tga.with_suffix(".png").exists():
            try:
                from PIL import Image
                with Image.open(tga) as picture:
                    picture.save(tga.with_suffix(".png"))
            except (ImportError, OSError) as error:
                images.append(f"<p>{html.escape(str(tga.relative_to(args.out)))}: not shown ({html.escape(str(error))})</p>")
    for png in args.out.rglob("*.png"):
        images.append(f'<h2>{png.relative_to(args.out)}</h2><img style="max-width:100%" alt="{png.parent.name}" '
                      f'src="data:image/png;base64,{base64.b64encode(png.read_bytes()).decode()}">')
    (args.out / "RESULT.html").write_text('<!doctype html><meta charset="utf-8"><title>MC2 co-op proof</title>'
        + '<pre>' + html.escape(json.dumps(result, indent=2)) + '</pre>' + ''.join(images)
        + ("<p>Off-screen screenshots NOT RUN (headless protocol/combat proof).</p>" if not images else ""), encoding="utf-8")
    print(json.dumps(result))
    return 0 if result["result"] in ("PASS", "PENDING") else 1   # PENDING: a role ran; its verdict is the later --compare-only


if __name__ == "__main__":
    raise SystemExit(main())

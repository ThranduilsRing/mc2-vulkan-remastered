#!/usr/bin/env python3
"""Prove a real solo Esc cannot poison the next mc2_01 lobby match (990).

Imports the loopback runner without changing it. The host stays in ONE process:
solo mc2_01 -> observed intro -> MC2_INPUT_SCRIPT key Escape -> abort_reload menu
-> real lobby widgets -> match with a newly launched client. Both peers have
MC2_TEST_SPAWN=1. --ticks counts only H rows from the network session.trace;
the process-wide smoke tick budget is deliberately absent.

The loaded-save cell additionally quickloads solo mc2_01 after the real Esc,
before returning to the menu. By default it first makes its own quicksave;
--solo-save supplies an existing mc2_01 .ims instead (copied into private saves).
The stock pause SAVE/LOAD actions perform the round trip, with load telemetry
and a subsequent mission_status required. No hook writes the movie flag.

Lane usage: --install DIR --out NEW_DIR --expect red|green [--cell new|loaded-save|second-intro].
For RED keep the menu verb but build the old mission-load line (inMovieMode
alone, no forceMovieEnd clear); plain origin/main lacks abort_reload menu.
RED requires both peers to stop at step 1, differing only in checksum 3 (ABL).
Any other outcome fails and retains the first ten steps plus the full traces.
GREEN requires >=3000 equal match steps. --cell second-intro (one solo process)
skips the first intro with Esc, reloads mc2_01 and times the second with no key:
red = it ends at once, green = it plays over 10 s. Run agreed-skip and
determinism baseline proofs separately; this runner does not claim those results.
"""
from __future__ import annotations

import argparse
from contextlib import ExitStack
import json
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_mp_loopback_proof as base  # noqa: E402
from smoke_lib import playpath_checks  # noqa: E402

MIN_TICKS = 3000
MENU = "[ABORT_RELOAD] cycle=1 phase=menu next=menu"
STATUS = re.compile(r"^  frame=(\d+) scenarioTime=([\d.]+).* paused=(\d+).* movie=(\d+)$", re.M)
KEY = re.compile(r"\[INPUT_SCRIPT v1\] frame=(\d+) cmd=keydown Escape(?:\r?\n|$)")


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""


def logs_text(peer: Path) -> str:
    return "\n".join(read(peer / name) for name in ("stdout.log", "stderr.log", "launcher.log"))


def append(path: Path, text: str) -> None:
    with path.open("a", encoding="utf-8", newline="\n") as stream:
        stream.write(text + "\n")


def hash_rows(peer: Path) -> list[str]:
    # A live writer can leave a partial last line. Never count that as a step.
    return [line.rstrip("\r\n") for line in read(peer / "session.trace").splitlines(keepends=True)
            if line.startswith("H ") and line.endswith("\n")]


def start_peer(install: Path, peer: Path, slot: int, timeout: int, logs: ExitStack):
    """Reuse the base launcher/environment boundary, adapting only this proof's inputs."""
    spawn = base.nofocus.spawn

    def launch(argv, **kw):
        argv = list(argv)
        at = argv.index("--ticks")
        del argv[at:at + 2]
        env = kw["env"]
        # No ambient fixture may skip the intro, load in the client, or end the
        # solo process. The same start-option gates remain on both peers.
        for key in ("MC2_BOOT_TO_BAY", "MC2_BOOT_LOAD_SAVE", "MC2_BOOT_PAUSED",
                    "MC2_BOOT_QUICKSAVE_AT", "MC2_BOOT_QUICKLOAD_AT",
                    "MC2_VISUAL_CAPTURE_FRAME", "MC2_VISUAL_CAPTURE_DIR",
                    "MC2_PLAY_MISSION", "MC2_PLAY_MISSION_SKIP_CINEMATICS"):
            env.pop(key, None)
        env.update(MC2_TEST_SPAWN="1", MC2_UI_COMMAND_FILE=str(peer / "commands.txt"),
                   MC2_DIAG_TAGS="COOP_UI,ABORT_RELOAD", MC2_LOG="1")
        if slot == 0:
            env.pop("MC2_BOOT_TO_SCREEN", None)  # --mission starts solo, no --host
        (peer / "commands.txt").write_text("", encoding="utf-8")
        (peer / "saves").mkdir()
        if slot == 0:
            (peer / "lobby.script").write_text("mark solo-match-attached\n", encoding="utf-8")
        else:  # keep the base warm-up: the first lobby click must land on a live menu
            append(peer / "lobby.script", "mark solo-match-attached")
        proc = spawn(argv, **kw)
        try:
            (peer / "launch.json").write_text(json.dumps(dict(pid=proc.pid, argv=argv,
                env={k: v for k, v in env.items() if k.startswith("MC2_")}), indent=2), encoding="utf-8")
        except OSError:
            proc.kill()
            proc.wait()
            raise
        return proc

    base.nofocus.spawn = launch
    try:
        return base.peer_start(str(install), str(peer), slot, 23460, MIN_TICKS,
                               timeout, True, logs, lobby=True)
    finally:
        base.nofocus.spawn = spawn


class SoloDriver:
    def __init__(self, peer: Path, proc, deadline: float):
        self.peer, self.proc, self.deadline = peer, proc, deadline
        self.events = []

    def record(self, event: str, **data):
        row = dict(event=event, pid=self.proc.pid, wall=time.monotonic(), **data)
        self.events.append(row)
        append(self.peer / "solo.jsonl", json.dumps(row))

    def wait(self, check, description: str):
        while True:
            if self.proc.poll() is not None:
                raise ValueError(f"solo host exited before {description}")
            value = check()
            if value:
                return value
            if time.monotonic() >= self.deadline:
                raise ValueError(f"solo timed out waiting for {description}")
            time.sleep(0.05)

    def command(self, command: str) -> str:
        ack = self.peer / "commands.txt.ack"
        offset = len(read(ack))
        # The input player is the sole writer of the command channel. Wait for
        # each ack before sending another row (the engine truncates the channel).
        append(self.peer / "lobby.script", "uicmd " + command)
        def received():
            text = read(ack)[offset:]
            if re.search(r"\] " + re.escape(command) + r" -> (?!ok\b)", text):
                raise ValueError(f"solo command refused: {text.strip()}")
            return text if f"] {command} -> ok" in text else ""
        return self.wait(received, command)

    def status(self) -> dict:
        text = self.command("mission_status")
        match = STATUS.search(text)
        if not match:
            raise ValueError(f"missing mission status readback: {text}")
        return dict(frame=int(match[1]), scenario_seconds=float(match[2]),
                    paused=int(match[3]), movie=int(match[4]))

    def wait_movie(self, movie: int) -> dict:
        return self.wait(lambda: (s if (s := self.status())["movie"] == movie else None),
                         f"movie={movie}")

    def skip_intro(self):
        before = self.wait_movie(1)
        # Issue Esc near the beginning, never infer a skip from a naturally
        # ending intro. Save the observed frame and the executed keydown frame.
        if before["scenario_seconds"] > 10:
            raise ValueError("missed the first ten seconds of the solo intro")
        self.record("intro_observed", **before)
        append(self.peer / "lobby.script", "key Escape\nmark solo-escape-complete")
        self.wait(lambda: "cmd=mark solo-escape-complete" in logs_text(self.peer), "real Escape execution")
        keys = KEY.findall(logs_text(self.peer))
        if not keys:
            raise ValueError("Escape keydown was not executed in the observed intro")
        after = self.wait_movie(0)
        # ScriptPlayer.frame and g_mc2FrameCounter are different clocks (load
        # pumps and sim catch-up advance them differently). Bound the observed
        # sim-time interval instead of subtracting their frame numbers.
        if not 0 <= after["scenario_seconds"] - before["scenario_seconds"] <= 10:
            raise ValueError("solo intro did not end promptly after Escape")
        self.record("intro_skipped", key_frame=int(keys[0]), **after)

    def pause_action(self, name: str):
        if not self.status()["paused"]:
            self.command("toggle_pause")
        self.command("press pause." + name)
        # SAVE is consumed by the next sim step, after unpausing. LOAD may
        # itself unpause; query instead of blindly toggling back into pause.
        if self.status()["paused"]:
            self.command("toggle_pause")

    def load_save(self, source: Path | None):
        target = self.peer / "saves/testgame.ims"
        if source is not None:
            shutil.copyfile(source, target)
            self.record("save_planted", source=str(source))
        else:
            self.pause_action("SAVE")
            self.wait(lambda: target.exists() and target.stat().st_size > 0, "solo quicksave")
        # Use per-file offsets: stdout/stderr concatenation length is unstable
        # when more than one stream grows while the load is running.
        offsets = {name: len(read(self.peer / name)) for name in ("stdout.log", "stderr.log", "launcher.log")}
        self.pause_action("LOAD")
        def loaded():
            text = "\n".join(read(self.peer / name)[at:] for name, at in offsets.items())
            return re.search(r"\[SAVELOAD\] op=load_slotMission file=.+ mission=mc2_01(?:\s|$)", text)
        self.wait(loaded, "successful mc2_01 save load")
        status = self.status()
        if status["paused"]:
            self.command("toggle_pause")
            status = self.status()
        self.record("save_loaded", source=str(source or target), **status)

    def second_intro(self) -> dict:
        """Reload solo mc2_01 after the skip and time its intro with no key."""
        self.command("abort_reload mc2_01")
        self.wait(lambda: "[ABORT_RELOAD] cycle=1 phase=menu next=mc2_01" in logs_text(self.peer),
                  "abort/unload/reload mc2_01 (at least 60 seconds)")
        began = time.monotonic()
        # The channel is read again only by the new mission, so this is its first status.
        first = self.status()
        end = self.wait_movie(0) if first["movie"] else first
        row = dict(first_movie=first["movie"], first_scenario_seconds=first["scenario_seconds"],
                   intro_scenario_seconds=end["scenario_seconds"] if first["movie"] else 0.0,
                   intro_wall_seconds=round(time.monotonic() - began, 3))
        self.record("second_intro", **row)
        return row

    def return_to_menu(self):
        if hash_rows(self.peer):
            raise ValueError("host was already in a match during the solo phase")
        self.command("abort_reload menu")
        self.wait(lambda: MENU in logs_text(self.peer), "abort/unload/main menu (at least 60 seconds)")
        self.record("menu_returned")


def compare_match(peers: list[Path], ticks: int, expect: str) -> dict:
    traces = [read(peer / "session.trace") for peer in peers]
    hashes = [base.read_trace(peer / "session.trace")[0] for peer in peers]
    for text in traces:
        if not re.search(r"^IDENTITY .* mission=mc2_01 seed=12345$", text, re.M):
            raise ValueError("missing mc2_01 match identity")
        if "FORCE_DESYNC" in text or "SKIP_REQUEST" in text or re.search(r"^SKIP ", text, re.M):
            raise ValueError("unexpected synthetic desync or match intro skip")
    if expect == "red":
        result = base.compare_traces(*peers, 1, forced=1, require_commands=False)
        # StateHash = strict, objects, ABL, animation, RNG: checksum 3 is ABL.
        different = [i + 1 for i, pair in enumerate(zip(hashes[0][1], hashes[1][1])) if pair[0] != pair[1]]
        if different != [3]:
            raise ValueError(f"red refuted: step 1 differed in checksums {different}, expected [3]")
        for slot, text in enumerate(traces):
            rows = re.findall(r"^\[MP_DESYNC\] tick=(\d+) local=(.*?) remote=(.*?)\s*$", text, re.M)
            if len(rows) != 1 or rows[0][0] != "1":
                raise ValueError("red requires exactly one step-1 desync report on each peer")
            if tuple(rows[0][1].split()) != hashes[slot][1] or tuple(rows[0][2].split()) != hashes[1-slot][1]:
                raise ValueError("desync report does not match the two peers' step-1 checksums")
        return dict(result, differing_checksums=different)
    if ticks < MIN_TICKS:
        raise ValueError("green requires at least 3000 match steps")
    # WM_CLOSE is asynchronous. Compare every common row, including overshoot,
    # but reject an unbounded tail or early termination by one peer.
    return base.compare_traces(*peers, ticks, max_extra=120)


def run_cell(args, name: str) -> dict:
    out = args.out / name
    out.mkdir(parents=True, exist_ok=False)
    peers = [out / "host", out / "client"]
    for slot, peer in enumerate(peers):
        peer.mkdir()
        (peer / "orders.txt").write_text("\n".join(base.fixture_orders(slot, args.ticks, 0)) + "\n", encoding="utf-8")
    processes, exits = [], []
    driver = None
    began = time.monotonic()
    deadline = began + args.timeout
    result = {"result": "FAIL", "cell": name, "expect": args.expect}
    try:
        with ExitStack() as logs:
            base.host_lease.acquire("solo then MP proof", timeout_s=args.lease_wait)
            logs.callback(base.host_lease.release)
            for install in dict.fromkeys((args.install, args.client_install)):
                base.deploy_lease.acquire_lease(str(install), intended_test="solo then MP proof")
                logs.callback(base.deploy_lease.release_lease, str(install))
            # Cleanup precedes lease release, including failed solo preparation.
            def cleanup():
                for peer, proc in zip(peers, processes):
                    killed = proc.poll() is None
                    if killed:
                        proc.kill()
                    proc.wait()
                    row = dict(pid=proc.pid, rc=proc.returncode, cleanup_kill=killed)
                    exits.append(row)
                for peer, row in zip(peers, exits):
                    (peer / "exit.json").write_text(json.dumps(row), encoding="utf-8")
            logs.callback(cleanup)
            host = start_peer(args.install, peers[0], 0, args.timeout, logs)
            processes.append(host)
            solo = SoloDriver(peers[0], host, deadline)
            solo.skip_intro()
            if name == "loaded-save":
                solo.load_save(args.solo_save)
            solo.return_to_menu()
            # This process is freshly started AFTER the host's solo portion.
            processes.append(start_peer(args.client_install, peers[1], 1, args.timeout, logs))
            solo.record("client_started", client_pid=processes[1].pid)
            driver = base.LobbyDriver(peers)
            closed_at = None
            while any(proc.poll() is None for proc in processes):
                driver.pump()
                now = time.monotonic()
                if now >= deadline:
                    raise ValueError("pair exceeded proof timeout")
                counts = [len(hash_rows(peer)) for peer in peers]
                if args.expect == "red" and min(counts) >= 10:
                    raise ValueError("red refuted: both peers advanced through the first ten match steps")
                if closed_at is None and args.expect == "green" and min(counts) >= args.ticks:
                    if any(proc.poll() is not None for proc in processes):
                        raise ValueError("peer exited before the match target shutdown")
                    solo.record("match_target", match_steps=counts)
                    for proc in processes:
                        if not playpath_checks.close_window(proc.pid):
                            raise ValueError("could not close a proof window")
                    closed_at = now
                if closed_at is not None and now - closed_at > 60:
                    raise ValueError("peer did not shut down within 60 seconds")
                time.sleep(0.05)
            if driver.steps != [4, 3]:
                raise ValueError(f"incomplete real lobby flow: {driver.steps}")
            if args.expect == "green" and closed_at is None:
                raise ValueError("peers exited before 3000 equal match steps")
            for peer, proc in zip(peers, processes):
                if proc.returncode not in ((3,) if args.expect == "red" else (0, 3)):
                    raise ValueError(f"peer failed with exit {proc.returncode}")
                text = read(peer / "session.trace")
                if args.expect == "green" and proc.returncode == 3 and not any(
                        row in text for row in ("STOP MP peer disconnected", "STOP MP peer stalled")):
                    raise ValueError("unexpected peer stop after match target")
                if "[SHUTDOWN] audio end" not in logs_text(peer):
                    raise ValueError("peer shutdown incomplete")
            result.update(compare_match(peers, args.ticks, args.expect), result="PASS")
            # The engine reads orders.txt once at start; the solo mission's
            # endMission() empties the host's list (net/runtime.cpp), so only
            # the client's orders reach the match.
            result["host_orders"] = "dropped by endMission after the solo mission"
    except (ValueError, OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        result.update(result="FAIL", error=str(error))
    finally:
        result.update(peer_exits=exits, wall_seconds=round(time.monotonic() - began, 3))
        result["first_ten_steps"] = {peer.name: hash_rows(peer)[:10] for peer in peers}
        result["network_rows"] = {peer.name: [line for line in read(peer / "session.trace").splitlines()
            if line.startswith(("IDENTITY ", "STOP ", "[MP_DESYNC]"))] for peer in peers}
        (out / "menu-flow.json").write_text(json.dumps(driver.actions if driver else [], indent=2), encoding="utf-8")
        (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def run_intro_cell(args) -> dict:
    """Two solo mc2_01 intros in one process: Esc in the first, no key in the second."""
    out = args.out / "second-intro"
    out.mkdir(parents=True, exist_ok=False)
    peer = out / "host"
    peer.mkdir()
    (peer / "orders.txt").write_text("", encoding="utf-8")
    began = time.monotonic()
    result = {"result": "FAIL", "cell": "second-intro", "expect": args.expect}
    proc = None
    try:
        with ExitStack() as logs:
            base.host_lease.acquire("solo second intro proof", timeout_s=args.lease_wait)
            logs.callback(base.host_lease.release)
            base.deploy_lease.acquire_lease(str(args.install), intended_test="solo second intro proof")
            logs.callback(base.deploy_lease.release_lease, str(args.install))
            def cleanup():
                killed = proc.poll() is None
                if killed:
                    proc.kill()
                proc.wait()
                (peer / "exit.json").write_text(json.dumps(dict(pid=proc.pid, rc=proc.returncode,
                                                                cleanup_kill=killed)), encoding="utf-8")
            proc = start_peer(args.install, peer, 0, args.timeout, logs)
            logs.callback(cleanup)
            solo = SoloDriver(peer, proc, began + args.timeout)
            solo.skip_intro()
            row = solo.second_intro()
            result.update(row)
            # Old code: the stale skip ends the second intro at its first step.
            # New code: it plays on with no key, for longer than a skip may take.
            played = row["first_movie"] == 1 and row["intro_scenario_seconds"] > 10
            if played != (args.expect == "green"):
                raise ValueError(f"second intro {'played' if played else 'ended at once'}: {row}")
            result["result"] = "PASS"
    except (ValueError, OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        result.update(result="FAIL", error=str(error))
    finally:
        result["wall_seconds"] = round(time.monotonic() - began, 3)
        (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def arguments(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--install", type=Path, required=True)
    ap.add_argument("--client-install", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--expect", choices=("red", "green"), default="green")
    ap.add_argument("--cell", choices=("new", "loaded-save", "second-intro"), action="append")
    ap.add_argument("--solo-save", type=Path, help="existing solo mc2_01 .ims; default: save then load in this process")
    ap.add_argument("--ticks", type=int, default=MIN_TICKS)
    ap.add_argument("--timeout", type=int, default=1200)
    ap.add_argument("--lease-wait", type=int, default=600, help="seconds to wait for the host game lease")
    args = ap.parse_args(argv)
    if args.ticks < MIN_TICKS or args.timeout <= 60:
        ap.error("requires --ticks >=3000 and --timeout >60 (abort_reload waits 60 seconds)")
    if args.solo_save and (not args.solo_save.is_file() or args.solo_save.suffix.lower() != ".ims"):
        ap.error("--solo-save must name an existing mc2_01 .ims")
    args.cell = args.cell or ["new", "loaded-save"]
    if len(set(args.cell)) != len(args.cell) or (args.solo_save and "loaded-save" not in args.cell):
        ap.error("cells must be unique; --solo-save requires the loaded-save cell")
    args.install = args.install.resolve()
    args.client_install = (args.client_install or args.install).resolve()
    args.out = args.out.resolve()
    return args


def main(argv=None) -> int:
    args = arguments(argv)
    args.out.mkdir(parents=True, exist_ok=False)
    runs = {}
    for name in args.cell:
        runs[name] = run_intro_cell(args) if name == "second-intro" else run_cell(args, name)
        # A refuted red (or a later save-state finding) ends this proof. Keep
        # its trace and report it before launching any more games.
        if runs[name]["result"] != "PASS":
            break
    result = dict(result="PASS" if all(r["result"] == "PASS" for r in runs.values()) else "FAIL", runs=runs)
    (args.out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))
    return 0 if result["result"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())

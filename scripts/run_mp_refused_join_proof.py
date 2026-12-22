#!/usr/bin/env python3
"""Measure refused MP joins, then reuse the SAME listener for 900 equal steps.

Imports the pair runner's launcher, leases, menu driver and trace comparison. Refused
pairs never need Ready/Start. --mode lobby captures both full-size refusal windows;
--mode cli covers --host/--join. Each protocol direction runs twice by default.
--kind option writes only private options.cfg copies. --ordinary kills an accepted
host in the lobby twice and verifies that peer loss never acquires version wording.
Use --compare-only to evaluate saved logs without starting a game.
"""
from __future__ import annotations

import argparse
from contextlib import ExitStack
import json
import os
from pathlib import Path
import re
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_mp_loopback_proof as base

EVENT = re.compile(r"^\[COOP_UI\] (connection opened|host notice|guest reason|player accepted) ms=(\d+)(?: (.*))?$")


def events(text: str, name: str) -> list[tuple[int, str]]:
    return [(int(match[2]), match[3] or "") for line in text.splitlines()
            if (match := EVENT.fullmatch(line)) and match[1] == name]


def version_sentence(own: int, other: int) -> str:
    return (f"The game versions differ: this PC {own}, other PC {other}. "
            "Install the same game version on both PCs.")


def option_sentence(own: bool, other: bool) -> str:
    return (f"CpuPhongRetire differs: this PC {'TRUE' if own else 'FALSE'}, "
            f"other PC {'TRUE' if other else 'FALSE'}. "
            "Set the same option on both PCs, then restart the game.")


def assess_refusal(host: str, guest: str, matching: str | None, *, kind: str,
                   host_value: int | bool, guest_value: int | bool) -> dict:
    """Timestamps share the machine's epoch clock; cold manifest IO precedes connection opened."""
    host_open, guest_open = events(host, "connection opened"), events(guest, "connection opened")
    notices, reasons = events(host, "host notice"), events(guest, "guest reason")
    if len(host_open) != 1 or len(guest_open) != 1 or not notices or len(reasons) != 1:
        raise ValueError("missing/duplicate connection or refusal evidence (host must not restart)")
    if kind == "protocol":
        expected_guest = version_sentence(guest_value, host_value)
        expected_host = ("A player with another game version tried to join. The game versions differ: "
                         f"this PC {host_value}, other PC {guest_value}.")
    else:
        expected_guest = option_sentence(guest_value, host_value)
        expected_host = "A player tried to join. " + option_sentence(host_value, guest_value)
    if reasons[0][1] != "handshake refused: " + expected_guest:
        raise ValueError("guest reason missing or wrong")
    matching_notices = [row for row in notices if row[1] == "handshake refused: " + expected_host]
    if len(matching_notices) != 1:
        raise ValueError("host notice missing or wrong")
    notice = matching_notices[0]
    opened = guest_open[0][0]
    elapsed = [notice[0] - opened, reasons[0][0] - opened]
    if host_open[0][0] > opened or any(not 0 <= ms <= 5000 for ms in elapsed):
        raise ValueError(f"refusal exceeded five seconds from connection opened: {elapsed}")
    if events(guest, "player accepted"):
        raise ValueError("refused player was accepted")
    result = dict(refusal_ms=dict(host=elapsed[0], guest=elapsed[1]), host_notice=expected_host, guest_reason=expected_guest)
    if matching is None:
        return result
    accepted, replacement = events(host, "player accepted"), events(matching, "player accepted")
    replacement_open = events(matching, "connection opened")
    if (len(accepted) != 1 or len(replacement) != 1 or len(replacement_open) != 1
            or replacement_open[0][0] <= max(notice[0], reasons[0][0])
            or accepted[0][0] < replacement_open[0][0] or replacement[0][0] < replacement_open[0][0]):
        raise ValueError("matching player did not join the same listener after the refusal")
    return dict(**result, listener_reused=True)


def assess_ordinary(host: str, guest: str) -> dict:
    if not events(host, "player accepted") or not events(guest, "player accepted"):
        raise ValueError("ordinary-failure control never connected")
    reasons = events(guest, "guest reason")
    if len(reasons) != 1 or reasons[0][1] != "MP peer disconnected":
        raise ValueError("ordinary failure did not retain the normal disconnect sentence")
    if "game versions differ" in host + guest or "handshake refused" in host + guest:
        raise ValueError("ordinary host failure was labelled as a version refusal")
    return dict(ordinary_failure=True, version_messages=0)


def with_option(text: str, value: bool) -> str:
    changed, count = re.subn(r"(?im)^(\s*b\s+CpuPhongRetire\s*=\s*).*$",
                            lambda m: m[1] + ("TRUE" if value else "FALSE"), text)
    if count != 1:
        raise ValueError("options template must contain exactly one CpuPhongRetire row")
    return changed


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""


def evaluate(out: Path, *, kind: str, host_value: int | bool, guest_value: int | bool,
             ticks: int = 900, ordinary: bool = False) -> dict:
    host, guest, matching = (out / name for name in ("host", "guest", "matching"))
    if ordinary:
        return assess_ordinary(read(host / "stderr.log"), read(guest / "stderr.log"))
    result = assess_refusal(read(host / "stderr.log"), read(guest / "stderr.log"),
                            read(matching / "stderr.log"), kind=kind,
                            host_value=host_value, guest_value=guest_value)
    if any(line.startswith("H ") for line in read(guest / "session.trace").splitlines()):
        raise ValueError("refused guest entered the simulation")
    if ticks < 900:
        raise ValueError("matching pair must prove at least 900 steps")
    result.update(base.compare_traces(host, matching, ticks, 0, require_commands=False))
    return result


class JoiningDriver(base.LobbyDriver):
    """Only enter Host/Join. A refusal and an ordinary-loss control must never click Ready."""
    def pump(self):
        parked = {slot: step for slot, step in enumerate(self.steps) if step >= 2}
        if self.steps[1] == 1 and not events(read(self.peers[0] / "stderr.log"), "connection opened"):
            parked[1] = 1  # Host's button log precedes cold manifest IO; wait for the actual listener.
        for slot in parked:
            self.steps[slot] = 4 if slot == 0 else 3
        try:
            super().pump()
        finally:
            for slot, step in parked.items():
                self.steps[slot] = step


def run_cell(args, out: Path, host_value, guest_value) -> dict:
    out.mkdir(parents=True, exist_ok=False)
    peers = [out / name for name in ("host", "guest", "matching")]
    for peer in peers:
        peer.mkdir()
        (peer / "orders.txt").write_text("", encoding="utf-8")
    processes = []
    driver = None
    started = time.monotonic()
    rendered = args.mode == "lobby"
    installs = [args.install, args.client_install]

    def wait_for(predicate, message, *, allow_exited=(), refusal_deadline=False):
        while not predicate():
            if driver:
                driver.pump()
            if any(proc.poll() is not None for i, proc in enumerate(processes) if i not in allow_exited):
                raise ValueError("peer exited before " + message)
            opened = events(read(peers[1] / "stderr.log"), "connection opened")
            if refusal_deadline and opened and time.time() * 1000 - opened[0][0] > 5000:
                raise ValueError("both refusal reasons did not arrive within five seconds of connection opened")
            if time.monotonic() - started >= args.timeout:
                raise ValueError("timed out waiting for " + message)
            time.sleep(0.02)

    def start(logs, peer, slot, value):
        if args.kind == "option":
            template = args.options_template or installs[slot] / "options.cfg"
            (peer / "options.cfg").write_text(with_option(template.read_text(encoding="utf-8"), bool(value)), encoding="utf-8")
        old = os.environ.get("MC2_MP_TEST_PROTOCOL")
        try:
            os.environ["MC2_MP_TEST_PROTOCOL"] = str(value if args.kind == "protocol" else args.normal_version)
            proc = base.peer_start(str(installs[slot]), str(peer), slot, args.port, args.ticks,
                                   args.timeout, rendered, logs, lobby=rendered)
            # Runs before the install/GPU lease callbacks, including on partial startup failure.
            def finish():
                cleanup_kill = proc.poll() is None
                if cleanup_kill:
                    proc.kill()
                proc.wait()
                (peer / "exit.json").write_text(json.dumps(dict(pid=proc.pid, rc=proc.returncode,
                                                               cleanup_kill=cleanup_kill)), encoding="utf-8")
            logs.callback(finish)
            return proc
        finally:
            if old is None:
                os.environ.pop("MC2_MP_TEST_PROTOCOL", None)
            else:
                os.environ["MC2_MP_TEST_PROTOCOL"] = old

    try:
        with ExitStack() as logs:
            if rendered:
                base.host_lease.acquire("MP refused join proof", timeout_s=120)
                logs.callback(base.host_lease.release)
            for install in dict.fromkeys(installs):
                base.deploy_lease.acquire_lease(str(install), intended_test="MP refused join proof")
                logs.callback(base.deploy_lease.release_lease, str(install))
            processes.append(start(logs, peers[0], 0, host_value))
            if not rendered:
                wait_for(lambda: events(read(peers[0] / "stderr.log"), "connection opened"), "host connection opened")
            processes.append(start(logs, peers[1], 1, guest_value))
            driver = JoiningDriver(peers[:2]) if rendered else None
            if args.ordinary:
                # Stop before Ready/Start: only the two Host/Join clicks are allowed in this control.
                wait_for(lambda: all(events(read(peer / "stderr.log"), "player accepted") for peer in peers[:2]), "control acceptance")
                driver = None
                processes[0].kill(); processes[0].wait()
                wait_for(lambda: events(read(peers[1] / "stderr.log"), "guest reason"), "ordinary peer loss", allow_exited=(0,))
                result = evaluate(out, kind=args.kind, host_value=host_value, guest_value=guest_value, ordinary=True)
            else:
                wait_for(lambda: events(read(peers[1] / "stderr.log"), "guest reason") and
                         events(read(peers[0] / "stderr.log"), "host notice"), "both refusal reasons", allow_exited=(1,), refusal_deadline=True)
                assess_refusal(read(peers[0] / "stderr.log"), read(peers[1] / "stderr.log"), None,
                               kind=args.kind, host_value=host_value, guest_value=guest_value)
                if rendered:
                    driver = None
                    for peer in peers[:2]:
                        with (peer / "lobby.script").open("a", encoding="utf-8") as script:
                            script.write(f"shot {peer / 'refused.tga'}\n")
                    wait_for(lambda: all((peer / "refused.tga").exists() and (peer / "refused.tga").stat().st_size > 18
                                         for peer in peers[:2]), "full-size refusal captures")
                if processes[1].poll() is None:
                    processes[1].kill()
                processes[1].wait()
                processes.append(start(logs, peers[2], 1, host_value))
                if rendered:
                    driver = base.LobbyDriver([peers[0], peers[2]])
                    driver.steps[0] = 2  # the same host is still waiting at Ready
                    driver.listening = True
                wait_for(lambda: all(proc.poll() is not None for proc in (processes[0], processes[2])),
                         "matching pair completion", allow_exited=(0, 1, 2))
                if processes[0].returncode != 0 or processes[2].returncode != 0:
                    raise ValueError("matching pair failed; inspect stderr and session.trace")
                for peer in (peers[0], peers[2]):
                    if "[SHUTDOWN] audio end" not in read(peer / "stderr.log"):
                        raise ValueError("matching pair did not shut down cleanly")
                result = evaluate(out, kind=args.kind, host_value=host_value, guest_value=guest_value, ticks=args.ticks)
                if rendered:
                    result["captures"] = [str(peer / "refused.tga") for peer in peers[:2]]
            result["result"] = "PASS"
    except (ValueError, OSError, RuntimeError) as error:
        result = dict(result="FAIL", error=str(error))
    result.update(host_value=host_value, guest_value=guest_value, kind=args.kind,
                  wall_seconds=round(time.monotonic() - started, 3))
    (out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--install", type=Path, required=True)
    parser.add_argument("--client-install", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--mode", choices=("lobby", "cli"), default="lobby")
    parser.add_argument("--kind", choices=("protocol", "option"), default="protocol")
    parser.add_argument("--ordinary", action="store_true")
    parser.add_argument("--compare-only", action="store_true")
    parser.add_argument("--options-template", type=Path)
    parser.add_argument("--normal-version", type=int, default=12)
    parser.add_argument("--test-version", type=int, default=11)
    parser.add_argument("--repeats", type=int, default=2)
    parser.add_argument("--ticks", type=int, default=900)
    parser.add_argument("--port", type=int, default=23460)
    parser.add_argument("--timeout", type=int, default=1200)
    args = parser.parse_args(argv)
    if (min(args.normal_version, args.test_version) < 8 or max(args.normal_version, args.test_version) > 0xffffffff
            or args.normal_version == args.test_version or args.ticks < 900 or args.repeats < 1
            or args.timeout <= 0 or not 1 <= args.port < 65535):
        parser.error("invalid proof bounds")
    if (args.mode == "lobby" and args.port != 23460) or (args.ordinary and args.mode != "lobby"):
        parser.error("lobby requires port 23460; ordinary control requires lobby mode")
    args.install = args.install.resolve()
    args.client_install = (args.client_install or args.install).resolve()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=args.compare_only)
    values = (args.normal_version, args.test_version) if args.kind == "protocol" else (True, False)
    directions = [(values[0], values[0])] if args.ordinary else [values, values[::-1]]
    runs = []
    for direction, (host_value, guest_value) in enumerate(directions):
        for repeat in range(args.repeats):
            out = args.out / f"direction-{direction}-try-{repeat + 1}"
            if args.compare_only:
                try:
                    result = dict(result="PASS", **evaluate(out, kind=args.kind, host_value=host_value,
                                  guest_value=guest_value, ticks=args.ticks, ordinary=args.ordinary))
                except (ValueError, OSError) as error:
                    result = dict(result="FAIL", error=str(error))
            else:
                result = run_cell(args, out, host_value, guest_value)
            runs.append(result)
    result = dict(result="PASS" if all(run["result"] == "PASS" for run in runs) else "FAIL", runs=runs)
    (args.out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result))
    return 0 if result["result"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())

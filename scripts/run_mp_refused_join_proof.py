#!/usr/bin/env python3
"""Prove that a refused join says why on both PCs and that the host then plays with a matching player (963).

Trigger: code/net/session.*, code/net/runtime.cpp, the lobby in code/mainmenu.cpp.

Each case starts a host, lets one player join that must be refused, reads both reasons, then lets a matching
player join the SAME host process and compares their match steps:
  guest-version     the guest says protocol 11 (row `0 0 protocol 11` in its orders.txt)
  host-version      the host and the matching player say protocol 13, the refused guest is an unchanged game
  option            the guest's own options.cfg holds CpuPhongRetire = FALSE
  host-dies         an ordinary failure: the host is killed after both are in the lobby; no version text may appear
--way lobby drives the real lobby widgets (rendered, holds the card). --way direct uses --host/--join, headless.
host-dies exists for the lobby only: a direct pair starts its match by itself, scripts/run_mp_loopback_proof.py kills that one.

Usage: --install DIR --out NEW_DIR [--client-install DIR] [--case NAME ...] [--way lobby|direct ...]
"""
from __future__ import annotations

import argparse
from contextlib import ExitStack
import json
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_mp_loopback_proof as base  # noqa: E402

GAME_NUMBER = 12          # code/net/session.h protocolVersion
OLDER, NEWER = 11, 13
REASON_LIMIT_S = 5.0      # ACCEPT: both reasons are there this long after the later of the two connections opened
CASES = ("guest-version", "host-version", "option", "host-dies")
WAYS = ("lobby", "direct")
REFUSED = re.compile(r"handshake refused: (.*?)\s*$", re.M)
OPENED = {"lobby": "[COOP_UI] lobby opened ", "direct": "LISTENING\n"}
ENDED_BY_GUEST = "A player tried to join, but their game ended the connection. The message on their PC says why."


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""


def reasons(peer: Path) -> list[str]:
    """What this game told its player about a refusal. The game writes one line per refusal."""
    return REFUSED.findall(read(peer / "stderr.log"))


def is_open(peer: Path, way: str) -> bool:
    return OPENED[way] in read(peer / ("stderr.log" if way == "lobby" else "session.trace"))


def versions(own: int, other: int) -> str:
    return (f"The two players have different versions of the game (this PC: {own}, other PC: {other}). "
            "Install the same version on both PCs.")


def option(own: str, other: str) -> str:
    return (f"CpuPhongRetire is {own} on this PC and {other} on the other PC. "
            "Set the same value in options.cfg on both PCs, then restart the game.")


def expected(case: str) -> tuple[list[str], list[str]]:
    """The texts that are right on the host and on the guest."""
    if case == "guest-version":
        return ["A player tried to join. " + versions(GAME_NUMBER, OLDER)], [versions(OLDER, GAME_NUMBER)]
    if case == "host-version":
        return ["A player tried to join. " + versions(NEWER, GAME_NUMBER)], [versions(GAME_NUMBER, NEWER)]
    # Both compare. When the guest is first, its message reaches the host only as an ended connection.
    return ["A player tried to join. " + option("TRUE", "FALSE"), ENDED_BY_GUEST], [option("FALSE", "TRUE")]


def judge_refusal(case: str, host: list[str], guest: list[str], opened: float, seen: tuple) -> list[str]:
    """Faults of one refused join. `opened`: the later connection; `seen`: when the host's and the guest's reason appeared."""
    faults = []
    for name, lines, right, at in zip(("host", "guest"), (host, guest), expected(case), seen):
        if not lines:
            faults.append(f"the {name} gave no reason")
        elif len(lines) != 1 or lines[0] not in right:
            faults.append(f"the {name} said {lines}, expected one of {right}")
        elif at is None or at - opened > REASON_LIMIT_S:
            faults.append(f"the {name}'s reason took {'unknown' if at is None else round(at - opened, 2)} s, limit {REASON_LIMIT_S} s")
    return faults


def judge_ordinary(guest_log: str) -> list[str]:
    """Faults of a guest whose host died: it has to say that the other player is gone and nothing about versions."""
    faults = []
    if "[COOP_UI] lobby error: MP peer disconnected" not in guest_log:
        faults.append("the guest did not report the lost host")
    if "handshake refused" in guest_log or "different versions" in guest_log:
        faults.append("an ordinary failure was reported as a refusal")
    return faults


def options_with(text: str, value: str) -> str:
    """options.cfg with CpuPhongRetire set once, in its [MechCommander2] block."""
    lines = [line for line in text.splitlines() if not re.match(r"\s*b\s+CpuPhongRetire\s*=", line)]
    at = next((i for i, line in enumerate(lines) if line.strip().lower() == "[mechcommander2]"), None)
    if at is None:
        raise ValueError("the install's options.cfg has no [MechCommander2] block")
    lines.insert(at + 1, f"b CpuPhongRetire = {value}")
    return "\n".join(lines) + "\n"


def prepare(peer: Path, install: Path, case: str, role: str, ticks: int) -> None:
    """role: host, refused or player. The matching player has everything like the host."""
    peer.mkdir()
    slot = 0 if role == "host" else 1
    orders = base.fixture_orders(slot, ticks, 0)
    if case == "guest-version" and role == "refused":
        orders.insert(0, f"0 0 protocol {OLDER}")
    if case == "host-version" and role != "refused":
        orders.insert(0, f"0 0 protocol {NEWER}")
    (peer / "orders.txt").write_text("\n".join(orders) + "\n", encoding="utf-8")
    if case == "option":
        source = install / "options.cfg"
        if not source.is_file():
            raise ValueError(f"{source} is missing: start the game once in this install")
        # Written for every game of this case, so that the install's own value does not matter.
        text = source.read_text(encoding="latin-1")
        (peer / "options.cfg").write_text(options_with(text, "FALSE" if role == "refused" else "TRUE"), encoding="latin-1")


class Pair:
    """The games of one case; every wait ends when a game that has to live ends or the time is over."""
    def __init__(self, args, way: str, out: Path, logs: ExitStack):
        self.args, self.way, self.out, self.logs = args, way, out, logs
        self.deadline = time.monotonic() + args.timeout
        self.running = {}
        logs.callback(self.end_all)

    def start(self, peer: Path, slot: int, install: Path):
        self.running[peer] = base.peer_start(str(install), str(peer), slot, self.args.port, self.args.ticks, self.args.timeout,
                                             self.way == "lobby", self.logs, lobby=self.way == "lobby")
        return self.running[peer]

    def end(self, peer: Path) -> None:
        proc = self.running.pop(peer)
        killed = proc.poll() is None
        if killed:
            proc.kill()
        proc.wait()
        (peer / "exit.json").write_text(json.dumps(dict(pid=proc.pid, rc=proc.returncode, ended_by_proof=killed)), encoding="utf-8")

    def end_all(self) -> None:
        for peer in list(self.running):
            self.end(peer)

    def wait(self, check, what: str, needs=(), step=lambda: None, limit: float | None = None):
        until = min(self.deadline, time.monotonic() + limit) if limit else self.deadline
        while True:
            step()
            if check():
                return time.monotonic()
            for peer in needs:
                if self.running[peer].poll() is not None:
                    raise ValueError(f"{peer.name} ended before {what}; see {peer / 'stderr.log'}")
            if time.monotonic() >= until:
                if limit:
                    return None
                raise ValueError(f"no {what} in time")
            time.sleep(0.02)


def refuse_once(pair: Pair, case: str, host: Path, guest: Path, driver) -> dict:
    step = driver.pump if driver else lambda: None
    opened = pair.wait(lambda: is_open(guest, pair.way) and is_open(host, pair.way), "open connection on both sides", (host,), step)
    seen = {}

    def look():
        for peer in (host, guest):
            if peer not in seen and reasons(peer):
                seen[peer] = time.monotonic()
    pair.wait(lambda: len(seen) == 2, "both reasons", (host,), look, limit=4 * REASON_LIMIT_S)
    faults = judge_refusal(case, reasons(host), reasons(guest), opened, (seen.get(host), seen.get(guest)))
    if pair.way == "lobby":
        pictures = []
        for peer in (host, guest):   # the owner reads the words: one picture of each window
            target = peer / "refused.tga"
            pictures.append(target)
            with (peer / "lobby.script").open("a", encoding="utf-8") as script:
                script.write(f"shot {target}\n")
        if pair.wait(lambda: all(p.exists() and p.stat().st_size for p in pictures), "lobby pictures", (host,), limit=20) is None:
            faults.append("a picture of the lobby is missing")
    else:
        pair.wait(lambda: pair.running[guest].poll() is not None, "end of the refused game", (host,), limit=30)
        if pair.running[guest].poll() != 3:
            faults.append(f"the refused game ended with {pair.running[guest].poll()}, expected 3")
    if faults:
        raise ValueError("; ".join(faults))
    return dict(host=reasons(host)[0], guest=reasons(guest)[0], host_s=round(seen[host] - opened, 2), guest_s=round(seen[guest] - opened, 2))


def play_after(pair: Pair, host: Path, player: Path, args) -> dict:
    if pair.way == "lobby":
        driver = base.LobbyDriver([host, player])
        driver.steps, driver.listening = [2, 0], True   # this host already pressed Multiplayer and Host
    else:
        driver = None
    pair.start(player, 1, args.client_install)
    both = [pair.running[host], pair.running[player]]
    pair.wait(lambda: all(proc.poll() is not None for proc in both), "end of the match", step=driver.pump if driver else lambda: None)
    if driver and driver.steps != [4, 3]:
        raise ValueError(f"the lobby of the matching player was not completed: {driver.steps}")
    if any(proc.returncode for proc in both):
        raise ValueError(f"the match after the refusal failed: {[proc.returncode for proc in both]}")
    if reasons(player) or len(reasons(host)) != 1:
        raise ValueError("the matching player was refused")
    return base.compare_traces(host, player, args.ticks)


def run_case(args, case: str, way: str) -> dict:
    out = args.out / f"{case}-{way}"
    result = dict(case=case, way=way, result="FAIL")
    began = time.monotonic()
    try:
        out.mkdir(parents=True)
        host, guest, player = out / "host", out / "refused", out / "player"
        for peer, role, install in ((host, "host", args.install), (guest, "refused", args.client_install), (player, "player", args.client_install)):
            prepare(peer, install, case, role, args.ticks)
        with ExitStack() as logs:
            if way == "lobby":
                base.host_lease.acquire("mp refused join proof", timeout_s=args.lease_wait)
                logs.callback(base.host_lease.release)
            for install in dict.fromkeys((args.install, args.client_install)):
                base.deploy_lease.acquire_lease(str(install), intended_test="mp refused join proof")
                logs.callback(base.deploy_lease.release_lease, str(install))
            pair = Pair(args, way, out, logs)   # ends its games before the leases go back
            driver = base.LobbyDriver([host, guest]) if way == "lobby" else None
            pair.start(host, 0, args.install)
            if way == "direct":
                pair.wait(lambda: is_open(host, way), "open host", (host,))
            pair.start(guest, 1, args.client_install)
            if case == "host-dies":
                pair.wait(lambda: "[COOP_UI] Ready " in read(guest / "stderr.log"), "guest in the lobby", (host, guest), driver.pump)
                pair.end(host)
                pair.wait(lambda: "[COOP_UI] lobby error: " in read(guest / "stderr.log"), "message about the lost host", (guest,))
                faults = judge_ordinary(read(guest / "stderr.log"))
                if faults:
                    raise ValueError("; ".join(faults))
            else:
                result["refusal"] = refuse_once(pair, case, host, guest, driver)
                pair.end(guest)
                result["match"] = play_after(pair, host, player, args)
        result["result"] = "PASS"
    except (ValueError, OSError, RuntimeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    result["wall_seconds"] = round(time.monotonic() - began, 1)
    return result


def arguments(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--install", type=Path, required=True)
    ap.add_argument("--client-install", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--case", choices=CASES, action="append")
    ap.add_argument("--way", choices=WAYS, action="append")
    ap.add_argument("--ticks", type=int, default=900)
    ap.add_argument("--port", type=int, default=23480, help="--way direct only: the lobby uses the game's own port")
    ap.add_argument("--timeout", type=int, default=900, help="seconds for one case")
    ap.add_argument("--lease-wait", type=int, default=600)
    args = ap.parse_args(argv)
    if args.ticks < 900:
        ap.error("--ticks must be at least 900")
    args.install = args.install.resolve()
    args.client_install = (args.client_install or args.install).resolve()
    args.out = args.out.resolve()
    args.rows = [(case, way) for case in dict.fromkeys(args.case or CASES) for way in dict.fromkeys(args.way or WAYS)
                 if (case, way) != ("host-dies", "direct")]
    if not args.rows:
        ap.error("host-dies needs --way lobby")
    return args


def main(argv=None) -> int:
    args = arguments(argv)
    args.out.mkdir(parents=True, exist_ok=False)
    rows = [run_case(args, case, way) for case, way in args.rows]
    result = dict(result="PASS" if all(row["result"] == "PASS" for row in rows) else "FAIL", rows=rows)
    (args.out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))
    return 0 if result["result"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())

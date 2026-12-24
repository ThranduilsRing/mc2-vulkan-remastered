#!/usr/bin/env python3
"""A stopped two-player lobby match goes back to the menu and says why (227). Trigger: code/net/, code/mechcmd2_frame.cpp, code/mainmenu.cpp.

Two rendered off-screen games meet in the real lobby (run_mp_loopback_proof.py drives the menu). At --at-tick one thing happens:
  --stop kill-host | kill-client   that process is killed; the other one must name the lost connection
  --stop leave-host | leave-client that player presses Esc and clicks Leave; the other one must read "left"
  --stop desync                    the client's checksum is falsified; both must say the games no longer matched
  --hold options | question        nothing stops: the client holds Ctrl+O, or leaves the Leave question open, for --hold-seconds and the
                                   host's steps must keep their pace
The verdict of a stop is the row `[MP_STOP v1] at_menu reason=<id> ...` of a game that is still alive, and alive 10 s later. An exit code is
a failure here. --rematch N then starts a new match between one used process and a freshly started one: N equal steps, no old order.
"""
from __future__ import annotations

import argparse
from contextlib import ExitStack
import json
from pathlib import Path
import re
import sys
import time
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_mp_loopback_proof as base  # noqa: E402
from smoke_lib import deploy_lease, host_lease  # noqa: E402

ROW = re.compile(r"^\[MP_STOP v1\] at_menu reason=(\S+) ms=(\d+) flag=(\d) inventory=(\d+)/(\d+) force=(\d+)/(\d+) log=(.*)$", re.M)
# what each stop must show: (host, client); None = that process is dead
EXPECT = {"kill-host": (None, "lost"), "kill-client": ("lost", None), "leave-host": ("self", "left"), "leave-client": ("left", "self"),
          "desync": ("desync", "desync")}
# ACCEPT says 35 s and 2 s; these limits only end a run that will never answer. The measured seconds are in result.json.
LIMIT_S = {"lost": 60.0, "left": 15.0, "self": 15.0, "desync": 15.0}
STAYS_ALIVE_S = 10.0
SETUP_LIMIT_S = 600.0   # two cold rendered games up to the first step
TICK_CAP = 1_000_000    # --ticks counts for the whole process, so a used process must not run out of it in its second match


def stop_verdict(want: str, rc: int | None, text: str, waited: float, exists=lambda path: Path(path).is_file()) -> tuple[str, str]:
    """(WAIT | PASS | FAIL, detail) of one game that must be back at the menu: its exit code so far, the log rows since the stop."""
    if rc is not None:
        return "FAIL", f"the game ended with code {rc} and did not go back to the menu"
    rows = ROW.findall(text)
    if not rows:
        if base.STOP_ROW in text:
            return "FAIL", "unreadable [MP_STOP v1] row"
        return ("FAIL", f"no [MP_STOP v1] row after {waited:.0f} s") if waited > LIMIT_S[want] else ("WAIT", "")
    if len(rows) > 1:
        return "FAIL", f"{len(rows)} [MP_STOP v1] rows for one stop"
    reason, ms, flag, inv_before, inv_now, force_before, force_now, log = rows[0]
    if reason != want:
        return "FAIL", f"the menu says {reason}, not {want}"
    if flag != "0":
        return "FAIL", "justStartMission is still set: the next lost solo mission would close the game"
    if (inv_before, force_before) != (inv_now, force_now):
        return "FAIL", f"the stop changed the campaign: inventory {inv_before} -> {inv_now}, force group {force_before} -> {force_now}"
    if not exists(log):
        return "FAIL", f"the named log does not exist: {log}"
    return "PASS", f"reason={reason} ms={ms}"


def gap_verdict(samples: list[tuple[int, float]], begin: float, end: float) -> dict:
    """samples: (step, wall second) of the other player. A stopped step = more than 1 s without a new one; a loaded PC slows both parts alike."""
    def longest(lo, hi):
        times = [lo] + [at for _, at in samples if lo <= at <= hi] + [hi]
        return max(b - a for a, b in zip(times, times[1:]))
    before, during = longest(max(samples[0][1], begin - (end - begin)), begin), longest(begin, end)
    steps = [step for step, at in samples if begin <= at <= end]
    ok = len(steps) > 1 and (during <= 1.0 or during <= 1.5 * before)
    return dict(result="PASS" if ok else "FAIL", longest_gap_before_s=round(before, 3), longest_gap_held_s=round(during, 3),
                steps_while_held=steps[-1] - steps[0] if len(steps) > 1 else 0)


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""


def steps_of(peer: Path, trace: str = "session.trace") -> int:
    rows = [line for line in read(peer / trace).splitlines(keepends=True) if line.startswith("H ") and line.endswith("\n")]
    return int(rows[-1].split()[1]) if rows else 0


class Key:
    """Real input through the game's script file."""
    def __init__(self, peer: Path):
        self.peer = peer

    def write(self, *lines: str) -> None:
        with (self.peer / "lobby.script").open("a", encoding="utf-8") as script:
            script.write("\n".join(lines) + "\n")

    def region(self, name: str) -> tuple[float, float] | None:
        for line in reversed(base.since_stop(read(self.peer / "stderr.log")).splitlines()):
            if line.startswith(f"[COOP_UI] {name} "):
                x, y = map(float, line.split()[-2:])
                return x, y
        return None

    def question(self, pump) -> None:
        """Esc until the Leave question is on screen: during the intro film the first press only skips."""
        for _ in range(4):
            self.write("key Escape")
            until = time.monotonic() + 15
            while time.monotonic() < until:
                if self.region("Leave"):
                    return
                pump()
        raise ValueError(f"{self.peer.name}: Esc did not bring up the Leave question")

    def click(self, name: str) -> None:
        x, y = self.region(name)
        self.write(f"click {x} {y}")


class Pair:
    def __init__(self, args, out: Path, logs):
        self.args, self.out, self.logs = args, out, logs
        self.peers, self.procs, self.all = [None, None], [None, None], []
        self.watch = base.CardWatch(TICK_CAP, SETUP_LIMIT_S * 3, True)

    def start(self, slot: int, name: str, forced: int, steps: int) -> None:
        peer = self.out / name
        peer.mkdir(parents=True)
        self.orders(peer, slot, forced, steps)
        self.peers[slot] = peer
        install = self.args.install if slot == 0 else self.args.client_install
        self.procs[slot] = base.peer_start(str(install), str(peer), slot, 23460, TICK_CAP, 3600, True, self.logs, lobby=True, wall_clock=False)
        self.all.append((peer, self.procs[slot]))

    @staticmethod
    def orders(peer: Path, slot: int, forced: int, steps: int) -> None:
        (peer / "orders.txt").write_text("\n".join(base.fixture_orders(slot, steps, forced)) + "\n", encoding="utf-8")

    def pump(self) -> None:
        self.watch.beat(base.log_bytes(self.peers))
        time.sleep(0.1)

    def play(self, driver, until_step: int, samples=None, traces=("session.trace", "session.trace")) -> None:
        """Menu to match, then until both games have made `until_step` steps (traces: each game's trace of this match)."""
        began = time.monotonic()
        while min(steps_of(peer, trace) for peer, trace in zip(self.peers, traces)) < until_step or not driver.menu_done():
            driver.pump()
            for peer, proc in zip(self.peers, self.procs):
                if proc.poll() is not None:
                    raise ValueError(f"{peer.name} ended with code {proc.returncode} before step {until_step}: {base.stop_reason(peer)}")
            if time.monotonic() - began > SETUP_LIMIT_S:
                raise ValueError(f"step {until_step} not reached in {SETUP_LIMIT_S:.0f} s; menu steps {driver.steps}")
            if samples is not None:
                samples.append((steps_of(self.peers[0]), time.monotonic()))
            self.pump()

    def await_menu(self, stop: str, happened: float) -> dict:
        found = {}
        want = {slot: reason for slot, reason in enumerate(EXPECT[stop]) if reason}
        while len(found) < len(want):
            for slot, reason in want.items():
                if slot in found:
                    continue
                waited = time.monotonic() - happened
                state, detail = stop_verdict(reason, self.procs[slot].poll(), read(self.peers[slot] / "stderr.log"), waited)
                if state == "FAIL":
                    raise ValueError(f"{self.peers[slot].name}: {detail}")
                if state == "PASS":
                    found[slot] = dict(detail=detail, seconds=round(waited, 2))
            self.pump()
        until = time.monotonic() + STAYS_ALIVE_S
        while time.monotonic() < until:
            for slot in want:
                if self.procs[slot].poll() is not None:
                    raise ValueError(f"{self.peers[slot].name} ended with code {self.procs[slot].returncode} after it had shown the menu")
            self.pump()
        return {self.peers[slot].name: row for slot, row in found.items()}


def run(args, out: Path) -> dict:
    result, pair = {}, None
    try:
        with ExitStack() as logs:
            if other := base.other_program([args.install, args.client_install]):
                raise ValueError(other)
            host_lease.acquire("mp lobby stop proof", timeout_s=args.lease_wait)
            logs.callback(host_lease.release)
            for install in dict.fromkeys((args.install, args.client_install)):
                deploy_lease.acquire_lease(str(install), intended_test="mp lobby stop proof")
                logs.callback(deploy_lease.release_lease, str(install))
            pair = Pair(args, out, logs)
            forced = args.at_tick if args.stop == "desync" else 0
            for slot, name in enumerate(("host", "client")):
                pair.start(slot, name, forced, args.at_tick + 3000)
            samples: list[tuple[int, float]] = []
            driver = base.LobbyDriver(pair.peers)
            pair.play(driver, args.at_tick - (30 if forced else 0), samples)
            if args.hold:
                result.update(hold(pair, args, samples))
            else:
                happened = time.monotonic()
                actor = {"host": 0, "client": 1}.get(args.stop.rsplit("-", 1)[-1])
                if args.stop.startswith("kill"):
                    pair.procs[actor].kill()
                elif args.stop.startswith("leave"):
                    key = Key(pair.peers[actor])
                    key.question(pair.pump)
                    happened = time.monotonic()
                    key.write(f"shot {out / 'leave-question.tga'}", "wait 10")
                    key.click("Leave")
                result["menu"] = pair.await_menu(args.stop, happened)
                shown = [slot for slot, reason in enumerate(EXPECT[args.stop]) if reason]
                for slot in shown:
                    Key(pair.peers[slot]).write(f"shot {out / ('menu-' + pair.peers[slot].name + '.tga')}", "wait 10")
                pictures = [out / ("menu-" + pair.peers[slot].name + ".tga") for slot in shown]
                until = time.monotonic() + 15   # a game that is killed next (the rematch) must have written its picture first
                while time.monotonic() < until and not all(path.exists() for path in pictures):
                    pair.pump()
                if args.rematch:
                    result["rematch"] = rematch(pair, args, shown[0])
            result["result"] = "PASS" if result.get("hold", {}).get("result", "PASS") == "PASS" else "FAIL"
    except (ValueError, OSError, RuntimeError) as error:
        result.update(result="FAIL", error=str(error))
    finally:
        for peer, proc in pair.all if pair else []:   # only the games this run started
            alive = proc.poll() is None
            if alive:
                proc.kill()
            proc.wait()
            (peer / "exit.json").write_text(json.dumps(dict(rc=proc.returncode, pid=proc.pid, closed_by_runner=alive)), encoding="utf-8")
    return result


def hold(pair: Pair, args, samples) -> dict:
    key = Key(pair.peers[1])
    if args.hold == "options":
        key.write("keydown Left Ctrl", "keydown O")
        shown, release = "OptionsRefused", lambda: key.write("keyup O", "keyup Left Ctrl")
    else:
        key.question(pair.pump)
        shown, release = "Leave", lambda: key.click("Stay")
    begin = time.monotonic()
    while time.monotonic() - begin < args.hold_seconds:
        samples.append((steps_of(pair.peers[0]), time.monotonic()))
        for peer, proc in zip(pair.peers, pair.procs):
            if proc.poll() is not None:
                raise ValueError(f"{peer.name} ended while the key was held: {base.stop_reason(peer)}")
        pair.pump()
    if not key.region(shown):
        raise ValueError(f"no [COOP_UI] {shown} row: the input did not reach the game, so this run proves nothing")
    release()
    changes = [samples[0]] + [now for before, now in zip(samples, samples[1:]) if now[0] != before[0]]
    return {"hold": gap_verdict(changes, begin, begin + args.hold_seconds)}


def rematch(pair: Pair, args, used: int) -> dict:
    """One process that has played, one that has not: two used ones would hide what the first match left behind."""
    fresh = 1 - used
    old = pair.procs[fresh]
    if old.poll() is None:
        old.kill()
    old.wait()
    left = EXPECT[args.stop][used] == "self"    # the player who left gets no window to close
    Pair.orders(pair.peers[used], used, 0, args.rematch)
    pair.start(fresh, f"{'host' if fresh == 0 else 'client'}-2", 0, args.rematch)
    earlier = steps_of(pair.peers[used])
    began = time.monotonic()
    driver = base.LobbyDriver(pair.peers, dismiss=() if left else (used,))
    # The used game writes match 2 to its own trace (session-2.trace) once it opens it; the fresh game's first match is session.trace.
    traces = [base.trace_name(2) if slot == used else base.trace_name(1) for slot in (0, 1)]
    while not (pair.peers[used] / traces[used]).exists():
        driver.pump()
        if pair.procs[used].poll() is not None or pair.procs[fresh].poll() is not None or time.monotonic() - began > SETUP_LIMIT_S:
            raise ValueError(f"the second match did not start; menu steps {driver.steps}, first match had {earlier} steps")
        pair.pump()
    pair.play(driver, args.rematch, traces=traces)
    # Both games still play: compare a copy that ends at a whole row.
    copies = []
    for peer, trace in zip(pair.peers, traces):
        copy = pair.out / f"{peer.name}-match2"
        copy.mkdir()
        text = read(peer / trace)
        (copy / "session.trace").write_text(text[:text.rfind("\n") + 1], encoding="utf-8")
        copies.append(copy)
    return base.compare_traces(*copies, args.rematch, max_extra=TICK_CAP)


def arguments(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--install", required=True, type=Path)
    ap.add_argument("--client-install", type=Path)
    ap.add_argument("--out", required=True, type=Path)
    what = ap.add_mutually_exclusive_group(required=True)
    what.add_argument("--stop", choices=tuple(EXPECT))
    what.add_argument("--hold", choices=("options", "question"))
    ap.add_argument("--at-tick", type=int, default=600)
    ap.add_argument("--hold-seconds", type=float, default=20)
    ap.add_argument("--rematch", type=int, default=0, help="steps of a second match between a used and a freshly started game")
    ap.add_argument("--repeat", type=int, default=1)
    ap.add_argument("--lease-wait", type=int, default=120)
    args = ap.parse_args(argv)
    if args.at_tick < 64 or args.repeat < 1 or args.hold_seconds <= 0 or args.rematch < 0 or (args.rematch and (args.hold or args.rematch < 64)):
        ap.error("--at-tick and --rematch take 64 steps or more; --rematch needs --stop")
    args.install = args.install.resolve()
    args.client_install = (args.client_install or args.install).resolve()
    args.out = args.out.resolve()
    return args


def main() -> int:
    args = arguments()
    args.out.mkdir(parents=True)
    runs = [run(args, args.out / f"run{index + 1}") for index in range(args.repeat)]
    result = dict(result="PASS" if all(row["result"] == "PASS" for row in runs) else "FAIL", what=args.stop or f"hold-{args.hold}", runs=runs)
    (args.out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result))
    return 0 if result["result"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())

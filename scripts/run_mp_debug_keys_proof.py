#!/usr/bin/env python3
"""Developer keys do nothing in a two-player match (961). Trigger: code/match_keys.*, code/mission_update.cpp, code/missiongui_*.cpp, code/net/.

  --case keys         two rendered off-screen games meet in the real lobby; after the film and step 60 one of them presses every key of KEYS
                      (or only --keys a,b). green: one refused row per key, picture keys still act, 900 more equal steps.
                      red (old build, one key at a time): the match must stop with a difference, for stop_steps with the 120 s stall.
  --case braindead    a headless pair, `-braindead 1` on the client only. green: equal steps; red: a difference.
  --case solo         the same keys alone in mc2_01, --last win or --last lose (each of them ends the mission): one `used` row per key.

The row of the game: `[DEV_KEY v1] key=<id> result=used|refused step=<n>`. Real keyboard events are not sent: Alt+D and Alt+Shift+C of
gameosmain.cpp are covered by tests/unit/test_gameos_debug_keys.cpp only. Old builds write no rows, so red needs only the difference.
"""
from __future__ import annotations

import argparse
from contextlib import ExitStack, contextmanager
import json
from pathlib import Path
import re
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_mp_loopback_proof as base  # noqa: E402
from run_mp_solo_then_match_proof import SoloDriver, append, hash_rows, logs_text, read  # noqa: E402

ALL = ("Left Ctrl", "Left Alt", "Left Shift")
# id of the row -> (modifiers, key). The order is the order of pressing: a key that can end a solo mission comes late.
KEYS = {
    "frame_rate": (("Left Alt",), "F"), "camera_angle": (("Left Ctrl",), "Y"),
    "mission_save": (ALL, "X"), "mission_load": (ALL, "Z"),
    "collisions": (("Left Ctrl",), "X"), "sensors": (("Left Ctrl",), "N"), "resources": (ALL, "P"),
    "recalc_water": (("Left Ctrl", "Left Alt"), "W"), "stop_steps": (("Left Ctrl",), "R"),
    "damage_selected": (ALL, "1"), "repair_target": (("Left Alt",), "4"), "disable_target": (("Left Alt",), "0"),
    "never_end": (ALL, "C"), "kill_enemies": (ALL, "K"), "win": (ALL, "W"), "lose": (ALL, "L"),
}
PICTURE = ("frame_rate", "camera_angle")   # these act in a match too
EACH_FRAME = ("stop_steps", "damage_selected")   # act again on every frame that they are held: 5 frames, not 20
ROW = re.compile(r"^\[DEV_KEY v1\] key=(\S+) result=(\S+)(?: step=(\d+))?\s*$", re.M)
STOPPED = ("[MP_DESYNC]", "STOP ")
APART = 60       # steps between two keys: mission_update.cpp ignores its keys for 50 steps after one of them
AFTER = 900      # equal steps after the last key
SETUP_LIMIT_S = 600.0
RED_LIMIT_S = 240.0
TICK_CAP = 1_000_000


def chord_script(name: str) -> list[str]:
    modifiers, key = KEYS[name]
    hold = [f"key {key}"] if name in EACH_FRAME else [f"keydown {key}", "wait 20", f"keyup {key}"]
    return [f"keydown {m}" for m in modifiers] + ["wait 2"] + hold + [f"keyup {m}" for m in reversed(modifiers)] + ["wait 4"]


def rows_verdict(text: str, pressed, match: bool) -> str:
    """'' or what is wrong with the rows of the game whose player pressed `pressed`."""
    rows = [(key, result) for key, result, _ in ROW.findall(text)]
    for key in pressed:
        want = "used" if not match or key in PICTURE else "refused"
        found = [result for name, result in rows if name == key]
        # Solo presses stop_steps twice: off and on again.
        count = 2 if key == "stop_steps" and not match else 1
        if found != [want] * count:
            return f"{key}: rows {found}, expected {count} x {want}"
    extra = sorted({name for name, _ in rows} - set(pressed))
    return f"rows of keys nobody pressed: {extra}" if extra else ""


def stop_row(peers) -> str:
    return next((line for peer in peers for line in read(peer / "session.trace").splitlines() if line.startswith(STOPPED)), "")


def first_difference(peers) -> int | None:
    host, client = (hash_rows(peer) for peer in peers)
    return next((int(a.split()[1]) for a, b in zip(host, client) if a != b), None)


@contextmanager
def launching(change):
    """The loopback runner starts the game; `change(argv, env)` edits what this proof needs otherwise."""
    spawn = base.nofocus.spawn

    def launch(argv, **kw):
        argv = list(argv)
        change(argv, kw["env"])
        return spawn(argv, **kw)
    base.nofocus.spawn = launch
    try:
        yield
    finally:
        base.nofocus.spawn = spawn


def start(install: Path, peer: Path, slot: int, logs: ExitStack, *, solo: bool = False):
    peer.mkdir(parents=True)
    orders = [] if solo else base.fixture_orders(slot, 6000, 0)
    (peer / "orders.txt").write_text("\n".join(orders) + "\n", encoding="utf-8")
    (peer / "commands.txt").write_text("", encoding="utf-8")
    (peer / "saves").mkdir()

    def change(argv, env):
        env.update(MC2_UI_COMMAND_FILE=str(peer / "commands.txt"))
        if solo:
            env.pop("MC2_BOOT_TO_SCREEN", None)   # --mission starts it, no lobby
    with launching(change):
        return base.peer_start(str(install), str(peer), slot, 23460, TICK_CAP, 3600, True, logs, lobby=True)


class Player(SoloDriver):
    """One game's script file and command channel."""
    def steps(self) -> int:
        rows = hash_rows(self.peer)
        return int(rows[-1].split()[1]) if rows else 0

    def leave_film(self) -> None:
        """Esc only while the film runs: outside a film it would open the Leave question of 227."""
        if self.status()["movie"]:
            append(self.peer / "lobby.script", "key Escape")
            self.wait_movie(0)

    def point_at_own_mech(self) -> None:
        ids = re.findall(r"\[id=(\d+) name=.*? class=(\S+) ", self.command("list player"))
        for part in [part for part, kind in ids if "MECH" in kind.upper()]:
            spot = re.search(r"screen=\((-?\d+),(-?\d+)\) w=(-?[\d.]+)", self.command(f"hover {part}"))
            if spot and 40 < int(spot[1]) < 760 and 40 < int(spot[2]) < 430 and float(spot[3]) > 0:
                append(self.peer / "lobby.script", f"move {spot[1]} {spot[2]}\nwait 20")
                return
        raise ValueError(f"no own mech on the screen to point at: {ids}")

    def press(self, name: str, rows: bool) -> None:
        if name in ("repair_target", "disable_target"):
            self.point_at_own_mech()
        elif name == "damage_selected":
            self.command("select all")
        before = len(ROW.findall(logs_text(self.peer)))
        for _ in range(3 if rows else 1):   # a press between two steps of a waiting game reaches no check
            mark = f"mark pressed-{name}-{time.monotonic_ns()}"
            append(self.peer / "lobby.script", "\n".join([*chord_script(name), mark]))
            self.wait(lambda: f"cmd={mark}" in logs_text(self.peer), f"the script pressed {name}")
            until = time.monotonic() + 10
            while rows and time.monotonic() < until:
                if len(ROW.findall(logs_text(self.peer))) > before:
                    return
                time.sleep(0.1)
        if rows:
            raise ValueError(f"{name}: no [DEV_KEY v1] row, so the key never reached its check")


def finish(started) -> None:
    for peer, proc in started:   # only the games this run started
        alive = proc.poll() is None
        if alive:
            proc.kill()
        proc.wait()
        (peer / "exit.json").write_text(json.dumps(dict(rc=proc.returncode, pid=proc.pid, closed_by_runner=alive)), encoding="utf-8")


def card(args, logs: ExitStack) -> None:
    if other := base.other_program([args.install, args.client_install]):
        raise ValueError(other)
    base.host_lease.acquire("mp debug keys proof", timeout_s=args.lease_wait)
    logs.callback(base.host_lease.release)
    for install in dict.fromkeys((args.install, args.client_install)):
        base.deploy_lease.acquire_lease(str(install), intended_test="mp debug keys proof")
        logs.callback(base.deploy_lease.release_lease, str(install))


def run_keys(args, out: Path) -> dict:
    result, started = dict(pressed=args.keys, side=args.side), []
    try:
        with ExitStack() as logs:
            card(args, logs)
            logs.callback(finish, started)   # the games end before the card is given back
            peers = [out / "host", out / "client"]
            for slot, peer in enumerate(peers):
                started.append((peer, start((args.install, args.client_install)[slot], peer, slot, logs)))
            watch = base.CardWatch(TICK_CAP, 3 * SETUP_LIMIT_S, True)
            menu = base.LobbyDriver(peers)
            slot = 0 if args.side == "host" else 1
            player = Player(peers[slot], started[slot][1], time.monotonic() + 2 * SETUP_LIMIT_S)

            def both_reach(step: int, limit: float) -> bool:
                """False: the match stopped first."""
                until = time.monotonic() + limit
                while min(len(hash_rows(peer)) for peer in peers) < step:
                    menu.pump()
                    if stop_row(peers) or any(proc.poll() is not None for _, proc in started):
                        return False
                    if time.monotonic() > until:
                        raise ValueError(f"step {step} not reached in {limit:.0f} s; menu steps {menu.steps}")
                    watch.beat(base.log_bytes(peers))
                    time.sleep(0.1)
                return True

            green = args.expect == "green"
            if not both_reach(1, SETUP_LIMIT_S):
                raise ValueError(f"the match stopped before the first key: {stop_row(peers)}")
            player.leave_film()
            going = both_reach(player.steps() + APART, SETUP_LIMIT_S)
            for name in args.keys:
                if not going:
                    break
                player.press(name, rows=green)
                going = both_reach(player.steps() + APART, SETUP_LIMIT_S if green else RED_LIMIT_S)
            going = going and both_reach(player.steps() + AFTER, SETUP_LIMIT_S if green else RED_LIMIT_S)
            result.update(first_difference=first_difference(peers), stop=stop_row(peers), steps=[len(hash_rows(peer)) for peer in peers])
            if not green:
                broke = "stalled" in result["stop"] if args.keys == ["stop_steps"] else (
                    result["first_difference"] is not None or "[MP_DESYNC]" in result["stop"])
                if going or not broke:
                    raise ValueError(f"red refuted: the key did not break the match ({result['stop'] or 'no stop'})")
            else:
                if not going:
                    raise ValueError(f"the match stopped: {result['stop']}")
                if wrong := rows_verdict(logs_text(peers[slot]), args.keys, match=True):
                    raise ValueError(wrong)
                if wrong := rows_verdict(logs_text(peers[1 - slot]), (), match=True):
                    raise ValueError(f"the other game: {wrong}")
                result["compared"] = compare_live(peers, out)
            result["result"] = "PASS"
    except (ValueError, OSError, RuntimeError) as error:
        result.update(result="FAIL", error=str(error))
    return result


def compare_live(peers, out: Path) -> dict:
    """Both games still play: compare copies that end at a whole row."""
    copies = []
    for peer in peers:
        copy = out / f"{peer.name}-compared"
        copy.mkdir()
        text = read(peer / "session.trace")
        (copy / "session.trace").write_text(text[:text.rfind("\n") + 1], encoding="utf-8")
        copies.append(copy)
    return base.compare_traces(*copies, min(len(hash_rows(copy)) for copy in copies), max_extra=TICK_CAP)


def run_braindead(args, out: Path) -> dict:
    def change(argv, env):
        if "--join" in argv:
            argv += ["-braindead", "1"]
    pair = base.arguments(["--install", str(args.install), "--client-install", str(args.client_install), "--out", str(out), "--ticks", str(AFTER)])
    with launching(change):
        row = base.run_pair(pair, out / "pair")
    peers = [out / "pair/host", out / "pair/client"]
    result = dict(first_difference=first_difference(peers), stop=stop_row(peers), pair=row["result"], error=row.get("error", ""))
    ok = row["result"] == "PASS" if args.expect == "green" else result["first_difference"] is not None
    return dict(result, result="PASS" if ok else "FAIL")


def run_solo(args, out: Path) -> dict:
    keys = [name for name in args.keys if name not in ("win", "lose")] + [args.last]
    result, started = dict(pressed=keys), []
    try:
        with ExitStack() as logs:
            card(args, logs)
            logs.callback(finish, started)
            peer = out / "solo"
            proc = start(args.install, peer, 0, logs, solo=True)
            started.append((peer, proc))
            player = Player(peer, proc, time.monotonic() + 2 * SETUP_LIMIT_S)
            player.leave_film()

            def later(seconds: float) -> None:
                """Scenario seconds, asked for through the game itself: they stand still when the steps do."""
                first = player.status()["scenario_seconds"]
                player.wait(lambda: player.status()["scenario_seconds"] >= first + seconds, f"{seconds} more scenario seconds")
            for name in keys:
                later(APART / 30)
                player.press(name, rows=True)
                if name == "mission_load":
                    player.wait(lambda: re.search(r"\[SAVELOAD\] op=load_slotMission file=.+ mission=mc2_01(?:\s|$)", logs_text(peer)), "the load")
                    player.leave_film()
                elif name == "stop_steps":   # nothing moves now, the command channel included: press again before asking
                    append(peer / "lobby.script", "wait 60")
                    player.press(name, rows=True)
            if wrong := rows_verdict(logs_text(peer), keys, match=False):
                raise ValueError(wrong)
            result["result"] = "PASS"
    except (ValueError, OSError, RuntimeError) as error:
        result.update(result="FAIL", error=str(error))
    return result


def arguments(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--install", required=True, type=Path)
    ap.add_argument("--client-install", type=Path)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--case", required=True, choices=("keys", "braindead", "solo"))
    ap.add_argument("--expect", choices=("green", "red"), default="green")
    ap.add_argument("--keys", help="comma list, default all")
    ap.add_argument("--side", choices=("host", "client"), default="client")
    ap.add_argument("--last", choices=("win", "lose"), default="win", help="--case solo: the key that ends the mission")
    ap.add_argument("--repeat", type=int, default=1)
    ap.add_argument("--lease-wait", type=int, default=120)
    args = ap.parse_args(argv)
    args.keys = args.keys.split(",") if args.keys else list(KEYS)
    if unknown := [name for name in args.keys if name not in KEYS]:
        ap.error(f"unknown keys {unknown}; known: {', '.join(KEYS)}")
    if args.expect == "red" and (args.case == "solo" or (args.case == "keys" and len(args.keys) != 1)):
        ap.error("--expect red takes --case braindead, or --case keys with exactly one key: the first difference ends the match")
    if args.repeat < 1:
        ap.error("--repeat takes 1 or more")
    args.install = args.install.resolve()
    args.client_install = (args.client_install or args.install).resolve()
    args.out = args.out.resolve()
    return args


def main() -> int:
    args = arguments()
    args.out.mkdir(parents=True)
    run = dict(keys=run_keys, braindead=run_braindead, solo=run_solo)[args.case]
    runs = []
    for index in range(args.repeat):
        out = args.out / f"run{index + 1}"
        out.mkdir()
        runs.append(run(args, out))
    result = dict(result="PASS" if all(row["result"] == "PASS" for row in runs) else "FAIL", case=args.case, expect=args.expect, runs=runs)
    (args.out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result))
    return 0 if result["result"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())

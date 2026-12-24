"""Play pack: one command converts the player's own MW4 files, one starts the game on them.

py -3 -m tools.mw4_convert.play convert <MW4 install> --mc2 <MC2 install> [--map colsm01] [--mech argus]
py -3 -m tools.mw4_convert.play start --mc2 <MC2 install> [--map colsm01] [--mech argus]
py -3 -m tools.mw4_convert.play check --mc2 <MC2 install> [--map colsm01] [--mech argus] [--log <stderr.log>]

The mods go to <MC2 install>/mods, where the game reads them. Everything written is for this PC only.
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

from . import __main__ as cli
from . import mission

FOE_BEARING = "6"  # the enemy stands where the Argus can aim at it with its twist steps (scripts/ pilot run)
SESSION_SECONDS = 86400  # the engine's longest --duration
CHASSIS_LINE = re.compile(r"\[PACKAGE_CHASSIS\] registered (\S+) stem=\S+ objType=(\d+)")


def expected_files(mods, mapname, mech):
    """Every file the play pack must hold, as paths under the mods folder."""
    ms, cs = mission.stem_of(mapname), mission.stem_of(mech)
    return [Path(cs) / n for n in (
        "mod.json", "data/defs/chassis/mw4/%s/chassisdef.fit" % mech.lower(), "data/objects/%s.csv" % cs,
        "data/tgl/%s.glb" % cs, "data/tgl/%s_lod1.glb" % cs, "data/tgl/%s.ini" % cs, "data/tgl/%s.tga" % cs,
        "data/tgl/128/%s.tga" % cs)] + [
        Path(ms) / n for n in (
            "mod.json", "data/missions/%s.pak" % ms, "data/missions/%s.fit" % ms, "data/missions/%s.abl" % ms,
            "data/textures/%s.tga" % ms, "data/textures/%s.burnin.tga" % ms,
            "data/campaign/%s.fit" % ms)]


def check(mods, mapname, mech, log=None, count=None):
    """Names of wrong or missing files (empty list: the pack is whole). With `count` (the install's object2.pak
    packets), the mission's ObjectNumber against the number the mounted chassis mods give; with a game log,
    against the object type the game registered."""
    mods = Path(mods)
    bad = ["missing: %s" % p.as_posix() for p in expected_files(mods, mapname, mech) if not (mods / p).is_file()]
    if bad:
        return bad
    bad = ["empty: %s" % p.as_posix() for p in expected_files(mods, mapname, mech) if not (mods / p).stat().st_size]
    fit = (mods / mission.stem_of(mapname) / "data/missions" / (mission.stem_of(mapname) + ".fit")).read_bytes()
    part = fit.split(b"[Part1]")
    want = re.search(rb"(?im)^ul ObjectNumber = (\d+)\r?$", part[1]) if len(part) > 1 else None
    if not want:
        bad.append("wrong: Part1 has no ObjectNumber")
        return bad
    if count is not None:
        try:
            mine = mission.object_number(count, mission.chassis_ids(mods, (mission.stem_of(mech),)), "mw4:" + mech.lower())
        except mission.MissionError as x:
            bad.append("wrong: %s" % x)
        else:
            if mine != int(want[1]):
                bad.append("wrong: Part1 ObjectNumber %d, the mounted chassis mods give %d (convert again)" % (int(want[1]), mine))
    if log:
        found = {m[1]: int(m[2]) for m in CHASSIS_LINE.finditer(Path(log).read_text("utf-8", "replace"))}
        got = found.get("mw4:" + mech.lower())
        if got != int(want[1]):
            bad.append("wrong: Part1 ObjectNumber %d, game registered %s (convert again after adding chassis mods)" % (
                int(want[1]), got))
    return bad


def object2_count(mc2):
    from tools.mission_codec import Install
    return mission.object2_count(Install(mc2).read("data/objects/object2.pak")[0])


def cmd_convert(a):
    mods = Path(a.mc2) / "mods"
    common = [a.install]
    cli.main(["mech", *common, a.mech, "--mc2", a.mc2, "--mods", str(mods)])
    cli.main(["mission", *common, a.map, "--mc2", a.mc2, "--mods", str(mods), "--mech", a.mech,
              "--lance", "3", "--enemies", "1", "--foe-bearing", FOE_BEARING])
    bad = check(mods, a.map, a.mech, count=object2_count(a.mc2))
    print("check: %s" % ("whole" if not bad else "; ".join(bad)))
    raise SystemExit(1 if bad else 0)


def cmd_check(a):
    bad = check(Path(a.mc2) / "mods", a.map, a.mech, a.log, object2_count(a.mc2))
    print("check: %s" % ("whole" if not bad else "; ".join(bad)))
    raise SystemExit(1 if bad else 0)


def start_command(mc2, mapname, mech, duration=SESSION_SECONDS):
    """The game's argv and environment for the mission: the direct mission start the proof runs use (the engine
    reads MC2_SMOKE_MODE for --mission; --duration is its longest session). The mounted mods are exactly the
    mission's own and MC2_MOD_DEPS, so no Game Rules pick can move the Argus' object number."""
    env = dict(os.environ, MC2_SMOKE_MODE="1", MC2_ACTIVE_MOD=mission.stem_of(mapname), MC2_MOD_DEPS=mission.stem_of(mech),
               MC2_PILOT_MODE="1", MC2_LOG="1", MC2_NO_LAUNCHER="1", MC2_LAUNCHER_ENV_JSON="0")  # log kept, no launcher, no saved add-on picks
    exe = Path(mc2) / ("mc2.exe" if sys.platform == "win32" else "mc2")
    return [str(exe), "--profile", "stock", "--mission", mission.stem_of(mapname), "--duration", str(duration)], env


def cmd_start(a):
    bad = check(Path(a.mc2) / "mods", a.map, a.mech, count=object2_count(a.mc2))
    if bad:
        raise SystemExit("refused: %s (run convert first)" % "; ".join(bad))
    game_cmd, env = start_command(a.mc2, a.map, a.mech)
    print("starting %s: F8 possesses the Argus, F7 changes the view, R locks the nearest foe, F3 sends the lance to attack it; the game ends with the mission" %mission.stem_of(a.map))
    log = Path(a.mc2) / (mission.stem_of(a.map) + "_play.log")
    print("game log: %s (py -3 -m tools.mw4_convert.play check --mc2 %s --map %s --mech %s --log %s)" % (
        log, a.mc2, a.map, a.mech, log))
    with open(log, "w", encoding="utf-8", errors="replace") as fp:
        # background-launch: allow the player's own play command, typed in their shell on their desktop; no agent runs it (agents use run_pilot_sequence.py)
        raise SystemExit(subprocess.call(game_cmd, cwd=a.mc2, env=env, stdout=fp, stderr=subprocess.STDOUT))


def main(argv=None):
    ap = argparse.ArgumentParser(prog="mw4_convert.play")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name, fn in (("convert", cmd_convert), ("check", cmd_check), ("start", cmd_start)):
        p = sub.add_parser(name)
        if name == "convert":
            p.add_argument("install", help="the player's MW4 install (read only)")
        p.add_argument("--mc2", required=True, help="the player's MC2 install; the mods go to its mods folder")
        p.add_argument("--map", default="colsm01")
        p.add_argument("--mech", default="argus")
        if name == "check":
            p.add_argument("--log", help="a game log: the registered object number is compared with the mission's")
        p.set_defaults(fn=fn)
    a = ap.parse_args(argv)
    a.fn(a)


if __name__ == "__main__":
    main()

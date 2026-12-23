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
CHASSIS_LINE = re.compile(r"\[PACKAGE_CHASSIS\] registered (\S+) stem=\S+ objType=(\d+)")


def expected_files(mods, mapname, mech):
    """Every file the play pack must hold, as paths under the mods folder."""
    ms, cs = mission.stem_of(mapname), mission.stem_of(mech)
    return [Path(cs) / n for n in (
        "mod.json", "data/defs/chassis/mw4/%s/chassisdef.fit" % mech.lower(), "data/objects/%s.csv" % cs,
        "data/tgl/%s.glb" % cs, "data/tgl/%s_lod1.glb" % cs, "data/tgl/%s.ini" % cs, "data/tgl/%s.tga" % cs)] + [
        Path(ms) / n for n in (
            "mod.json", "data/missions/%s.pak" % ms, "data/missions/%s.fit" % ms, "data/missions/%s.abl" % ms,
            "data/textures/%s.tga" % ms, "data/campaign/%s.fit" % ms)]


def check(mods, mapname, mech, log=None):
    """Names of wrong or missing files (empty list: the pack is whole). With a game log, also the
    mission's ObjectNumber against the object type the game registered."""
    mods = Path(mods)
    bad = ["missing: %s" % p.as_posix() for p in expected_files(mods, mapname, mech) if not (mods / p).is_file()]
    if bad:
        return bad
    bad = ["empty: %s" % p.as_posix() for p in expected_files(mods, mapname, mech) if not (mods / p).stat().st_size]
    fit = (mods / mission.stem_of(mapname) / "data/missions" / (mission.stem_of(mapname) + ".fit")).read_bytes()
    want = re.search(rb"(?im)^ul ObjectNumber = (\d+)\r?$", fit.split(b"[Part1]")[1])
    if not want:
        bad.append("wrong: Part1 has no ObjectNumber")
    elif log:
        found = {m[1]: int(m[2]) for m in CHASSIS_LINE.finditer(Path(log).read_text("utf-8", "replace"))}
        got = found.get("mw4:" + mech.lower())
        if got != int(want[1]):
            bad.append("wrong: Part1 ObjectNumber %d, game registered %s (convert again after adding chassis mods)" % (
                int(want[1]), got))
    return bad


def cmd_convert(a):
    mods = Path(a.mc2) / "mods"
    common = [a.install]
    cli.main(["mech", *common, a.mech, "--mc2", a.mc2, "--mods", str(mods)])
    cli.main(["mission", *common, a.map, "--mc2", a.mc2, "--mods", str(mods), "--mech", a.mech,
              "--lance", "3", "--enemies", "1", "--foe-bearing", FOE_BEARING])
    bad = check(mods, a.map, a.mech)
    print("check: %s" % ("whole" if not bad else "; ".join(bad)))
    raise SystemExit(1 if bad else 0)


def cmd_check(a):
    bad = check(Path(a.mc2) / "mods", a.map, a.mech, a.log)
    print("check: %s" % ("whole" if not bad else "; ".join(bad)))
    raise SystemExit(1 if bad else 0)


def cmd_start(a):
    bad = check(Path(a.mc2) / "mods", a.map, a.mech)
    if bad:
        raise SystemExit("refused: %s (run convert first)" % "; ".join(bad))
    env = dict(os.environ, MC2_ACTIVE_MOD=mission.stem_of(a.map), MC2_MOD_DEPS=mission.stem_of(a.mech), MC2_PILOT_MODE="1")
    exe = Path(a.mc2) / ("mc2.exe" if sys.platform == "win32" else "mc2")
    # background-launch: the player's own game, started by the player
    raise SystemExit(subprocess.call([str(exe), "--profile", "stock", "--mission", mission.stem_of(a.map)], cwd=a.mc2, env=env))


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

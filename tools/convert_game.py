#!/usr/bin/env python3
"""Turn your own MechCommander 1 (Gold) or MechWarrior 4: Mercenaries into a campaign for this game.

  py -3 tools/convert_game.py mc1        py -3 tools/convert_game.py mw4        (or double-click convert_mc1.bat / convert_mw4.bat)

Reads the old game, never changes it. Writes only into this game's mods folder. Run it again at any time: the campaign is made new
and replaces the old one only when everything went well. The result is for you alone: do not share it.
"""
from __future__ import annotations

import argparse
import contextlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import string
import sys
import time
import traceback
import zipfile

sys.dont_write_bytecode = True
os.environ["PYTHONDONTWRITEBYTECODE"] = "1"   # the helper processes too
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

PACKAGES = {"mc1": {"numpy": "numpy", "PIL": "Pillow"},
            "mw4": {"numpy": "numpy", "PIL": "Pillow", "scipy": "scipy", "pygltflib": "pygltflib"}}
WORK = "_converting"          # in mods/: no mod.json in it, so the game does not see it
TEXTURES = "_converting_textures"   # kept between runs, so that a second one downloads nothing
MARK = "made-by-convert_game.txt"
KINDS = (".fit", ".pak", ".csv", ".ini", ".tgl", ".agl", ".ase", ".tga", ".abl", ".abi", ".glb")
GAMES = {
    "mc1": {"name": "MechCommander 1 (or MechCommander Gold)", "gb": 8, "minutes": "20 to 60",
            "files": ("MISSION.FST", "TERRAIN.FST", "ART.FST", "MISC.FST", "DATA/OBJECTS/OBJECT2.PAK", "DATA/TILES/TILES90.PAK"),
            "mods": ("mc1_campaign",)},
    "mw4": {"name": "MechWarrior 4: Mercenaries", "gb": 12, "minutes": "20 to 60",
            "files": ("RESOURCE/core.mw4", "RESOURCE/props.mw4", "RESOURCE/textures.mw4"),
            "mods": ("mw4_mechs", "mw4_objects", "mw4_vehicles", "mw4_campaign")},
}
FOLDERS = ("", "Games", "GOG Games", "Program Files (x86)", "Program Files", "Program Files (x86)/Microsoft Games", "Program Files/Microsoft Games",
           "Program Files (x86)/GOG Galaxy/Games", "Program Files (x86)/MicroProse", "MicroProse")


class Stop(Exception):
    """An end that the player can do something about; its text is all they see."""


def missing(folder: Path, files) -> list[str]:
    return [f for f in files if not (folder / f).is_file()]


def find_old_game(files) -> list[Path]:
    """Folders of the usual places on every drive that hold all the files."""
    hits = []
    for drive in string.ascii_uppercase:
        for sub in FOLDERS:
            try:
                near = [p for p in Path(f"{drive}:/{sub}").iterdir() if p.is_dir()]
            except OSError:
                continue
            for p in near:
                with contextlib.suppress(OSError):
                    if not missing(p, files) and p not in hits:
                        hits.append(p)
    return hits


def ask(text: str) -> str:
    try:
        return input(text).strip().strip('"')
    except EOFError:
        return ""


def old_game(kind: str, given: str | None) -> Path:
    g = GAMES[kind]
    if not given:
        hits = find_old_game(g["files"])
        for i, p in enumerate(hits):
            print(f"  {i + 1}: {p}")
        answer = ask(f"Folder of your {g['name']}" + (" (Enter = 1): " if hits else ": "))
        given = str(hits[int(answer) - 1 if answer.isdigit() and 0 < int(answer) <= len(hits) else 0]) if hits and (not answer or answer.isdigit()) else answer
    if not given:
        raise Stop(f"I need the folder where your {g['name']} is installed.")
    folder = Path(given).resolve()
    if not folder.is_dir():
        raise Stop(f"This folder does not exist: {folder}")
    gone = missing(folder, g["files"])
    if gone:
        raise Stop(f"{folder}\nis not a full install of {g['name']}. Not found in it: {', '.join(gone)}.\nInstall the old game completely (all files on the disk), then start me again.")
    return folder


def this_game(given: str | None) -> Path:
    game = Path(given).resolve() if given else ROOT.parent
    if not (game / "mc2.exe").is_file() or not (game / "paks/stock.mc2pak").is_file():
        raise Stop(f"I do not find the game (mc2.exe and paks/stock.mc2pak) in {game}\nThis tool belongs into the modkit folder of the game. Or add: --game \"<folder with mc2.exe>\"")
    return game


def check(kind: str, game: Path) -> None:
    lacking = [pip for module, pip in PACKAGES[kind].items() if importlib.util.find_spec(module) is None]
    if lacking:
        raise Stop(f"Python lacks: {', '.join(lacking)}. Type this, then start me again:\n  py -3 -m pip install {' '.join(lacking)}")
    if kind == "mc1":
        packs = [m for m in ("compat-core", "mco-compat", "mc2x-compat") if not (game / "mods" / m / "mod.json").is_file()]
        if packs:
            raise Stop(f"Install the campaigns download first (mc2-campaigns, both parts): some 'Mechs come from it. Not found in mods: {', '.join(packs)}.")
    free = shutil.disk_usage(game).free / 1e9
    if free < GAMES[kind]["gb"]:
        raise Stop(f"Not enough room: {free:.0f} GB free on the game's drive, {GAMES[kind]['gb']} GB needed while I work.")


def unpack(pak: Path, out: Path, wanted=("data/",)) -> None:
    """The files of a .mc2pak that a converter reads, as plain files; a file that is there stays."""
    with zipfile.ZipFile(pak) as z:
        names = {n.lower(): n for n in z.namelist()}
        rows = dict(names)
        if "mc2pak.aliases" in names:
            for line in z.read(names["mc2pak.aliases"]).decode("utf-8").splitlines():
                name, target, _ = line.split("\t")
                rows.setdefault(name, names[target.lower()])
        for name, member in rows.items():
            if name.startswith(wanted) and name.endswith(KINDS) and ".." not in name:
                p = out / name
                if not p.is_file():
                    p.parent.mkdir(parents=True, exist_ok=True)
                    p.write_bytes(z.read(member))


def stock_view(game: Path, out: Path) -> Path:
    """The game's own data as plain files, as the engine sees it without mods: its loose files before the packed ones."""
    for sub in ("missions", "objects", "art", "tgl"):
        for p in (game / "data" / sub).rglob("*"):
            if p.is_file() and p.suffix.lower() in KINDS:
                d = out / p.relative_to(game).as_posix().lower()
                d.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(p, d)
    unpack(game / "paks/stock.mc2pak", out)
    (out / "paks").mkdir()
    try:
        os.link(game / "paks/stock.mc2pak", out / "paks/stock.mc2pak")
    except OSError:
        shutil.copyfile(game / "paks/stock.mc2pak", out / "paks/stock.mc2pak")
    return out


def make_mc1(old: Path, game: Path, work: Path, say) -> None:
    os.environ["MC2_POLYHAVEN_CACHE"] = str(game / "mods" / TEXTURES)   # read by the helper processes too
    from tools.mc1_convert import campaign_emit, install_pool, polyhaven_fetch
    mods, stock, port = game / "mods", work / "stock", work / "port"
    say("reading this game's own data")
    stock_view(game, stock)
    unpack(mods / "compat-core/mod.mc2pak", work / "models", ("data/tgl/",))
    say("ten ground textures from polyhaven.com (free, CC0), about 40 MB, once")
    try:
        polyhaven_fetch.fetch_used(mods / TEXTURES, lambda s: print(s, flush=True))
    except OSError as e:
        raise Stop(f"The download from polyhaven.com failed ({e}). Is this PC online? Start me again later: what is already here stays.") from e
    say("'Mechs, vehicles and their weapons")
    port.mkdir()
    (port / "data/objects").mkdir(parents=True)
    shutil.copyfile(stock / "data/objects/object2.pak", port / "data/objects/object2.pak")
    pools = [a for root in (mods / "mco-compat", mods / "compat-core", work / "models", mods / "mc2x-compat", stock) for a in ("--pool", f"mco={root}")]
    install_pool.main(["--install", str(port), "--mc1", str(old), "--scenario", "all", *pools, "--stock", str(stock),
                       "--variant-base", str(mods / "mc2x-compat")])
    say("the 43 missions (this takes longest)")
    campaign_emit.convert_campaign(old, ["base", "dm"], stock / "data", work / "conv/data/missions", port, stock_root=stock,
                                   workers=max(1, min(4, (os.cpu_count() or 2) // 2)), say=say, terrain_look="tinted")
    say("campaign, shop, pilots and screens")
    campaign_emit.build_mod(old, [work / "conv"], port, stock, [mods / "mco-compat", mods / "mc2x-compat", mods / "compat-core"], work / "out/mc1_campaign", mods,
                            [mods / "compat-core", work / "models"])


def make_mw4(old: Path, game: Path, work: Path, say) -> None:
    from tools.mw4_convert import pack
    say("reading this game's own data")
    stock = stock_view(game, work / "stock")
    base = [str(old), "--mc2", str(stock), "--mods", str(work / "out"), "--only"]
    for only, text in (("mechs", "'Mechs"), ("objects", "buildings and trees"), ("vehicles", "vehicles"), ("campaign", "the campaign's missions")):
        say(text)
        pack.main([*base, only])


def put_in_place(work: Path, mods: Path, names) -> None:
    """The finished mods take the place of the old ones; an old one goes only when its follower is there."""
    for name in names:
        if not (work / "out" / name / "mod.json").is_file():
            raise Stop(f"The converter made no {name}. Nothing was changed. The log says why.")
        there = mods / name / "mod.json"
        if (mods / name).exists() and "Do not share." not in (there.read_text(encoding="utf-8", errors="replace") if there.is_file() else ""):
            raise Stop(f"{mods / name} is not one of my campaigns. Move that folder away, then start me again.")
    for name in names:
        if (mods / name).exists():
            (mods / name).rename(work / f"old_{name}")
        (work / "out" / name).rename(mods / name)


def clean(work: Path) -> None:
    if (work / MARK).is_file():
        shutil.rmtree(work, ignore_errors=True)


class Tee:
    """Everything the converters print goes to the log; the player sees the steps."""
    def __init__(self, path: Path):
        self.log = open(path, "w", encoding="utf-8", errors="replace")

    def __enter__(self):
        return self.log

    def __exit__(self, *_):
        self.log.close()


def run(kind: str, old: Path, game: Path, keep: bool = False) -> None:
    mods, g, start = game / "mods", GAMES[kind], time.monotonic()
    work, log = mods / f"{WORK}_{kind}", mods / f"convert_{kind}.log"
    if work.exists() and not (work / MARK).is_file():
        raise Stop(f"{work} is in my way and not mine. Move it away, then start me again.")
    if work.exists():
        try:
            work.rename(work)   # Windows refuses this while another run holds its mark open
        except OSError as e:
            raise Stop("Another window is making this campaign already. Wait for it, or close it and start me again.") from e
    clean(work)
    work.mkdir(parents=True)
    mark = open(work / MARK, "w", encoding="utf-8")
    mark.write("Work folder of tools/convert_game.py. It can be deleted when the tool is not running.\n")
    mark.flush()

    def say(text: str) -> None:
        print(f"[{int(time.monotonic() - start) // 60:3d} min] {text}", file=sys.__stdout__, flush=True)
    try:
        with Tee(log) as out, contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            try:
                (make_mc1 if kind == "mc1" else make_mw4)(old, game, work, say)
                put_in_place(work, mods, g["mods"])
            except Stop:
                raise
            except (Exception, SystemExit) as e:
                traceback.print_exc(file=out)
                raise Stop(f"The conversion stopped: {type(e).__name__}: {str(e)[:300]}\nNothing in the game was changed. The whole story: {log}") from e
    finally:
        mark.close()
        if not keep:
            clean(work)
    print(f"\nDone in {int(time.monotonic() - start) // 60} minutes. New in {mods}: {', '.join(g['mods'])}.\n"
          "Start the game, New Campaign, and choose it there. It is made from your own copy: do not share these folders.")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("which", choices=sorted(GAMES))
    ap.add_argument("folder", nargs="?", help="the old game's folder (without it I look for it and ask)")
    ap.add_argument("--game", help="the folder with mc2.exe (default: the one above modkit)")
    ap.add_argument("--yes", action="store_true", help="do not ask before starting")
    ap.add_argument("--keep-work", action="store_true", help="leave the work folder in mods, for a bug report")
    a = ap.parse_args(argv)
    g = GAMES[a.which]
    try:
        if sys.version_info < (3, 14):
            raise Stop("I need Python 3.14 or newer (python.org). Installed is " + sys.version.split()[0] + ".")
        print(f"This makes a campaign for this game out of your own {g['name']}.\n"
              f"It only reads the old game, and writes only into this game's mods folder. It takes about {g['minutes']} minutes.\n")
        game = this_game(a.game)
        check(a.which, game)
        old = old_game(a.which, a.folder)
        print(f"\n  old game:  {old}\n  this game: {game}\n  makes:     mods/{', mods/'.join(g['mods'])}")
        if not a.yes and ask("\nClose the game first. Start now? (y/n) ").lower() not in ("y", "yes"):
            raise Stop("Nothing was done.")
        run(a.which, old, game, a.keep_work)
    except Stop as e:
        print(f"\n{e}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

"""py -3 -m tools.mw4_convert info <install> | heights <install> <map> --out <npz> | survey <install>
   | mission <install> <map> --mc2 <MC2 install> --mods <mods folder> [--mech <mech>] [--mechs a,b,..] [--row] [--lance 1] [--enemies 1] [--foes a,b,..] [--convert]
   | mech <install> <mech> --mc2 <MC2 install> --mods <mods folder>
   | table <install> --mc2 <MC2 install> --out <TABLE.md>

Read-only on the MW4 install. info, heights and survey print counts only. mission and mech write
a mod folder <mods>/mw4_<name>: the player's own data, for this PC only.
"""
import argparse
import collections
import hashlib
import json
import sys
import zipfile
from pathlib import Path

from . import heights as hts
from . import mech, mission
from .armature import read_armature
from .erf import parse_mech_part
from .vbd import ENCRYPTED_MARKERS, Encrypted, Vbd, VbdError, open_vbd


def _archives(install):
    root = Path(install) / "RESOURCE"
    if not root.is_dir():
        raise SystemExit("no RESOURCE directory under %s" % install)
    return sorted(root.rglob("*.mw4"))


def _inside(path, install):
    p = Path(path).resolve()
    i = Path(install).resolve()
    return p == i or i in p.parents


def cmd_info(a):
    tot = collections.Counter()
    for f in _archives(a.install):
        v = open_vbd(f)
        c = collections.Counter()
        for e in v.entries:
            c["entries"] += 1
            raw = v.raw(e)
            marker = next((m.decode() for m in ENCRYPTED_MARKERS if raw.startswith(m)), None)
            if marker:
                c[marker] += 1
            elif e.packed == e.size:
                c["stored"] += 1
            else:
                c["lzw"] += 1
        tot.update(c)
        print("%s entries=%d stored=%d lzw=%d secure=%d mektek=%d" % (
            f.relative_to(Path(a.install) / "RESOURCE").as_posix(), c["entries"], c["stored"], c["lzw"],
            c["secure"], c["mektek"]))
    print("TOTAL archives=%d entries=%d stored=%d lzw=%d secure=%d mektek=%d" % (
        len(_archives(a.install)), tot["entries"], tot["stored"], tot["lzw"], tot["secure"], tot["mektek"]))


def _raster_map(install, name):
    v = open_vbd(Path(install) / "RESOURCE" / "MAPS" / (name + ".mw4"))
    return hts.rasterise(hts.collect_triangles(hts.read_map_tiles(v, name)))


def cmd_heights(a):
    if _inside(a.out, a.install):
        raise SystemExit("refused: --out is inside the MW4 install")
    r = _raster_map(a.install, a.map)
    hts.save(a.out, r)
    print("map=%s N=%d side_m=%g holes=%d area_ratio=%.4f err_median_m=%.3f err_p95_m=%.3f err_max_m=%.3f inside=%d" % (
        a.map, r.n, r.side_m, r.holes, r.area_ratio, r.err_median_m, r.err_p95_m, r.err_max_m, int(r.inside.sum())))


def _sha256(out):
    return {p.relative_to(out).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in sorted(out.rglob("*")) if p.is_file() and not p.name.startswith(".")}  # the game's index cache


def cmd_mech(a):
    if _inside(a.mods, a.install):
        raise SystemExit("refused: --mods is inside the MW4 install")
    name = a.mech.lower()
    mod_name = mission.stem_of(name).removeprefix("mw4_")
    res = Path(a.install) / "RESOURCE"
    textures = open_vbd(res / "textures.mw4")
    core = open_vbd(res / "core.mw4")
    arm = read_armature(core, name)
    if mission.chirality(arm) != 1:
        raise SystemExit("refused: the mech's left side is not at +X")
    parts = mech.read_parts(textures, name)
    try:
        model = mech.game_model(core, name)
    except mech.MechError as x:
        raise SystemExit("refused: %s" % x)
    skin = textures.read("textures" + chr(92) + mech.skin_of(parts) + ".tga")
    if isinstance(skin, Encrypted):
        raise SystemExit("the skin is encrypted: skipped")
    with zipfile.ZipFile(Path(a.mc2) / "paks" / "stock.mc2pak") as z:
        files, report = mech.build(arm, parts, skin, mech.host_files(z), mod_name, name.capitalize() + " (MW4)",
                                  model, mech.own_anims(open_vbd(res / "props.mw4"), name))
    out = Path(a.mods) / report["stem"]
    mission.write_files(out, files)
    report["sha256"] = _sha256(out)
    print(json.dumps(report, indent=1))


def cmd_mission(a):
    from tools.mission_codec import Install
    if _inside(a.mods, a.install):
        raise SystemExit("refused: --mods is inside the MW4 install")
    name = a.map.lower()
    stem = mission.stem_of(name)
    stock = Install(a.mc2)
    chassis = None
    foe_chassis = None
    mechs = [m.lower() for m in ([a.mech] if a.mech else []) + (a.mechs.split(",") if a.mechs else [])]
    foes = [m.lower() for m in (a.foes.split(",") if a.foes else [])]
    if len(foes) > 8:
        raise SystemExit("refused: at most 8 named enemies")
    if mechs or foes:
        try:
            deps = tuple(mission.stem_of(m) for m in mechs)
            deps += tuple(mission.stem_of(m) for m in foes)
            for m in dict.fromkeys(mechs + foes) if a.convert else ():  # one command: a mech not yet converted is converted now (S12)
                if not (Path(a.mods) / mission.stem_of(m) / "mod.json").is_file():
                    cmd_mech(argparse.Namespace(install=a.install, mech=m, mc2=a.mc2, mods=a.mods))
            for m in mechs + foes:
                mission.require_files(a.mods, m, stock)
            ids = mission.chassis_ids(a.mods, deps)
            count = mission.object2_count(stock.read("data/objects/object2.pak")[0])
            chassis = []
            for m in mechs:
                number = a.mech_object if a.mech_object is not None and len(mechs) == 1 else mission.object_number(
                    count, ids, "mw4:" + m)
                chassis.append((mission.stem_of(m), number))
            foe_chassis = [(mission.stem_of(m), mission.object_number(count, ids, "mw4:" + m)) for m in foes]
        except (mission.MissionError, FileNotFoundError) as x:
            raise SystemExit("refused: %s" % x)
    core = open_vbd(Path(a.install) / "RESOURCE" / "core.mw4")
    if mission.chirality(read_armature(core, "argus")) != 1:
        raise SystemExit("refused: the skeleton does not show a right-handed MW4 world")
    v = open_vbd(Path(a.install) / "RESOURCE" / "MAPS" / (name + ".mw4"))
    side = mission.tile_grid(v, name)
    raster = hts.rasterise(hts.collect_triangles(hts.read_map_tiles(v, name)))
    ground, materials, why = mission.read_ground(v, name, side)
    if why:
        print("ground images not readable (%s): plain ground" % why, file=sys.stderr)
    placed = None
    if (Path(a.install) / "RESOURCE" / "MISSIONS" / (name + ".mw4")).is_file():
        from tools.mission_codec import catalog
        try:
            contents, table = mission.mission_files(open_vbd(Path(a.install) / "RESOURCE" / "MISSIONS" / (name + ".mw4")))
            placed = mission.place_props(
                contents, mission.name_table(table), open_vbd(Path(a.install) / "RESOURCE" / "props.mw4"),
                open_vbd(Path(a.install) / "RESOURCE" / "textures.mw4"), mission.prop_pool(catalog(stock)[0]), raster)
        except mission.MissionError as x:
            print("no buildings or props: %s" % x, file=sys.stderr)
    files, pak, report = mission.build(
        raster, ground, materials, stem, "MW4 " + name,
        stock.read("data/missions/mc2_01.pak")[0], stock.read("data/missions/mc2_01.fit")[0],
        chassis or None, max(a.lance, len(mechs)) if a.row else a.lance, max(a.enemies, len(foes)), a.foe_bearing, placed, a.row,
        mission.water_level_m(v, name), foe_chassis)
    if mechs or foes:
        files.update(mission.run_overrides(a.mods, list(dict.fromkeys(mechs + foes))))
    out = Path(a.mods) / stem
    mission.write(out, stem, files, pak)
    report["sha256"] = _sha256(out)
    print(json.dumps(report, indent=1))
    for m, (_, number) in zip(mechs, chassis or ()):
        print("mech=%s object_number=%d variant=%d" % (m, number, mission.VARIANT))
    if placed:
        r = placed["report"]
        print("placed=%d table=%d difference=%d models=%d blocked_cells=%d missing=%s" % (
            r["placed"], r["table_objects"], r["difference"], r["models"], r["blocked_cells"], r["missing"]))
    print("map=%s N=%d holes=%d err_median_m=%.3f ground=%s passable=%.4f largest_area=%.4f regions=%d "
          "slope_blocked=%.4f cut_off=%.4f trapped_by=%s" % (
              name, report["n"], report["holes"], report["err_median_m"], report["ground"], report["passable_share"],
              report["largest_region_share"], report["regions"], report["slope_blocked_share"],
              report["cut_off_share"], report["trapped_by"]))


def cmd_survey(a):
    ok = 0
    reasons = collections.Counter()
    print("maps: name N holes_inside area_ratio err_median_m")
    for f in sorted((Path(a.install) / "RESOURCE" / "MAPS").glob("*.mw4")):
        try:
            r = _raster_map(a.install, f.stem)
            ok += 1
            print("%s %d %d %.3f %.2f" % (f.stem, r.n, r.holes, r.area_ratio, r.err_median_m))
        except Exception as x:  # noqa: BLE001 - survey reports every failure by reason
            reasons["map: " + type(x).__name__ + ": " + str(x)[:60]] += 1
            print("%s FAIL" % f.stem)
    print("maps rasterised %d" % ok)
    v = open_vbd(Path(a.install) / "RESOURCE" / "textures.mw4")
    sep = chr(92)
    exact = bad = enc = 0
    encs = collections.Counter()
    for e in v.entries:
        low = e.name.lower()
        if not (low.startswith("mechs" + sep) and low.endswith(".erf")):
            continue
        try:
            d = v.read(e)
            if isinstance(d, Encrypted):
                encs[d.marker] += 1
                continue
            parse_mech_part(d)
            exact += 1
        except Exception as x:  # noqa: BLE001
            bad += 1
            reasons["mech: " + type(x).__name__ + ": " + str(x)[:40].split(" at ")[0]] += 1
    print("mech erf exact=%d failed=%d encrypted=%s" % (exact, bad, dict(encs)))
    for k, n in reasons.most_common():
        print("fail %5d %s" % (n, k))


def _mech_names(install):
    textures = open_vbd(Path(install) / "RESOURCE" / "textures.mw4")
    sep = chr(92)
    found = {}
    for e in textures.entries:
        low = e.name.lower()
        p = low.split(sep)
        if len(p) == 3 and p[0] == "mechs" and low.endswith(".erf") and not p[1].endswith("_destroyed"):
            found.setdefault(p[1], []).append(e)
    return textures, sorted(found)


def _mech_result(core, textures, host, name):
    """(True, "") when the mech builds, else (False, reason). Nothing is written."""
    try:
        parts = mech.read_parts(textures, name)  # first: an encrypted part is the reason, whatever else fails
        arm = read_armature(core, name)
        if mission.chirality(arm) != 1:
            return False, "left side is not at +X"
        model = mech.game_model(core, name)
        skin = textures.read("textures" + chr(92) + mech.skin_of(parts) + ".tga")
        if isinstance(skin, Encrypted):
            return False, "the skin is encrypted"
        mech.build(arm, parts, skin, host, mission.stem_of(name).removeprefix("mw4_"), name.capitalize() + " (MW4)", model)
    except Exception as x:  # noqa: BLE001 - the table names every failure
        return False, "%s: %s" % (type(x).__name__, str(x).split(" at ")[0][:90])
    return True, ""


def _map_result(install, stock, name):
    """(True, "N=...") when the map's whole mission builds, else (False, reason). Nothing is written."""
    try:
        v = open_vbd(Path(install) / "RESOURCE" / "MAPS" / (name + ".mw4"))
        side = mission.tile_grid(v, name)
        raster = hts.rasterise(hts.collect_triangles(hts.read_map_tiles(v, name)))
        ground, materials, _ = mission.read_ground(v, name, side)
        files, pak, report = mission.build(
            raster, ground, materials, mission.stem_of(name), "MW4 " + name, stock.read("data/missions/mc2_01.pak")[0],
            stock.read("data/missions/mc2_01.fit")[0], None, 1, 1, 0.0, None)
    except Exception as x:  # noqa: BLE001
        return False, "%s: %s" % (type(x).__name__, str(x).split(" at ")[0][:90])
    return True, "N=%d side=%gm ground=%s passable=%.2f" % (raster.n, raster.side_m, report["ground"], report["passable_share"])


def cmd_table(a):
    from tools.mission_codec import Install
    out = Path(a.out)
    if _inside(out, a.install):
        raise SystemExit("refused: --out is inside the MW4 install")
    textures, names = _mech_names(a.install)
    core = open_vbd(Path(a.install) / "RESOURCE" / "core.mw4")
    stock = Install(a.mc2)
    with zipfile.ZipFile(Path(a.mc2) / "paks" / "stock.mc2pak") as z:
        host = mech.host_files(z)
    rows = ["# MW4 S8 table", "", "## Mechs", "", "| name | result | cause |", "|---|---|---|"]
    ok = 0
    for n in names:
        res, why = _mech_result(core, textures, host, n)
        if not res and "is encrypted" in why:
            why = "encrypted (secure or mektek archive entry), untouched"
        ok += res
        rows.append("| %s | %s | %s |" % (n, "converted" if res else "skipped", why))
    rows.insert(4, "%d of %d mechs convert; the others are encrypted or named below." % (ok, len(names)))
    rows += ["", "## Maps", "", "| name | result | cause |", "|---|---|---|"]
    maps = sorted((Path(a.install) / "RESOURCE" / "MAPS").glob("*.mw4"))
    mok = 0
    for f in maps:
        res, why = _map_result(a.install, stock, f.stem)
        mok += res
        rows.append("| %s | %s | %s |" % (f.stem, "converted" if res else "skipped", why))
    rows.insert(rows.index("## Maps") + 1, "\n%d of %d maps convert. Size limit: the game loads 60 to 2048 vertices a side "
                "(mclib/terrain.cpp:372); all 50 maps are 1280, 2560, 3840 or 5120 m = 60, 120, 160 or 220 vertices, so "
                "none fails on size.\n" % (mok, len(maps)))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(rows) + "\n", encoding="utf-8")
    print("mechs %d/%d maps %d/%d -> %s" % (ok, len(names), mok, len(maps), out))


def main(argv=None):
    ap = argparse.ArgumentParser(prog="mw4_convert")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("info")
    p.add_argument("install")
    p.set_defaults(fn=cmd_info)
    p = sub.add_parser("heights")
    p.add_argument("install")
    p.add_argument("map")
    p.add_argument("--out", required=True)
    p.set_defaults(fn=cmd_heights)
    p = sub.add_parser("mission")
    p.add_argument("install")
    p.add_argument("map")
    p.add_argument("--mc2", required=True, help="the player's MC2 install (stock mission mc2_01 is the template)")
    p.add_argument("--mods", required=True, help="folder that receives mw4_<map>")
    p.add_argument("--mech", help="converted mech (from the mech command) for the first player unit")
    p.add_argument("--mech-object", type=int,
                   help="its object number; default: computed from object2.pak and the chassis mods in --mods "
                        "(the game log's [PACKAGE_CHASSIS] line shows the real one)")
    p.add_argument("--mechs", help="comma list of converted mechs: one for each of the first player units (S9)")
    p.add_argument("--row", action="store_true", help="the player units stand in one east-west row (up to 10), the camera at its middle")
    p.add_argument("--lance", type=int, default=1, choices=range(1, 11), help="player mechs (up to %d unless --row)" % mission.PLAYERS)
    p.add_argument("--enemies", type=int, default=1, choices=range(1, 9), help="enemy mechs (stock unless named by --foes)")
    p.add_argument("--convert", action="store_true", help="convert the named mechs that have no mod folder yet, in this command")
    p.add_argument("--foes", help="comma list of converted mechs (from the mech command), up to 8: the enemies, in order (S12)")
    p.add_argument("--foe-bearing", type=float, default=0.0,
                   help="degrees south of east where the first enemy stands (a scripted run aims along it)")
    p.set_defaults(fn=cmd_mission)
    p = sub.add_parser("mech")
    p.add_argument("install")
    p.add_argument("mech")
    p.add_argument("--mc2", required=True, help="the player's MC2 install (host skeleton, clips and chassis table)")
    p.add_argument("--mods", required=True, help="folder that receives mw4_<mech>")
    p.set_defaults(fn=cmd_mech)
    p = sub.add_parser("table")
    p.add_argument("install")
    p.add_argument("--mc2", required=True)
    p.add_argument("--out", required=True, help="markdown table: every mech and map, converted or skipped with the reason")
    p.set_defaults(fn=cmd_table)
    p = sub.add_parser("survey")
    p.add_argument("install")
    p.set_defaults(fn=cmd_survey)
    a = ap.parse_args(argv)
    a.fn(a)


if __name__ == "__main__":
    main()

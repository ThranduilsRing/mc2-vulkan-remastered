#!/usr/bin/env python3
"""make_chassis_mod.py -- build the "howto-chassis" mod: a brand-new mech chassis ("Box Walker").

    py -3 make_chassis_mod.py <game folder> <mods folder>/howto-chassis [--host werewolf]

The new chassis reuses the host mech's skeleton and animation set (default: the stock
Werewolf), so no animation exporter is needed:

  1. Extracts the host's .tgl (node tree), .ini (gesture timing) and chassis CSV from the
     game's stock pack.
  2. Writes the new mesh with generate_rigged_box_mech.py: LOD0 and LOD1 .glb files with the
     host's node names, so the host's clips drive it by name.
  3. Writes the chassis files: data/tgl/<stem>.ini ([Import] Source + AnimHost), the chassis
     CSV, the package chassis definition (data/defs/chassis/howto/boxwalker/chassisdef.fit) and
     mod.json declaring the "imported_mechs" and "package_chassis" capabilities.

The mod is added to the game by being in mods/. Missions field it with
`st CSVFile = "howto_boxwalker"` (see add-a-mech.md).
"""
import argparse
import csv
import io
import json
import pathlib
import re
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import generate_rigged_box_mech as gen  # noqa: E402

STEM = "howto_boxwalker"
MESH = "howto_box"
WALK_CLIP = "howto_walk"


def extract(game, members):
    z = zipfile.ZipFile(pathlib.Path(game) / "paks" / "stock.mc2pak")
    return {m: z.read(m) for m in members}


def make_ini(text, host, walk_clip=None):
    # The host's gesture timing stays as it is. Only the shape names change: the mesh comes from
    # [Import], lower LODs and the shadow come from our own glb files (or are dropped).
    text = re.sub(r'(?im)^(st\s+FileName0\s*=\s*)".*"', rf'\1"{MESH}"', text)
    text = re.sub(r'(?im)^(st\s+FileName1\s*=\s*)".*"', rf'\1"{MESH}_lod1"', text)
    text = re.sub(r'(?im)^st\s+ShadowName\s*=.*\r?\n', "", text)
    block = ('// Imported chassis: LOD0 from data/tgl/%s.glb, clips from the host mech "%s".\r\n[Import]\r\n'
             'st Source = "%s"\r\nst AnimHost = "%s"\r\n%s\r\n') % (
                 MESH, host, MESH, host, 'st WalkClip = "%s"\r\n' % walk_clip if walk_clip else "")
    return re.sub(r"(?i)^(FITini[^\r\n]*\r?\n)", lambda m: m.group(1) + "\r\n" + block, text, count=1)


def make_csv(raw, display):
    rows = list(csv.reader(io.StringIO(raw.decode("latin-1"))))
    for r in rows:
        if r and r[0] == "MechName":
            r[1] = display
        if r and r[0] == "VariantName":
            r[1] = display + " Prime"
    # Row 1 of a variant block ("Identification") carries the stock Hidden flag; drop it.
    for i, r in enumerate(rows):
        if r and r[0] == "VariantInfo" and i + 1 < len(rows):
            rows[i + 1] = ["Identification"] + [""] * (len(rows[i + 1]) - 1)
    buf = io.StringIO()
    csv.writer(buf, lineterminator="\r\n").writerows(rows)
    return buf.getvalue().encode("latin-1")


def add_model_credit(text, author, source):
    """Add the [ModelCredit] block the mech lab reads (code/model_credit.h): it shows
    "Model by: <author> (<source>)" at the top of the preview. Both fields are required."""
    for name, value in (("author", author), ("source", source)):
        if not value or not value.strip() or '"' in value or "\r" in value or "\n" in value:
            raise ValueError(f"model credit {name} must be non-empty text without quotes or line breaks: {value!r}")
    text = re.sub(r"(?is)\r?\n\[ModelCredit\]\r?\n.*?(?=\r?\n\[|\r?\nFITend|\Z)", "", text)  # one block only
    block = '\r\n[ModelCredit]\r\nst Author = "%s"\r\nst Source = "%s"\r\n' % (author.strip(), source.strip())
    end = re.search(r"(?im)^FITend\b", text)
    if end:
        return text[:end.start()].rstrip("\r\n") + "\r\n" + block + "\r\n" + text[end.start():]
    return text.rstrip("\r\n") + "\r\n" + block


CHASSISDEF = """FITini

// howto:boxwalker -- the add-a-mech example chassis (docs/howto/add-a-mech.md).

[ObjectClass]
l ObjectTypeNum = 2

[ObjectType]
st Name = "howto_boxwalker"
l ExplosionObject = 41
l DestroyedObject = 101
f ExtentRadius = 12
st AppearanceName = "howto_boxwalker"

[MechProfile]
st ProfileName = "howto_boxwalker"
f destructdamage = 55
f explosiondamage = 25
f explosionradius = 80

[Chassis]
st ChassisId = "howto:boxwalker"
st Stem = "howto_boxwalker"
f Scale = 1.0
f Tonnage = 30.0
f EmptyMass = 12.0
f Payload = 18.0
b Purchasable = TRUE
l LayoutRev = 1
l RegionCount = 5
l HardpointCount = 5

[Region0]
st Location = "LeftArm"
l X = 0
l Y = 0
l W = 2
l H = 4

[Region1]
st Location = "RightArm"
l X = 4
l Y = 0
l W = 2
l H = 4

[Region2]
st Location = "LeftTorso"
l X = 0
l Y = 4
l W = 2
l H = 2

[Region3]
st Location = "RightTorso"
l X = 4
l Y = 4
l W = 2
l H = 2

[Region4]
st Location = "CenterTorso"
l X = 2
l Y = 0
l W = 2
l H = 6

[Hardpoint0]
st Id = "LeftArm.Energy.0"
st Location = "LeftArm"
st Mount = "Energy"
st Socket = "weapon_leftarm"

[Hardpoint1]
st Id = "RightArm.Energy.0"
st Location = "RightArm"
st Mount = "Energy"
st Socket = "weapon_rightarm"

[Hardpoint2]
st Id = "LeftTorso.Missile.0"
st Location = "LeftTorso"
st Mount = "Missile"
st Socket = "weapon_lefttorso"

[Hardpoint3]
st Id = "RightTorso.Missile.0"
st Location = "RightTorso"
st Mount = "Missile"
st Socket = "weapon_righttorso"

[Hardpoint4]
st Id = "CenterTorso.Ballistic.0"
st Location = "CenterTorso"
st Mount = "Ballistic"
st Socket = "weapon_centertorso"

FITend
"""


def write_own_walk(out, rig_glb, tools):
    """Author a Walk clip for the rig and convert it to data/tgl/<WALK_CLIP>.agl (the .ini's WalkClip names it)."""
    root = pathlib.Path(tools) if tools else pathlib.Path(__file__).resolve().parents[5]
    sys.path.insert(0, str(root / "tools" / "mech_import"))
    import gltf_to_agl
    import make_walk_clip
    doc, blob = make_walk_clip.read_glb(rig_glb)
    doc, blob = make_walk_clip.add_animation(doc, blob)
    work = pathlib.Path(tempfile.mkdtemp()) / "walk.glb"
    make_walk_clip.write_glb(work, doc, blob)
    d, b = gltf_to_agl.load_glb(work)
    data, n, names, _ = gltf_to_agl.build_agl(d, b, "Walk", 30.0, 31)
    (out / "data" / "tgl" / f"{WALK_CLIP}.agl").write_bytes(data)
    print(f"wrote data/tgl/{WALK_CLIP}.agl ({len(names)} node tracks, {n} frames); the .ini names it as WalkClip")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("game")
    ap.add_argument("out")
    ap.add_argument("--host", default="werewolf")
    ap.add_argument("--own-walk", action="store_true",
                    help="also ship an original Walk clip (made with make_walk_clip.py + gltf_to_agl.py) that the .ini names as WalkClip")
    ap.add_argument("--tools", help="folder holding tools/mech_import (default: found above this script)")
    ap.add_argument("--credit", metavar="AUTHOR|SOURCE",
                    help='write a [ModelCredit] block so the mech lab shows "Model by: AUTHOR (SOURCE)"')
    a = ap.parse_args()
    out = pathlib.Path(a.out)
    host = a.host
    files = extract(a.game, [f"data/tgl/{host}.tgl", f"data/tgl/{host}.ini", f"data/objects/{host}.csv"])

    tgl = out / "data" / "tgl"
    tgl.mkdir(parents=True, exist_ok=True)
    work_tgl = pathlib.Path(tempfile.mkdtemp()) / f"{host}.tgl"

    work_tgl.write_bytes(files[f"data/tgl/{host}.tgl"])
    for lod, name in ((0, MESH), (1, MESH + "_lod1")):
        doc, binblob, nnodes, nmeshes = gen.build(work_tgl, lod)
        gen.write_glb(tgl / f"{name}.glb", doc, binblob)
        print(f"wrote data/tgl/{name}.glb ({nnodes} nodes, {nmeshes} meshes)")
    (tgl / f"{STEM}.ini").write_bytes(make_ini(files[f"data/tgl/{host}.ini"].decode("latin-1"), host,
                                               WALK_CLIP if a.own_walk else None).encode("latin-1"))

    (out / "data" / "objects").mkdir(parents=True, exist_ok=True)
    (out / "data" / "objects" / f"{STEM}.csv").write_bytes(make_csv(files[f"data/objects/{host}.csv"], "Box Walker"))
    chassis = out / "data" / "defs" / "chassis" / "howto" / "boxwalker"
    chassis.mkdir(parents=True, exist_ok=True)
    (chassis / "chassisdef.fit").write_text(CHASSISDEF.replace("\n", "\r\n"), encoding="ascii", newline="")
    (out / "mod.json").write_text(json.dumps({
        "id": out.name, "name": "How-to example: Box Walker chassis", "type": "assets", "version": "1.0.0",
        "description": "A new mech chassis (box art) on the Werewolf skeleton and animations.",
        "dependencies": [], "capabilities": ["imported_mechs", "package_chassis"]}, indent=2) + "\n", encoding="ascii")
    if a.credit:
        author, _, source = a.credit.partition("|")
        ini = tgl / f"{STEM}.ini"
        ini.write_bytes(add_model_credit(ini.read_bytes().decode("latin-1"), author, source).encode("latin-1"))
        print(f"wrote [ModelCredit] into data/tgl/{STEM}.ini")
    if a.own_walk:
        write_own_walk(out, tgl / f"{MESH}.glb", a.tools)
    print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())

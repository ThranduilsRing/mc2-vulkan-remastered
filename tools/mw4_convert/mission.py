"""One MW4 map as a MechCommander 2 mod: terrain, colour map, movement and a small stock fight (S3).

Reads the player's own MW4 install and takes the terrain record, camera, light and unit
blocks from the player's own MC2 install (stock mission mc2_01). Nothing of either game is
in this file. Placement of MW4 buildings and props is a later slice.

Axes: MW4 is right-handed, X right, Y up, Z towards the viewer (proved by `chirality` on a
mech skeleton: with +Z forward and +Y up, the left joints are at +X). MC2 is right-handed
with x east, y north, z up and row 0 in the north, so x = X, y = -Z and lattice [iz, ix] is
vertex [row, col] with no flip. The baked ground images and the `.material` grids are stored
turned by 180 degrees against that (image right = -X, image down = -Z).
"""
import io
import json
import re
import struct
from pathlib import Path

import numpy as np
from PIL import Image

from . import heights as hts
from . import map as mw4map
from .map import BLOCKED, BORDER, CELL_WU, CELLS, OPEN, cell_flags, cell_world, level_cells, regions  # noqa: F401
from .terrain_packet import WATER_SLACK_WU, PacketError, terrain_packet, vertex_sample
from .vbd import Encrypted, VbdError

BS = chr(92)
MATERIAL_SIDE = 256
GRASS, DIRT, MOUNTAIN = 9, 4, 6  # stock terrain types (mclib/dmapdata.h)
PLAIN_GROUND = (118, 104, 82)  # used when the map's own ground images cannot be read
PLAYERS = 3
KEEP = ("cameras", "water", "terrain", "artillery", "missionsettings", "weather", "thesky", "music",
        "objectives version")  # without the version block the game stops reading objectives
STOCK_PILOTS = ("pmwhacksaw.fit", "pmwregular.fit", "pbrain.abl", "sbguard.abl")
# Variant 0 of the host chassis: three lasers in the centre torso (direct fire, no lock). The host's
# arms carry lock-only LRM racks, whose shots are refused without a lock.
VARIANT = 0


class MissionError(ValueError):
    pass


def stem_of(mapname):
    if not re.fullmatch(r"[a-z0-9_-]{1,40}", mapname.lower()):
        raise MissionError("unusable map name")
    return "mw4_" + mapname.lower().replace("-", "_")


def _data(vbd, name):
    d = vbd.read(name)
    if isinstance(d, Encrypted):
        raise MissionError("encrypted entry in the map")
    return d


def water_level_m(vbd, mapname):
    """Water level in metres from the map's `{GameModel}` text (`waterlevel=24.000000`), or None: no readable water.
    Titan's record starts two bytes late (`terlevel=4.000000`): the float at the record's head, 4.0, says the same."""
    try:
        raw = vbd.read("maps" + BS + mapname.lower() + BS + mapname.lower() + ".data{GameModel}")
    except KeyError:
        return None
    found = None if isinstance(raw, Encrypted) else re.search(rb"(?:wa)?terlevel=(-?[0-9.]+)", bytes(raw))
    return float(found.group(1)) if found else None


def tile_grid(vbd, mapname):
    """(rows, cols) of the AA..DD tiles; first letter = Z row, second = X column."""
    pat = re.compile(re.escape("maps" + BS + mapname.lower() + BS) + "([a-d])([a-d])[.]erf")
    tiles = {(ord(m[1]) - 97, ord(m[2]) - 97) for m in (pat.fullmatch(e.name.lower()) for e in vbd.entries) if m}
    if not tiles:
        raise MissionError("the map has no AA..DD terrain tiles")
    rows, cols = max(r for r, _ in tiles) + 1, max(c for _, c in tiles) + 1
    if len(tiles) != rows * cols or rows != cols:
        raise MissionError("tiles do not form a full square")
    return rows


def _image(data):
    im = Image.open(io.BytesIO(data), formats=["TGA"])
    if im.size[0] != im.size[1] or not 16 <= im.size[0] <= 2048:
        raise MissionError("unexpected ground image size %r" % (im.size,))
    return np.asarray(im.convert("RGB"))


def ground_image(vbd, mapname, side):
    """uint8 [n, n, 3], row = Z, col = X, from the four finer baked images of every tile."""
    rows = []
    for r in range(side):
        line = []
        for c in range(side):
            t = chr(97 + r) + chr(97 + c)
            base = BS.join(("textures", "maps", mapname, t, "%s_%s_1_" % (mapname, t)))
            # stored name = column pair, then row pair
            q = [[_image(_data(vbd, "%s%02d%02d.tga" % (base, qc, qr))) for qc in (0, 1)] for qr in (0, 1)]
            line.append(np.vstack([np.hstack(x) for x in q])[::-1, ::-1])
        rows.append(np.hstack(line))
    return np.vstack(rows)


def material_grid(vbd, mapname, side):
    """uint8 [side*256, side*256], row = Z, col = X."""
    rows = []
    for r in range(side):
        line = []
        for c in range(side):
            d = _data(vbd, BS.join(("maps", mapname, chr(97 + r) + chr(97 + c) + ".material")))
            if len(d) != MATERIAL_SIDE * MATERIAL_SIDE:
                raise MissionError("material grid has %d bytes" % len(d))
            line.append(np.frombuffer(d, np.uint8).reshape(MATERIAL_SIDE, MATERIAL_SIDE)[::-1, ::-1])
        rows.append(np.hstack(line))
    return np.vstack(rows)


def read_ground(vbd, mapname, side):
    """(ground image, material grid, None), or (None, None, why) when the map's own images cannot be read."""
    try:
        return ground_image(vbd, mapname, side), material_grid(vbd, mapname, side), None
    except (MissionError, VbdError, KeyError, OSError) as x:
        return None, None, "%s: %s" % (type(x).__name__, x)


def _bilinear(img, fr, fc):
    """img [h, w, k] sampled at the outer product of float rows and columns, mirrored outside."""
    def axis(f, n):
        f = np.abs(f)
        f = np.where(f > n - 1, 2 * (n - 1) - f, f)
        f = np.clip(f, 0, n - 1)
        i = np.minimum(f.astype(int), n - 2)
        return i, (f - i).astype(np.float32)
    r, wr = axis(fr, img.shape[0])
    c, wc = axis(fc, img.shape[1])
    img = img.astype(np.float32)
    top = img[r][:, c] * (1 - wc)[None, :, None] + img[r][:, c + 1] * wc[None, :, None]
    bot = img[r + 1][:, c] * (1 - wc)[None, :, None] + img[r + 1][:, c + 1] * wc[None, :, None]
    return top * (1 - wr)[:, None, None] + bot * wr[:, None, None]


def colour_map(ground, n, side_m):
    """uint8 [t, t, 3] over the whole MC2 lattice (N steps of 128 units); mirrored past the MW4 edge."""
    t = min(4096, 2 ** int(np.ceil(np.log2(n * 16))))
    centre_m = ((np.arange(t) + 0.5) * n / t - n / 2) * hts.SPACING / hts.UNITS_PER_M
    f = (centre_m + side_m / 2) * ground.shape[0] / side_m - 0.5
    return np.clip(_bilinear(ground, f, f) + 0.5, 0, 255).astype(np.uint8)


def terrain_types(materials, ground, n, side_m):
    """uint32 [n, n] stock terrain types. The MW4 ids have no known names, so each id gets a type
    from the mean baked colour under it: green -> grass, neutral grey -> rock, else dirt."""
    small = _bilinear(ground, *(2 * [(np.arange(materials.shape[0]) + 0.5) * ground.shape[0] / materials.shape[0] - 0.5]))
    table = {}
    for i in np.unique(materials):
        r, g, b = small[materials == i].mean(0)
        spread = max(r, g, b) - min(r, g, b)
        table[int(i)] = GRASS if g >= r and g > b * 1.15 else MOUNTAIN if spread < 0.12 * max(r, g, b, 1) else DIRT
    pos = ((np.arange(n) - n / 2) * hts.SPACING / hts.UNITS_PER_M + side_m / 2) * materials.shape[0] / side_m
    k = np.clip(pos.astype(int), 0, materials.shape[0] - 1)
    lut = np.zeros(256, "<u4")
    for i, t in table.items():
        lut[i] = t
    return lut[materials[np.ix_(k, k)]], table


ROW_STEP = 2  # cells between two units of a row (S9)


MIN_FOE_WU = 800.0  # no enemy starts nearer than this to the first player unit (S12)


def pick_spots(open_cells, enemies=3, lance=PLAYERS, near_wu=1500.0, far_wu=3000.0, level=None, foe_deg=0.0, row=False):
    """Player cells near the map centre and enemy cells 300 to 600 m away, all in the largest region
    and, where the map has room for it, on `level` ground. The first enemy lies `foe_deg` degrees south of
    east (the lattice angle, rows run south), the others evenly round the circle. `row`: the players stand in
    one east-west row, ROW_STEP cells apart, the unit in the middle first (the game's camera starts on the first unit)."""
    lab, sizes = regions(open_cells)
    if len(sizes) < 2:
        raise MissionError("no passable cell")
    main = lab == int(np.argmax(sizes))
    room = main.copy()  # two clear cells on every side
    for dr in range(-2, 3):
        for dc in range(-2, 3):
            room &= np.roll(np.roll(main, dr, 0), dc, 1)
    if level is not None and (room & level).sum() >= 500:
        room &= level
    cells = np.argwhere(room)
    if not len(cells):
        raise MissionError("no open spot for a unit")
    mid = open_cells.shape[0] / 2
    start = cells[np.argmin(((cells - mid) ** 2).sum(1))]
    d = np.hypot(*(cells - start).T)
    players = [start]
    if row:
        span = np.arange(lance) * ROW_STEP
        w = room.shape[1] - span[-1]
        ok = room[:, :w].copy()
        for k in span:
            ok &= room[:, k:k + w]
        found = np.argwhere(ok)
        if not len(found):
            raise MissionError("no open row of %d units" % lance)
        start = found[np.argmin(((found - mid) ** 2).sum(1))]
        d = np.hypot(*(cells - start).T)
        players = [start + (0, int(k)) for k in span]
        players = [players[lance // 2], *players[:lance // 2], *players[lance // 2 + 1:]]
    for p in cells[np.argsort(d, kind="stable")]:
        if len(players) == lance:
            break
        if min(np.abs(p - q).max() for q in players) >= 4:
            players.append(p)
    ring = cells[(d * CELL_WU >= near_wu) & (d * CELL_WU <= far_wu)]
    foes = []
    for k in range(enemies):
        if not len(ring):
            break
        want = 2 * np.pi * k / enemies + np.radians(foe_deg)
        ang = np.arctan2(ring[:, 0] - start[0], ring[:, 1] - start[1])
        p = ring[np.argmin(np.abs(np.angle(np.exp(1j * (ang - want)))))]
        if all(np.abs(p - q).max() >= 4 for q in foes):
            foes.append(p)
    if len(players) < lance:
        raise MissionError("no room for the player units")
    if not foes:
        raise MissionError("no open ground 300 to 600 m from the player start for an enemy")
    if min(np.hypot(*(np.array(f) - start)) * CELL_WU for f in foes) < MIN_FOE_WU:
        raise MissionError("an enemy would start nearer than %d world units" % MIN_FOE_WU)
    as_int = lambda ps: [(int(r), int(c)) for r, c in ps]  # noqa: E731
    return as_int(players), as_int(foes), sizes


def object2_count(raw):
    """Packets in the install's object2.pak: the first package chassis gets this object number."""
    magic, first = struct.unpack_from("<II", raw)
    if magic != 0xFEEDFACE or first % 4 or first < 8:
        raise MissionError("object2.pak has no PacketFile header")
    return first // 4 - 2


# Mods the game lists as add-on picks and mounts only when the launch names them (mclib/campaign_mod_catalogue.h).
NOT_PICKS = ("mw5_mechs", "mw5-vehicles", "bt2018_mechs", "mc2-industrial-kit", "mc2-vehicle-kit")  # exact names; sample_* is a prefix


def _manifest(folder):
    try:
        data = json.loads((folder / "mod.json").read_text("utf-8"))
    except (OSError, ValueError):
        return None
    return data if isinstance(data, dict) else None


def _is_pick(name, manifest):
    """True for a mod the add-on catalogue lists (mounted only when named)."""
    if name.startswith("sample_") or name in NOT_PICKS or name.startswith(".") or "," in name or ";" in name:
        return False
    if manifest.get("type") == "campaign" or manifest.get("campaign") or manifest.get("hidden"):
        return False
    return manifest.get("type") not in ("textures", "texture") and manifest.get("radioGroup") != "texture-quality"


def _chassis_of(text):
    """(lowercase id, lowercase stem) of a chassisdef the registry accepts, else None: a [Chassis] block, a
    non-core id with one colon, a Stem and a Payload above zero (parse() in code/package_chassis_registry.cpp)."""
    if not re.search(r"(?im)^\s*\[Chassis\]", text):
        return None
    ident = re.search(r'(?im)^\s*st\s+ChassisId\s*=\s*"([^"]+)"', text)
    stem = re.search(r'(?im)^\s*st\s+Stem\s*=\s*"([^"]+)"', text)
    pay = re.search(r"(?im)^\s*f\s+Payload\s*=\s*([-0-9.eE+]+)", text)
    if not (ident and stem and pay):
        return None
    ident = ident[1].lower()
    if ident.startswith("core:") or not re.fullmatch(r"[a-z][a-z0-9_]{0,31}:[a-z][a-z0-9_]{0,63}", ident):  # qualified_id.h
        return None
    try:
        if float(pay[1]) <= 0:
            return None
    except ValueError:
        return None
    return ident, stem[1].lower()


def chassis_ids(mods, deps=()):
    """Every ChassisId the game registers when it mounts the mods folder with `deps` named (MC2_MOD_DEPS): a pick
    mounts only when named, other mods always; a mod needs a mod.json that declares package_chassis
    (code/package_chassis_registry.cpp, mclib/vfs.cpp). The registry sorts the ids."""
    ids, stems = [], set()
    for folder in sorted(Path(mods).iterdir()):
        manifest = _manifest(folder) if folder.is_dir() else None
        if manifest is None or "package_chassis" not in (manifest.get("capabilities") or []):
            continue
        if manifest.get("type") == "campaign" or manifest.get("campaign") or any(
                (folder / "data" / d).exists() for d in ("campaign", "campaigns")):
            continue
        if _is_pick(folder.name, manifest) and folder.name not in deps:
            continue
        for f in sorted(folder.glob("data/defs/chassis/**/chassisdef.fit")):
            got = _chassis_of(f.read_text("latin-1"))
            if got and got[0] not in ids and got[1] not in stems:  # the registry keeps the first of a duplicate id or stem
                ids.append(got[0])
                stems.add(got[1])
    return ids


def object_number(count, ids, mine):
    """The object number the registry gives `mine`: after the object2 packets, in sorted ChassisId order
    (code/package_chassis_registry.cpp). Adding another chassis mod later can move it."""
    ids, mine = sorted({i.lower() for i in ids}), mine.lower()  # the registry lowercases ids before it sorts
    if mine not in ids:
        raise MissionError("chassis %s is not among the mods' chassis ids" % mine)
    return count + ids.index(mine)


def require_files(mods, mech, stock):
    """Stop with a clear message when a file the mission needs is missing: the mech mod's own files
    and the stock pilots and brains (as the mapgen writer checks them)."""
    stem = stem_of(mech)
    root = Path(mods) / stem
    need = ["mod.json", "data/defs/chassis/mw4/%s/chassisdef.fit" % mech.lower(), "data/objects/%s.csv" % stem,
            "data/tgl/%s.glb" % stem]
    gone = [n for n in need if not (root / n).is_file()]
    if gone:
        raise MissionError("run the mech command for %s first; missing in %s: %s" % (mech, root, ", ".join(gone)))
    gone = [d for d in STOCK_PILOTS if not stock.has("data/missions/warriors/" + d)]
    if gone:
        raise MissionError("missing stock pilot/brain file: %s" % ", ".join(gone))


def run_overrides(mods, mechs):
    """The run clips of the converted mechs for the mission mod: the game reads anims.json from the active mod only,
    so the mission carries one entry for each mech and the clip twice (data/anim_overrides and data/tgl)."""
    entries, files = [], {}
    for m in mechs:
        stem = stem_of(m)
        clip = (Path(mods) / stem / "data" / "tgl" / (stem + "_run.agl")).read_bytes()
        entries.append({"type": "anim", "replaces": "mech:" + stem, "gesture": "Run", "source": stem + "_run.agl",
                        "fallback": "stock"})
        files["data/anim_overrides/%s_run.agl" % stem] = files["data/tgl/%s_run.agl" % stem] = clip
    files["data/anim_overrides/anims.json"] = json.dumps({"overrides": entries}, indent=2).encode("ascii")
    return files


def mission_fit(template, stem, title, n, players, foes, chassis=None, water_wu=None, foe_chassis=None):
    from tools.mapgen.mission_writer import blocks, set_field
    t = blocks(template)
    missing = [k for k in (*KEEP, "part2", "part6", "team0objective1") if k not in t]
    if missing:
        raise MissionError("stock mission lacks %s" % missing)

    def edit(block, values):
        for k, v in values.items():
            block = set_field(block, k, v)
        return block
    spots = [(p, True) for p in players] + [(p, False) for p in foes]
    x, y = cell_world(*players[0], n)
    half = n * hts.SPACING / 2
    out = ["FITini\n"]
    edits = {"cameras": {"PositionX": x, "PositionY": y, "StartRotation": 0, "NewScale": 0.6},
             "terrain": {"TerrainMinX": -half, "TerrainMinY": half}, "water": {"Elevation": -10000 if water_wu is None else "%.6f" % water_wu},
             "missionsettings": {"MissionName": '"%s"' % title, "MissionNameUseResourceString": "FALSE",
                                 "BlurbUseResourceString": "FALSE", "Blurb2UseResourceString": "FALSE"}}
    out += [edit(t[k], edits.get(k, {})) for k in KEEP]
    out.append('[ColorMap]\nst ColorMapName = "%s"\n' % stem)
    out += ["[Warriors]\nul NumWarriors = %d\n" % len(spots), "[Parts]\nul NumParts = %d\n" % len(spots), "[Teams]\n"]
    for commander in (0, 1):
        ids = [i for i, (_, mine) in enumerate(spots, 1) if mine == (commander == 0)]
        out.append("[Commander%dGroup:0]\nl[12] Mates = %s,\n" % (
            commander, ",".join(map(str, ids + [0] * (12 - len(ids))))))
    for i, (p, mine) in enumerate(spots, 1):
        px, py = cell_world(*p, n)
        profile, brain = ("pmwhacksaw", "PBrain") if mine else ("PMWRegular", "SBGuard")
        out.append('[Warrior%d]\nst Profile = "%s"\nst Brain = "%s"\nl NumCells = 0\nl NumStaticVars = 0\n' % (
            i, profile, brain))
        part = re.sub(r"^\[Part\d+\]", "[Part%d]" % i, t["part2" if mine else "part6"])
        values = {"Pilot": i, "PositionX": px, "PositionY": py, "SquadNum": i, "AlternativeStartIndex": 0}
        own = chassis[i - 1] if mine and chassis and i <= len(chassis) else None
        own = own or (foe_chassis[i - len(players) - 1] if not mine and foe_chassis and i - len(players) <= len(foe_chassis) else None)
        if own:
            values.update(ObjectNumber=own[1], CSVFile='"%s"' % own[0], VariantNumber=VARIANT)
        out.append(edit(part, values))
    fx, fy = cell_world(*foes[0], n)
    goal = edit(t["team0objective1"], {
        "Title": '"Destroy all enemies"', "Description": '"Destroy all enemies"', "TitleUseResourceString": "FALSE",
        "DescriptionUseResourceString": "FALSE", "ActivateOnFlag": "FALSE", "NumActions": 0, "NumConditions": 1,
        "NumFailureConditions": 0, "NumFailureActions": 0, "MarkerX": fx, "MarkerY": fy})
    out += ["[Team0Objectives]\nul NumObjectives = 1\n", goal.replace("[Team0Objective1]", "[Team0Objective0]"),
            '[Team0Objective0Condition0]\nul ConditionSpecies = 0\nst ConditionSpeciesString = "DestroyAllEnemyUnits"\n']
    out += ["[Team%dObjectives]\nul NumObjectives = 0\n" % k for k in range(1, 8)]
    out += ["[Player%d]\nl DefaultTeam = %d\n" % (k, k == 1) for k in range(8)]
    out += ['[Script]\nst ScenarioScript = "%s"\n' % stem, "FITend\n"]
    return "\n".join(out).replace("\n", "\r\n").encode("latin-1")


def campaign_fit(stem):
    return ('FITini\n\n[Campaign]\n\nl GroupCount = 1\nl CBills = 60000\nl NameID = 60021\nst FinalVideo = ""\n\n'
            '[Group0]\n\nl NumberToComplete = 1\nl MissionCount = 1\nst OperationFile = "MCL_CM_op1_1"\n'
            'st Video = ""\nl Tune = 22\n\n[Group0Mission0]\n\nst FileName = "%s"\nb Mandatory = TRUE\n'
            'st PurchaseFile = "purchase01"\nb PlayLogistics = 0\nb PlaySalvage = 0\nb PlayPilotPromotion = 0\n'
            'b PlayPurchasing = 0\nb PlaySelection = 0\n\nFitEnd\n' % stem)


def _tga(rgb):
    s = io.BytesIO()
    Image.fromarray(rgb).save(s, format="TGA")
    return s.getvalue()


def build(raster, ground, materials, stem, title, template_pak, template_fit, chassis=None, lance=PLAYERS,
          enemies=3, foe_deg=0.0, placed=None, row=False, water_m=None, foe_chassis=None):
    """({relative path: bytes}, pak, report) of the whole mod; no file is written.
    `ground`/`materials` None: the map's own images could not be read, the ground is PLAIN_GROUND.
    `chassis`: (converted mech mod, object number), or a list of them: one for each of the first player units.
    `row`: the player units stand in one east-west row, the middle one first.
    `foe_chassis`: the same for the enemy units, in order: a named enemy is a converted mech, the others stay stock (S12).
    `water_m`: the map's water level in metres (None: no water, the mission's level stays at -10000).
    `placed`: place_props() of the map's buildings and props: their cells are blocked, their records and files join."""
    from tools.mapgen.move_writer import build_move, validate_move
    from tools.mission_codec import encode_objects, packet
    from tools.pak_append import PacketRecord, make_zlib_payload
    n = raster.n
    if chassis and isinstance(chassis[0], str):
        chassis = [chassis]
    if raster.holes:
        raise MissionError("map has %d holes" % raster.holes)
    if raster.heights.shape != (n, n) or not np.isfinite(raster.heights).all():
        raise MissionError("bad height grid")
    source = "map ground images" if ground is not None else "plain %r: ground images not readable" % (PLAIN_GROUND,)
    if ground is None:
        ground = np.full((16, 16, 3), PLAIN_GROUND, np.uint8)
    if materials is None:
        materials = np.zeros((16, 16), np.uint8)
    types, table = terrain_types(materials, ground, n, raster.side_m)
    flags = cell_flags(raster.heights, raster.inside)
    if placed:
        flags[placed["blocked"] & ((flags & mw4map.PASSABLE) != 0)] = BLOCKED
    open_cells = (flags & mw4map.PASSABLE) != 0
    players, foes, _ = pick_spots(open_cells, enemies, lance, level=level_cells(raster.heights), foe_deg=foe_deg, row=row)
    colour = colour_map(ground, n, raster.side_m)
    water_wu = None if water_m is None else water_m * raster.units_per_m
    movement = build_move(flags)
    move = validate_move(movement, n * CELLS)
    tac = np.asarray(Image.fromarray(colour).resize((128, 128), Image.Resampling.BOX))
    try:
        sample = vertex_sample(template_pak)
    except PacketError as x:
        raise MissionError(str(x)) from None
    packets = [terrain_packet(raster.heights, types, sample, water_wu), encode_objects(placed["records"] if placed else []),
               struct.pack("<i", 0), _tga(tac), *movement]
    files = {**(placed["files"] if placed else {}), "data/missions/%s.fit" % stem: mission_fit(template_fit, stem, title, n, players, foes, chassis, water_wu, foe_chassis),
             "data/missions/%s.abl" % stem:
                 ("module %s : integer;\ncode\n    return(0);\nendmodule.\n" % stem).encode("ascii"),
             "data/textures/%s.tga" % stem: _tga(colour),
             "data/textures/%s.burnin.tga" % stem: _tga(colour),
             "data/campaign/%s.fit" % stem: campaign_fit(stem).encode("ascii"),
             "mod.json": (json.dumps({
                 "schema": "mc2-mod/1", "id": stem, "name": title, "version": "1.0.0", "type": "campaign",
                 "dependencies": list(dict.fromkeys(c[0] for c in [*(chassis or ()), *(foe_chassis or ())])),
                 "description": "Converted on this PC from the player's own files. Do not share."},
                 indent=2) + "\n").encode("ascii")}
    report = {"stem": stem, "n": n, "side_m": raster.side_m, "holes": raster.holes,
              "err_median_m": raster.err_median_m, "err_p95_m": raster.err_p95_m, "err_max_m": raster.err_max_m,
              "height_min_wu": float(raster.heights.min()), "height_max_wu": float(raster.heights.max()),
              **mw4map.passability(raster.heights, raster.inside, flags), "landmark": mw4map.landmark(raster),
              "ground": source, "water_m": water_m,
              "water_vertices": 0 if water_m is None else int((raster.heights <= water_wu + WATER_SLACK_WU).sum()), "colour_map_side": int(colour.shape[0]), "terrain_type_of_material": table,
              **({"placed": placed["report"]} if placed else {}), "player_cell": players[0], "player_wu": cell_world(*players[0], n), "players": len(players), "enemies": len(foes), "move": move}
    records = [PacketRecord(i, 4, make_zlib_payload(p)) for i, p in enumerate(packets)]
    return files, (records, packets, packet), report


def write(out, stem, files, pak):
    """Write the mod folder `out`; files are replaced whole, never rewritten in place."""
    from tools.pak_append import write_pak
    records, packets, packet = pak
    out = Path(out)
    target = out / "data" / "missions" / (stem + ".pak")
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp = target.with_suffix(".tmp")
    write_pak(records, tmp)
    raw = tmp.read_bytes()
    for i, p in enumerate(packets):
        if packet(raw, i) != p:
            raise MissionError("pak round trip failed at packet %d" % i)
    tmp.replace(target)
    write_files(out, files)


def write_files(out, files):
    for name, data in files.items():
        p = out / name
        p.parent.mkdir(parents=True, exist_ok=True)
        tmp = p.with_name(p.name + ".tmp")
        tmp.write_bytes(data)
        tmp.replace(p)


# S6: the buildings and props of a mission's `.contents`. The file is a u16 and then records that each start with
# u32 size (the walk ends 2 bytes short of the file). Offsets are from the record's first byte, the u16 before the size:
#   +18 u32 class: 0x42d building, 0x491 prop (0x1d5 drop zones, 0x4c7 nav points, the rest units; not placed here)
#   +30 12 f32: three rows of [R | T], T in metres (T.y is the height), a point p lies at R p + T
#   +88 u32 model key: the records of one model share it (1335 is urban_lg_01 and its `urban_lg_NNNN` copies)
#   +94 u16 id, +96 u16 tag: the record's entry in the mission's `{NameTable}` (section tag / 256, index id)
BUILDING, PROP = 0x42D, 0x491
NAMED = {BUILDING: 0, PROP: 12}  # the name-table section each class is listed in
CONTENTS_MIN, PLACED_MIN = 22, 98  # a record holds its class; a building or prop holds the fields down to +98
SAMPLE_M = 2.0  # footprint samples lie at most this far apart: a quarter of a movement cell
SOLID_M = 1.5  # a triangle that never rises this high above the object's origin (a floor, a decal) blocks nothing


def mission_files(vbd):
    """(`.contents`, `{NameTable}`) bytes of a mission archive: its one `.contents` outside DropZones and its one name table."""
    found = {}
    for e in vbd.entries:
        low = e.name.lower()
        kind = "contents" if low.endswith(".contents") and BS + "dropzones" + BS not in low else             "table" if low.endswith("{nametable}") else None
        if kind:
            found.setdefault(kind, []).append(e.name)
    if {k: len(v) for k, v in found.items()} != {"contents": 1, "table": 1}:
        raise MissionError("mission archive has %s, not one `.contents` and one name table" % {k: len(v) for k, v in found.items()})
    raws = [vbd.read(found[k][0]) for k in ("contents", "table")]
    if any(isinstance(r, Encrypted) for r in raws):
        raise MissionError("mission placement is encrypted")
    return raws


def name_table(raw):
    """[[name per entry] per section]; section k has tag 256 * k and entry i has id i, or MissionError."""
    sections, p = [], 4
    try:
        while p < len(raw):
            count, = struct.unpack_from("<I", raw, p)
            p += 4
            names = []
            for i in range(count):
                n, = struct.unpack_from("<I", raw, p)
                ident, tag = struct.unpack_from("<HH", raw, p + 5 + n)
                if raw[p + 4 + n:p + 5 + n] != b"\0" or (ident, tag) != (i, 256 * len(sections)):
                    raise MissionError("name table entry %d of section %d is not as expected" % (i, len(sections)))
                names.append(raw[p + 4:p + 4 + n].decode("latin-1"))
                p += n + 9
            sections.append(names)
    except struct.error:
        raise MissionError("name table ends inside an entry") from None
    return sections


def contents_records(raw):
    """[(offset, size)] of every record; the walk must end exactly 2 bytes before the end of the file."""
    p, out = 0, []
    while len(raw) - p > 6:
        size, = struct.unpack_from("<I", raw, p + 2)
        if size < CONTENTS_MIN or p + size > len(raw):
            raise MissionError("contents record at %d has size %d" % (p, size))
        out.append((p, size))
        p += size
    if len(raw) - p != 2:
        raise MissionError("contents walk ends %d bytes before the end of the file, not 2" % (len(raw) - p))
    return out


def placements(raw, table):
    """[(name, model key, matrix [3, 4], class)] of every building and prop record, named through the table."""
    seen, out = set(), []
    for p, size in contents_records(raw):
        cls, = struct.unpack_from("<I", raw, p + 18)
        if cls not in NAMED:
            continue
        if size < PLACED_MIN:
            raise MissionError("building record at %d has size %d" % (p, size))
        key, = struct.unpack_from("<I", raw, p + 88)
        ident, tag = struct.unpack_from("<HH", raw, p + 94)
        names = table[NAMED[cls]] if NAMED[cls] < len(table) else []
        m = np.array(struct.unpack_from("<12f", raw, p + 30), float).reshape(3, 4)
        if tag != 256 * NAMED[cls] or ident >= len(names) or (tag, ident) in seen or not np.isfinite(m).all():
            raise MissionError("record at %d does not name one table entry once (tag %d id %d)" % (p, tag, ident))
        seen.add((tag, ident))
        out.append((names[ident], key, m, cls))
    return out


def model_dir(have, name):
    """The folder of one model in props.mw4 (`buildings` or `culturals`) or None; `have` is the set of lowercase entry
    names. The name is tried as it is and without its `_NNNN` copy number."""
    for n in (name.lower(), re.sub(r"_\d{4}$", "", name.lower())):
        for folder in ("buildings", "culturals"):
            if folder + BS + n + BS + n + ".erf" in have:
                return folder + BS + n + BS + n
    return None


def static_mesh(props, textures, path):
    """[(texture, verts, normals, uvs, tris)] of the highest detail level, or MissionError naming why not."""
    from .erf import ErfError, parse_mech_part
    try:
        data = props.read(path + ".erf")
        if isinstance(data, Encrypted):
            raise MissionError("model is encrypted")
        prims = parse_mech_part(data).levels[0][2]
    except (ErfError, VbdError, struct.error) as x:
        raise MissionError("model not readable: %s" % str(x).split(" at ")[0]) from None
    out = []
    for p in prims:
        if not p.indices or not p.uvs or not p.normals:
            raise MissionError("a part has no faces, uvs or normals")
        v, n, t = (np.array(a, float).reshape(-1, k) for a, k in ((p.verts, 3), (p.normals, 3), (p.uvs, 2)))
        out.append((p.texture.lower(), v, n, t, np.frombuffer(p.indices, np.uint8).reshape(-1, 3).astype(int)))
    if not out:
        raise MissionError("model has no parts")
    for tex in {o[0] for o in out}:
        try:
            if isinstance(textures.read("textures" + BS + tex + ".tga"), Encrypted):
                raise MissionError("texture %s is encrypted" % tex)
        except KeyError:
            raise MissionError("texture %s is not in textures.mw4" % tex) from None
    return out


def yaw_deg(m):
    """The `rotation` of an MC2 object for an MW4 matrix: MW4 turns clockwise seen from above by atan2(R20, R00)
    (R sends local +X to world (R00, R20) and MC2 north is -Z), and the game's positive yaw is anticlockwise."""
    return -float(np.degrees(np.arctan2(m[2, 0], m[0, 0])))


def footprint(prims, m, n):
    """bool [3n, 3n]: movement cells under the model's solid triangles, placed by the matrix m (MW4 metres)."""
    cells = np.zeros((n * CELLS, n * CELLS), bool)
    k = hts.UNITS_PER_M
    for _, v, _, _, f in prims:
        tri = (v @ m[:, :3].T + m[:, 3])[f]  # [t, 3, 3]
        for t, rise in zip(tri, v[f][:, :, 1].max(1)):
            if rise < SOLID_M:
                continue
            q = max(int(np.ceil(np.linalg.norm(t[[1, 2, 0]][:, [0, 2]] - t[:, [0, 2]], axis=1).max() / SAMPLE_M)), 1)
            a, b = np.meshgrid(np.arange(q + 1) / q, np.arange(q + 1) / q)
            ok = a + b <= 1 + 1e-9
            pts = t[0] + np.outer(a[ok], t[1] - t[0]) + np.outer(b[ok], t[2] - t[0])
            col = np.floor(pts[:, 0] * k / CELL_WU + n * CELLS / 2).astype(int)
            row = np.floor(n * CELLS / 2 + pts[:, 2] * k / CELL_WU).astype(int)
            fit = (col >= 0) & (col < n * CELLS) & (row >= 0) & (row < n * CELLS)
            cells[row[fit], col[fit]] = True
    return cells


def prop_pool(cat):
    """[(object number, lowercase appearance)] of stock props that carry nothing else (no light, flag or vehicle)."""
    seen, out = set(), []
    for i, v in sorted(cat.items()):
        a = v["appearance"].lower()
        if v["class"] == "prop" and a not in seen and not re.search(r"light|beacon|flag|sign|prop$", a):
            seen.add(a)
            out.append((i, a))
    return out


def place_props(raw, table, props, textures, pool, raster):
    """The map's buildings and props as {"records", "files", "blocked", "report"}; no file is written. A model that
    cannot be read or has no stock slot is a listed gap (its objects are named in `missing`), never a box."""
    from .mech import static_glb
    plan = placements(raw, table)
    named = sum(len(table[i]) for i in set(NAMED.values()) if i < len(table))
    have = {e.name.lower() for e in props.entries}
    by_key = {}
    for name, key, _, _ in plan:
        by_key.setdefault(key, []).append(name)
    models, missing = {}, []
    for key, names in by_key.items():
        path = next((d for d in (model_dir(have, n) for n in names) if d), None)
        try:
            if not path:
                raise MissionError("no model folder in props.mw4")
            models[key] = (path.split(BS)[-1], static_mesh(props, textures, path))
        except MissionError as x:
            missing += [(name, str(x)) for name in names]
    slots = dict(zip(sorted({v[0] for v in models.values()}), pool))
    files, overrides, done = {}, [], set()
    for stem, prims in sorted({v[0]: v[1] for v in models.values() if v[0] in slots}.items()):
        files["data/model_overrides/%s/%s.glb" % (stem, stem)] = static_glb(stem, prims)
        overrides.append({"type": "model", "class": "staticProp", "replaces": "staticProp:" + slots[stem][1],
                          "source": "%s/%s.glb" % (stem, stem), "renderOnly": True, "scale": 1.0, "fallback": "stock"})
        for tex in {p[0] for p in prims} - done:
            done.add(tex)
            im = Image.open(io.BytesIO(textures.read("textures" + BS + tex + ".tga")), formats=["TGA"])
            out = io.BytesIO()
            im.convert("RGBA" if "A" in im.getbands() else "RGB").save(out, format="TGA")
            files["data/tgl/128/%s.tga" % tex] = out.getvalue()
    n = raster.n
    blocked = np.zeros((n * CELLS, n * CELLS), bool)
    records = []
    for name, key, m, _ in plan:
        model = models.get(key)
        if model is None:
            continue
        if model[0] not in slots:
            missing.append((name, "no free stock prop slot for %s" % model[0]))
            continue
        x, z = m[0, 3] * hts.UNITS_PER_M, m[2, 3] * hts.UNITS_PER_M
        fz, fx = z / hts.SPACING + n // 2, x / hts.SPACING + n // 2
        iz, ix = min(max(int(fz), 0), n - 2), min(max(int(fx), 0), n - 2)
        wz, wx = min(max(fz - iz, 0), 1), min(max(fx - ix, 0), 1)
        h = raster.heights[iz:iz + 2, ix:ix + 2].astype(float)
        height = (h[0, 0] * (1 - wz) + h[1, 0] * wz) * (1 - wx) + (h[0, 1] * (1 - wz) + h[1, 1] * wz) * wx
        records.append((slots[model[0]][0], x, -z, float(height), yaw_deg(m), 0, -1, -1, 0, 0))
        blocked |= footprint(model[1], m, n)
    files["data/model_overrides/models.json"] = (json.dumps({"overrides": overrides}, indent=1) + "\n").encode("ascii")
    report = {"table_objects": named, "placed": len(records), "difference": named - len(records),
              "missing": sorted(missing), "models": len(slots), "stock_slot_of_model": {m: s[1] for m, s in slots.items()},
              "blocked_cells": int(blocked.sum()), "contents_records": len(contents_records(raw))}
    return {"records": records, "files": files, "blocked": blocked, "report": report}


def chirality(arm):
    """+1 when left joints sit at +X with +Z forward and +Y up (right-handed), -1 when mirrored, 0 unclear."""
    def world_x(name):
        x = np.eye(4)
        while name:
            j = arm.joints[name]
            m = np.eye(4)
            m[:3] = np.array(j.matrix).reshape(3, 4)
            x, name = m @ x, j.parent
        return x[0, 3]
    votes = [np.sign(world_x(n) - world_x("joint_r" + n[7:])) for n in arm.joints
             if n.startswith("joint_l") and "joint_r" + n[7:] in arm.joints]
    return int(np.sign(sum(votes)))

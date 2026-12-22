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
from collections import deque
from pathlib import Path

import numpy as np
from PIL import Image

from . import heights as hts
from .vbd import Encrypted

BS = chr(92)
CELLS = 3  # MC2 movement cells per vertex step
CELL_WU = hts.SPACING / CELLS
MATERIAL_SIDE = 256
CLIFF_RISE = hts.SPACING * float(np.sin(np.radians(45.0)))  # editor/EditorData_save.cpp CliffTerrainAngle
BLOCKED, OPEN, BORDER = 2, 0x402, 0x200
GRASS, DIRT, MOUNTAIN = 9, 4, 6  # stock terrain types (mclib/dmapdata.h)
PLAYERS = 3
KEEP = ("cameras", "water", "terrain", "artillery", "missionsettings", "weather", "thesky", "music")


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


def tile_grid(vbd, mapname):
    """(rows, cols) of the AA..DD tiles; first letter = Z row, second = X column."""
    pat = re.compile(re.escape("maps" + BS + mapname.lower() + BS) + "([a-d])([a-d])[.]erf")
    tiles = {(ord(m[1]) - 97, ord(m[2]) - 97) for m in (pat.fullmatch(e.name.lower()) for e in vbd.entries) if m}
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


def cell_flags(heights, inside):
    """uint32 [3n, 3n] MC2 movement flags. A quad is blocked when a step along an edge or a diagonal
    is steeper than the stock editor's cliff rule, or when it is not fully inside the MW4 map."""
    n = heights.shape[0]
    h = heights.astype(np.float64)
    a, b, c, d = h[:-1, :-1], h[:-1, 1:], h[1:, 1:], h[1:, :-1]
    rise = np.max(np.abs([a - b, b - c, c - d, d - a, a - c, b - d]), axis=0)
    inq = inside[:-1, :-1] & inside[:-1, 1:] & inside[1:, 1:] & inside[1:, :-1]
    ok = np.zeros((n, n), bool)
    ok[:-1, :-1] = inq & (rise <= CLIFF_RISE)
    flags = np.where(np.kron(ok, np.ones((CELLS, CELLS), bool)), OPEN, BLOCKED).astype("<u4")
    flags[[0, -1], :] = BLOCKED | BORDER
    flags[:, [0, -1]] = BLOCKED | BORDER
    return flags


def regions(open_cells):
    """(labels int32 with 0 = blocked, sizes list) of 4-connected open regions."""
    lab = np.zeros(open_cells.shape, np.int32)
    sizes = [0]
    h, w = open_cells.shape
    for r0, c0 in zip(*np.nonzero(open_cells)):
        if lab[r0, c0]:
            continue
        k = len(sizes)
        lab[r0, c0] = k
        q, size = deque([(r0, c0)]), 0
        while q:
            r, c = q.popleft()
            size += 1
            for rr, cc in ((r - 1, c), (r + 1, c), (r, c - 1), (r, c + 1)):
                if 0 <= rr < h and 0 <= cc < w and open_cells[rr, cc] and not lab[rr, cc]:
                    lab[rr, cc] = k
                    q.append((rr, cc))
        sizes.append(size)
    return lab, sizes


def cell_world(r, c, n):
    return (c + 0.5 - n * CELLS / 2) * CELL_WU, (n * CELLS / 2 - r - 0.5) * CELL_WU


def level_cells(heights, rise=8.0):
    """bool [3n, 3n]: cells whose quad and all quads around it stay within `rise` world units."""
    n = heights.shape[0]
    ok = np.zeros((n, n), bool)
    w = np.lib.stride_tricks.sliding_window_view(heights, (4, 4))
    ok[1:n - 2, 1:n - 2] = np.ptp(w, axis=(2, 3)) <= rise
    return np.kron(ok, np.ones((CELLS, CELLS), bool))


def pick_spots(open_cells, enemies=3, near_wu=1500.0, far_wu=3000.0, level=None):
    """Player cells near the map centre and enemy cells 300 to 600 m away, all in the largest region
    and, where the map has room for it, on `level` ground."""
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
    for p in cells[np.argsort(d, kind="stable")]:
        if len(players) == PLAYERS:
            break
        if min(np.abs(p - q).max() for q in players) >= 4:
            players.append(p)
    ring = cells[(d * CELL_WU >= near_wu) & (d * CELL_WU <= far_wu)]
    foes = []
    for k in range(enemies):
        if not len(ring):
            break
        want = 2 * np.pi * k / enemies
        ang = np.arctan2(ring[:, 0] - start[0], ring[:, 1] - start[1])
        p = ring[np.argmin(np.abs(np.angle(np.exp(1j * (ang - want)))))]
        if all(np.abs(p - q).max() >= 4 for q in foes):
            foes.append(p)
    if len(players) < PLAYERS or not foes:
        raise MissionError("no room for the units")
    as_int = lambda ps: [(int(r), int(c)) for r, c in ps]  # noqa: E731
    return as_int(players), as_int(foes), sizes


def terrain_packet(heights, types, sample):
    """PostcompVertex array; same method as the MC1 converter's (branch claude/mc1-port, emit.py)."""
    from tools.mapgen.extract import VERTEX
    v = np.empty(heights.shape, VERTEX)
    v[:] = sample
    dr, dc = np.gradient(heights.astype(np.float64), hts.SPACING)
    nrm = np.stack((-dc, dr, np.ones_like(dr)), -1)
    v["normal"] = nrm / np.linalg.norm(nrm, axis=-1, keepdims=True)
    v["height"] = heights
    v["type"] = types
    v["texture"] = 0xFFFF0000
    for f in ("selected", "shadow", "highlight", "water"):
        v[f] = 0
    return v.tobytes()


def _vertex_sample(pak):
    from tools.mapgen.extract import VERTEX
    from tools.mission_codec import packet
    src = np.frombuffer(packet(pak, 0), VERTEX)
    good = src[(src["type"] == 2) & ((src["texture"] >> 16) == 65535) & ((src["water"] & 1) == 0)]
    if not len(good):
        raise MissionError("stock mission has no plain vertex")
    return good[0]


def mission_fit(template, stem, title, n, players, foes, chassis=None):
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
             "terrain": {"TerrainMinX": -half, "TerrainMinY": half}, "water": {"Elevation": -10000},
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
        if chassis and i == 1:
            values.update(ObjectNumber=chassis[1], CSVFile='"%s"' % chassis[0], VariantNumber=0)
        out.append(edit(part, values))
    fx, fy = cell_world(*foes[0], n)
    goal = edit(t["team0objective1"], {
        "Title": '"Destroy all enemies"', "Description": '"Destroy all enemies"', "TitleUseResourceString": "FALSE",
        "DescriptionUseResourceString": "FALSE", "ActivateOnFlag": "FALSE", "NumActions": 0, "MarkerX": fx, "MarkerY": fy})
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


def build(raster, ground, materials, stem, title, template_pak, template_fit, chassis=None):
    """({relative path: bytes}, pak, report) of the whole mod; no file is written.
    `chassis`: (converted mech mod, object number) for the first player unit."""
    from tools.mapgen.move_writer import build_move, validate_move
    from tools.mission_codec import PASSABLE, encode_objects, packet
    from tools.pak_append import PacketRecord, make_zlib_payload
    n = raster.n
    if raster.holes:
        raise MissionError("map has %d holes" % raster.holes)
    if raster.heights.shape != (n, n) or not np.isfinite(raster.heights).all():
        raise MissionError("bad height grid")
    types, table = terrain_types(materials, ground, n, raster.side_m)
    flags = cell_flags(raster.heights, raster.inside)
    open_cells = (flags & PASSABLE) != 0
    players, foes, sizes = pick_spots(open_cells, level=level_cells(raster.heights))
    colour = colour_map(ground, n, raster.side_m)
    movement = build_move(flags)
    move = validate_move(movement, n * CELLS)
    tac = np.asarray(Image.fromarray(colour).resize((128, 128), Image.Resampling.BOX))
    packets = [terrain_packet(raster.heights, types, _vertex_sample(template_pak)), encode_objects([]),
               struct.pack("<i", 0), _tga(tac), *movement]
    files = {"data/missions/%s.fit" % stem: mission_fit(template_fit, stem, title, n, players, foes, chassis),
             "data/missions/%s.abl" % stem:
                 ("module %s : integer;\ncode\n    return(0);\nendmodule.\n" % stem).encode("ascii"),
             "data/textures/%s.tga" % stem: _tga(colour),
             "data/textures/%s.burnin.tga" % stem: _tga(colour),
             "data/campaign/%s.fit" % stem: campaign_fit(stem).encode("ascii"),
             "mod.json": (json.dumps({
                 "schema": "mc2-mod/1", "id": stem, "name": title, "version": "1.0.0", "type": "campaign",
                 "dependencies": [chassis[0]] if chassis else [],
                 "description": "Converted on this PC from the player's own files. Do not share."},
                 indent=2) + "\n").encode("ascii")}
    inner = int(np.kron(raster.inside, np.ones((CELLS, CELLS), bool)).sum())
    report = {"stem": stem, "n": n, "side_m": raster.side_m, "holes": raster.holes,
              "height_min_wu": float(raster.heights.min()), "height_max_wu": float(raster.heights.max()),
              "passable_share": round(float(open_cells.sum()) / inner, 4),
              "largest_region_share": round(max(sizes) / inner, 4), "regions": len(sizes) - 1,
              "colour_map_side": int(colour.shape[0]), "terrain_type_of_material": table,
              "player_cell": players[0], "player_wu": cell_world(*players[0], n), "enemies": len(foes), "move": move}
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

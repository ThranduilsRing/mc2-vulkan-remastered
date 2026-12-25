"""Assemble one converted MC1 scenario as an MC2 mission (T21): pak, fit, abl, includes, brains.

The template tree (a stock MC2 data root) supplies the
terrain vertex sample and the camera, sky, weather and music FIT blocks.
"""

from __future__ import annotations

import io
import json
import re
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image

from . import reach, abl_rewrite, abl_text, actor_ids, bridges, content, deploy, drive, footplace, footprint, heights, move, naming, objectives, obj_teams, parts, pilots, ranges, settings, tiles, timers, vehicle_types, water
from . import terrain_look as terrain_look_mod
from .dat import read_dat
from .elv import read_elv
from .errors import ConvertError
from .fit import parse_fit, write_fit
from .fst import Mc1Fst
from .geom import cell_center_world, world_to_cell
from .mission_src import read_mission
from .obj import read_obj
from .placement import ANCHOR_CLASSES, TENT, forest, off_the_walls, place, walls

STAND_INS_PATH = Path(__file__).with_name("stand_ins.json")


def load_stand_ins(mc1_root: Path) -> dict:
    """Our table of stand-ins, with each object's name and class as the player's own MC1 gives them."""
    from .pak import read_packets
    table = json.loads(STAND_INS_PATH.read_text(encoding="utf-8"))
    packets = read_packets((Path(mc1_root) / "DATA/OBJECTS/OBJECT2.PAK").read_bytes())
    table["object_names"] = {}
    for k in table["objects"]:
        raw = packets[int(k)].data if int(k) < len(packets) else b""
        name, cls = re.search(rb'Name\s*=\s*"([^"]+)"', raw), re.search(rb"ObjectTypeNum\s*=\s*(\d+)", raw)
        if name and cls:
            table["object_names"][k] = [name[1].decode("latin-1"), int(cls[1])]
    return table
KEEP_BLOCKS = ("cameras", "water", "terrain", "artillery", "missionsettings", "weather", "thesky", "music")
STOCK_INCLUDES = frozenset({"misconst.abi", "oconst.abi", "unitconst.abi", "ubinit.abi"})


def _template_pak_vertex(template_pak: bytes) -> np.void:
    from tools.mapgen.extract import VERTEX
    from tools.mission_codec import packet
    source = np.frombuffer(packet(template_pak, 0), VERTEX)
    choices = source[(source["type"] == 2) & ((source["texture"] >> 16) == 65535) & ((source["water"] & 1) == 0)]
    if not len(choices):
        raise ConvertError("template has no stock grass vertex sample")
    return choices[0]


def terrain_packet(side: int, vertex_heights: list[float], body: list[bool], sample: np.void,
                   types: np.ndarray | None = None, roads: np.ndarray | None = None) -> bytes:
    from tools.mapgen.extract import VERTEX
    v = np.empty((side, side), VERTEX)
    v[:] = sample
    h = np.asarray(vertex_heights, dtype=np.float32).reshape(side, side)
    v["height"] = h
    # z-up normals; the engine recomputes normals and water flags on load.
    v["normal"] = (0, 0, 1)
    for f in ("selected", "shadow", "highlight"):
        v[f] = 0
    v["water"] = np.asarray(body, dtype=np.uint8).reshape(side, side)
    if types is not None:
        v["type"] = np.asarray(types, dtype="<u4").reshape(side, side)
    if roads is not None:
        v["texture"] = (v["texture"] & 0xFFFF) | (np.asarray(roads, dtype="<u4").reshape(side, side) << 16)
    return v.tobytes()


def tacmap_position(row: float, col: float, side: int) -> tuple[float, float]:
    """MC1 diagonal screen axes, normalized to the playable diamond's bounds."""
    return 0.5 + (col - row) / side, (col + row) / side - 0.5


def tacmap_cover(dat) -> list:
    """The minimap colour of each MC1 overlay tile: forest, road, rail, wall; None elsewhere."""
    of = lambda t: ((54, 78, 38) if t in (62, 63) else (128, 122, 104) if 1 <= t <= 40 or t in (55, 57, 66, 68, 70)
                    else (96, 72, 48) if 41 <= t <= 52 else (150, 150, 145) if t in (60, 64) else None)
    return [of(v.overlay_type & 0x3FFF) if v.cls else None for v in dat.vertices]


def tacmap_packet(side: int, body: list[bool], placements, cover=None) -> bytes:
    px = np.zeros((128, 128, 3), np.uint8)
    w = np.asarray(body, dtype=bool).reshape(side, side)
    ys, xs = np.mgrid[0:128, 0:128]
    # Inverse map at pixel centres; the source diamond fills the output square.
    x, y = (xs + 0.5) / 128, (ys + 0.5) / 128
    c, r = (x + y) / 2, (y - x + 1) / 2
    valid = (abs(c - 0.5) + abs(r - 0.5) <= 0.5)
    px[valid] = (85, 105, 58)
    px[valid & w[(r * side).astype(int), (c * side).astype(int)]] = (45, 80, 130)
    if cover is not None:
        has = np.array([v is not None for v in cover]).reshape(side, side)
        colour = np.array([v or (0, 0, 0) for v in cover], np.uint8).reshape(side, side, 3)
        rr, cc = (r * side).astype(int).clip(0, side - 1), (c * side).astype(int).clip(0, side - 1)
        on = valid & has[rr, cc]
        px[on] = colour[rr, cc][on]
    for p in placements:
        if p.anchored:
            x, y = tacmap_position(*p.cell, side * 3)
            if 0 <= x < 1 and 0 <= y < 1:
                r, c = int(y * 128), int(x * 128)
                px[max(r - 1, 0):min(r + 2, 128), max(c - 1, 0):min(c + 2, 128)] = (165, 165, 160)      # not red: red is the enemy
    stream = io.BytesIO()
    Image.fromarray(px).convert("RGBA").save(stream, format="TGA")   # 32 bit: the briefing refuses less (mission_init_caps.h)
    return stream.getvalue()


def _read_text(fst: Mc1Fst, name: str) -> str:
    return fst.read(name).decode("latin-1")


def _collect_includes(fst: Mc1Fst, src: str, seen: dict[str, str]) -> None:
    for _s, _e, name in abl_text.includes(src):
        low = name.lower()
        if low in STOCK_INCLUDES or low in seen:
            continue
        key = f"data/missions/{low}"
        if not fst.has(key):
            raise ConvertError(f"include {name!r} not found in MC1 MISSION.FST")
        seen[low] = _read_text(fst, key)
        _collect_includes(fst, seen[low], seen)


def _mission_fit(template_fit: bytes, mission, m_blocks, side: int, wblock, stem: str, start,
                 mission_settings: list[tuple[str, object]] | None = None) -> bytes:
    from tools.mapgen.mission_writer import blocks, set_field
    original = blocks(template_fit)
    sel = {k: original[k] for k in KEEP_BLOCKS}
    x, y = start
    # MC1 looks from -135 (235, owner reference MC1-PARITY-1221)
    for k, v in (("PositionX", x), ("PositionY", y), ("StartRotation", -135), ("NewScale", 0.6)):
        sel["cameras"] = set_field(sel["cameras"], k, v)
    half = side * 64
    for k, v in (("TerrainMinX", -half), ("TerrainMinY", half)):
        sel["terrain"] = set_field(sel["terrain"], k, v)
    sel["water"] = set_field(sel["water"], "Elevation", wblock["Elevation"] if wblock else -10000)
    if wblock:
        sel["water"] = set_field(sel["water"], "ShallowDepth", wblock["ShallowDepth"])
    for k, v in mission_settings or (("MissionName", f'"{stem}"'), ("MissionNameUseResourceString", "FALSE"),
                                     ("BlurbUseResourceString", "FALSE"), ("Blurb2UseResourceString", "FALSE")):
        sel["missionsettings"] = set_field(sel["missionsettings"], k, v, "l" if k.startswith("Strikes") else None)
    text = "FITini\r\n" + "\n".join(sel.values()).replace("\n", "\r\n")
    body = write_fit(m_blocks)[len("FITini\r\n\r\n"):-len("FITend\r\n")]
    return (text + "\r\n" + body + "FITend\r\n").encode("latin-1")


def _class(stand_ins: dict, p) -> int:
    return stand_ins.get("object_names", {}).get(str(p.mc1_id), [None, -1])[1]


def _clear_the_road(placements, foot, elv, dat, stand_ins, named, side, plan):
    """Move the buildings that stand on a road that runs on; returns (footprints, report, road tiles to drop, placements)."""
    pieces = footplace.road_pieces(elv, dat)
    road, stubs = footplace.line_cells(pieces), footplace.stub_tiles(pieces)

    def cells_of(p, cell):
        x, y = cell_center_world(*cell, side)
        return foot.cells(p.mc2_type, x, y, p.rotation, side)
    def dry(cell):   # a moved building never lands on void, water or the wet shore
        i = (cell[0] // 3) * side + cell[1] // 3
        return 0 <= i < side * side and dat.vertices[i].cls != 0 and not plan.body[i] and not plan.painted[i]
    taken = set()
    for p in placements:
        if _class(stand_ins, p) in (1, 18, 21):
            taken |= cells_of(p, p.cell)
    moved, report = footplace.off_the_road(placements, cells_of, road, stubs, named, taken, stand_ins.get("object_kinds", {}), side,
                                           lambda p: _class(stand_ins, p) in (1, 18, 21), dry)
    return {}, report, report.pop("dropped"), moved


_PRICES: dict = {}


def _part_prices(mc1_root: Path) -> dict[int, int]:
    """MC1's price of each component (MISC.FST compbas.csv), as between.py reads them."""
    if str(mc1_root) not in _PRICES:
        from .between import _mc1_part_prices
        _PRICES[str(mc1_root)] = _mc1_part_prices(Path(mc1_root))
    return _PRICES[str(mc1_root)]


def convert_mission(mc1_root: Path, scenario: str, template_root: Path, out_missions: Path,
                    stand_ins: dict | None = None, stem: str | None = None, install_root: Path | None = None,
                    terrain_look: str = "template", control_map: bool = False, stock_root: Path | None = None) -> dict:
    """Write mc1_<nnnn>.{fit,pak,abl}, mc1_*.abi and warriors/mc1_*.abl under out_missions.

    ``stem`` overrides the output stem (the Desperate Measures campaign uses mc1dm_<nn>).
    ``install_root``: the MC2 install the output is for; when given, every stand-in the mission names must
    exist there (content.gate) and its mc1_pool_map.json ids replace the pool ids. None skips the check.
    ``stock_root``: the stock install the target is deployed over (stock chassis files the gate falls back to).
    ``terrain_look``: "template" keeps the stock sample vertex type and no colormap; "tinted"/"plain" write the
    per-vertex type from the tile families plus data/textures/<stem>.tga (+ .burnin.tga) beside ``out_missions``."""
    stand_ins = stand_ins or load_stand_ins(mc1_root)
    mfst = Mc1Fst.open(mc1_root / "MISSION.FST")
    tfst = Mc1Fst.open(mc1_root / "TERRAIN.FST")
    stem = stem or naming.mission_stem(scenario)
    mission = read_mission(parse_fit(_read_text(mfst, f"data/missions/{scenario.lower()}.fit")))
    stand_ins = content.gate(mission, stand_ins, install_root, stock_root)
    overrides = deploy.load_overrides(scenario)
    mission = deploy.deploy_player(mission, overrides)
    terrain = mission.map_file.lower()
    dat = read_dat(tfst.read(f"data/terrain/{terrain}.dat"))
    elv = read_elv(tfst.read(f"data/terrain/{terrain}.elv"))
    records = read_obj(tfst.read(f"data/terrain/{terrain}.obj"))
    side = dat.width
    if dat.height != side:
        raise ConvertError("non-square MC1 map")

    # ABL: collect then rewrite (mission module, its includes, its brains)
    mission_src = _read_text(mfst, f"data/missions/{mission.script.lower()}.abl")
    inc: dict[str, str] = {}
    _collect_includes(mfst, mission_src, inc)
    refs = abl_rewrite.literal_anchor_refs(mission_src)
    for s in inc.values():
        refs |= abl_rewrite.literal_anchor_refs(s)
    brain_src = {b: _read_text(mfst, f"data/missions/warriors/{b}.abl")
                 for b in sorted({w.brain.lower() for w in mission.warriors}) if naming.brain_name(b) != b}
    for s in brain_src.values():
        refs |= abl_rewrite.literal_anchor_refs(s)

    plan = water.plan_water(dat)
    rank = {int(k): v for k, v in stand_ins["class_rank"].items()}
    placements, anchors, warnings = place(records, side, stand_ins, refs, rank)
    # MC1 draws forests, walls, roads and bridges as overlays of the ground tiles, not as objects
    art = tiles.OverlayArt(mc1_root, tiles.palette_from_tga(tfst.read("data/terrain/m0101.tga")))
    starts = [world_to_cell(p.x, p.y, side) for p in mission.parts]
    named = {anchors[k].cell for k in refs if k in anchors}
    taken = {p.cell for p in placements if p.mc2_type != TENT or p.cell in named}
    spans = bridges.find(dat)
    decks = bridges.place(spans, side, taken)
    if len(decks) < len(spans):
        warnings.append(f"{len(spans) - len(decks)} bridge tiles have another object on them and stay ordinary road")
    wall_pieces = walls(elv, dat, art, taken)
    placements = off_the_walls(placements, wall_pieces, taken, named, side)
    foot, footprints_of, road_report, dropped = None, {}, None, set()
    if install_root is not None or stock_root is not None:   # the models of the stand-ins: the target install, else the stock one
        from tools.mission_codec import Install
        foot = footprint.Footprints(Install(install_root or stock_root, fallback=Install(stock_root) if stock_root else None))
        footprints_of, road_report, dropped, placements = _clear_the_road(placements, foot, elv, dat, stand_ins, named, side, plan)
        print(f"road {stem}: " + json.dumps({k: v for k, v in road_report.items() if k != "left"}) + f" left={road_report['left']}", file=sys.stderr)
    built = [p.cell for p in placements if stand_ins.get("object_names", {}).get(str(p.mc1_id), [None, -1])[1] in ANCHOR_CLASSES]
    structures = set(built)
    built += [p.cell for p in wall_pieces]
    under = taken | {(r + dr, c + dc) for r, c in built for dr in range(-1, 2) for dc in range(-1, 2)}
    trees = forest(elv, dat, art, under, starts)
    placements = placements + wall_pieces + trees + list(decks.values())

    out_missions.mkdir(parents=True, exist_ok=True)
    (out_missions / "warriors").mkdir(exist_ok=True)
    report_abl = {"mission": None, "includes": {}, "brains": {}}
    id_plan = actor_ids.build_plan(mission, loose=actor_ids.names_loose_movers(mission_src, *inc.values()))
    srcs = [mission_src, *inc.values()]
    drive_t = drive.drive_targets(srcs, anchors, mission, side, id_plan)
    drive_t += drive.marker_fallback(srcs, {t["objective"] for t in drive_t})
    drive_t = drive.find_fallback(srcs, {t["objective"] for t in drive_t}, mission) + drive_t
    drive.write_drive(out_missions, stem, drive_t)
    print(f"drive {stem}: {drive.hint_source(drive_t)}", file=sys.stderr)
    capture_ids = abl_rewrite.capture_ids(srcs, id_plan)   # the vehicles the script makes capturable
    new_mission, rep = abl_rewrite.rewrite_mission(mission_src, anchors, {}, allied=any(p.commander_id == 2 for p in mission.parts), plan=id_plan, capture_ids=capture_ids, srcs=srcs, prices=_part_prices(mc1_root),
                                                   vehicle_body=vehicle_types.helper_body(mission, [mission_src, *inc.values()], mfst),
                                                   type_body=vehicle_types.type_body(mission, [mission_src, *inc.values()]))
    report_abl["mission"] = rep
    sal = rep.salvage
    print(f"salvage {stem}: {len(sal.rows)} objects, {sum(r[1] for r in sal.rows)} C-Bills" + "".join(f"; {w}" for w in sal.unpriced + sal.missing), file=sys.stderr)
    new_mission = objectives.mission_end(new_mission, len(mission.objectives))
    (out_missions / f"{stem}.abl").write_text(new_mission, encoding="latin-1", newline="\n")
    for low, src in inc.items():
        out, rep = abl_rewrite.rewrite_include(src, anchors, {}, id_plan)
        report_abl["includes"][low] = rep
        (out_missions / naming.include_name(low)).write_text(out, encoding="latin-1", newline="\n")
    pilots_of_spotters = {p.pilot for p in mission.parts if p.profile.upper() == abl_rewrite.SPOTTER}
    spotter_brains = {w.brain.lower() for w in mission.warriors if w.index in pilots_of_spotters}
    for b, src in brain_src.items():   # stock brains (pbrain) are not rewritten
        new = naming.brain_name(b)
        out, rep = abl_rewrite.rewrite_brain(src, {}, anchors, id_plan)
        report_abl["brains"][b] = rep
        if b in spotter_brains:
            out = abl_rewrite.spotter(out, ranges.sight_table(_read_text(mfst, ranges.NAME), None))
        (out_missions / "warriors" / f"{new}.abl").write_text(out, encoding="latin-1", newline="\n")

    # terrain, objects, movement
    hp = heights.solve(elv, plan)
    if hp.below_after:
        raise ConvertError(f"{stem}: {hp.below_after} dry vertices still under the water plane")
    vh, wblock = hp.heights, hp.wblock
    ground = list(vh)
    bridges.level(vh, side, spans, wblock and wblock["Elevation"])
    deck_z = {p.cell: bridges.deck_height(vh, side, s) for s, p in decks.items()}
    carved = bridges.carve(vh, ground, plan.body)   # where MC1 has water under a deck, the ground under it stays below the surface
    cell_w = 3 * side
    flags = np.asarray(move.cell_flags(dat, plan, move.load_table()), dtype="<u4").reshape(cell_w, cell_w)
    mc1_open = (flags & move.OPEN) != 0
    for s in spans:
        mc1_open[3 * s.row:3 * s.row + 3, 3 * s.col:3 * s.col + 3] = True      # a bridge carries units over the gorge
    road = footplace.line_cells(footplace.road_pieces(elv, dat))
    def checkpoint(p, cells):   # a gate, control post, bunker or turret on a road line: the road stays open through it
        return stand_ins.get("object_kinds", {}).get(str(p.mc1_id)) in footplace.GATE_KINDS and bool((cells | {p.cell}) & road)
    for p in placements:
        if stand_ins.get("object_names", {}).get(str(p.mc1_id), [None, -1])[1] in ANCHOR_CLASSES and not (foot is not None and checkpoint(p, foot.cells(p.mc2_type, p.x, p.y, p.rotation, side))):
            flags[p.cell] = 2
    points = [world_to_cell(x, y, side) for x, y in move.path_points([mission_src, *inc.values(), *brain_src.values()])]
    if foot is not None:
        closed = [(p, foot.cells(p.mc2_type, p.x, p.y, p.rotation, side)) for p in placements if _class(stand_ins, p) in (1, 18, 21) and not checkpoint(p, foot.cells(p.mc2_type, p.x, p.y, p.rotation, side))]
        kept = move.close_footprints(flags, closed, starts + points)
        if kept:
            warnings.append(f"{kept} building footprints stay partly open on a road: they would cut off a start or a path point")
    low = [p.cell for p in wall_pieces if p.mc1_id in tiles.LOW_WALL]
    if low and not move.block_walls(flags, low, starts + points):
        warnings.append("low walls stay open ground: they would cut off a start or a path point")
    # reach: every place the scripts name stays reachable the way MC1's own ground reaches it (reach.py)
    gate_kinds = {"gate_light", "gate_medium", "gate_heavy", "wall"}
    shut = np.zeros(flags.shape, bool)
    for p in placements:
        if stand_ins.get("object_kinds", {}).get(str(p.mc1_id)) in gate_kinds:
            shut[max(p.cell[0] - 1, 0):p.cell[0] + 2, max(p.cell[1] - 1, 0):p.cell[1] + 2] = True
    for p in wall_pieces:
        shut[p.cell] = True
    enemy_team = obj_teams.enemy_team(mission)
    gameplay = lambda a: stand_ins.get("object_kinds", {}).get(str(a.mc1_id), "") in reach.GAMEPLAY_KINDS
    names = [a.cell for a in anchors.values() if gameplay(a)] + [world_to_cell(t["x"], t["y"], side) for t in drive_t] \
        + [world_to_cell(p.x, p.y, side) for p in mission.parts if not p.player_part and p.team_id != enemy_team]
    names = sorted(set(c for c in names if 0 <= c[0] < cell_w and 0 <= c[1] < cell_w))
    mine = [world_to_cell(p.x, p.y, side) for p in mission.parts if p.player_part]
    reopened = reach.reopen(flags, mc1_open, shut, mine, names)
    ford_list, out_of_reach = reach.fords(flags, vh, side, wblock["Elevation"], mine, names, mc1_open, shut) if wblock else ([], [])
    from tools.mapgen.move_writer import build_move, validate_move
    movement = build_move(flags, bridges.special_areas(flags, decks))
    move_summary = validate_move(movement, cell_w)
    from tools.mission_codec import encode_objects, packet
    obj_records = []
    enemy = obj_teams.enemy_team(mission)
    for p in placements:
        z = deck_z[p.cell] if p.mc2_type == bridges.BRIDGE else vh[(p.cell[0] // 3) * side + p.cell[1] // 3]
        team = obj_teams.object_team(p.mc1_id, stand_ins, enemy, overrides)
        obj_records.append((stand_ins.get("strengths", {}).get(str(p.mc1_id), p.mc2_type), p.x, p.y, z, p.rotation, p.damage, team, -1, 0, 0))
    template_pak = (template_root / "missions" / "mc2_01.pak").read_bytes()
    look = None
    template_fit = (template_root / "missions" / "mc2_01.fit").read_bytes()
    if terrain_look != "template":
        fams = terrain_look_mod.vertex_families(elv, dat, plan.body)
        look = (fams, terrain_look_mod.vertex_types(fams))
    packets = [terrain_packet(side, vh, plan.body, _template_pak_vertex(template_pak), look and look[1],
                              terrain_look_mod.road_handles(elv, dat, plan.body, spans, dropped)),
               encode_objects(obj_records), struct.pack("<i", 0),
               tacmap_packet(side, plan.body, [p for p in placements if p.cell in structures], tacmap_cover(dat)), *movement]
    from tools.pak_append import PacketRecord, make_zlib_payload, write_pak
    write_pak([PacketRecord(i, 4, make_zlib_payload(p)) for i, p in enumerate(packets)],
              out_missions / f"{stem}.pak")
    raw = (out_missions / f"{stem}.pak").read_bytes()
    for i, p in enumerate(packets):
        if packet(raw, i) != p:
            raise ConvertError(f"pak roundtrip failed at packet {i}")

    # FIT
    obj_blocks = objectives.objective_blocks(mission.objectives,
                                             objectives.static_markers([mission_src, *inc.values()], anchors))
    obj_blocks = timers.add_objective_limits(obj_blocks, mission)
    template_pilot = (template_root / "missions" / "warriors" / f"{stand_ins['pilots']['*']}.fit")
    converted_pilots: dict[str, str] = {}
    for w in mission.warriors:
        key = f"data/missions/warriors/{w.profile.lower()}.fit"
        if w.profile.upper() not in converted_pilots and template_pilot.exists() and mfst.has(key):
            name = pilots.profile_name(w.profile)
            (out_missions / "warriors" / f"{name}.fit").write_bytes(pilots.convert(
                _read_text(mfst, key), template_pilot.read_text(encoding="latin-1"), w.profile).encode("latin-1"))
            converted_pilots[w.profile.upper()] = name
    look_report = None
    if look:
        look_report = terrain_look_mod.write_look(
            out_missions.parent, stem, side, look[0], plan.body, vh, terrain_look, terrain_look_mod.vertex_colours(elv, dat),
            terrain_look_mod.lighting_from_fit(template_fit.decode("latin-1")), control_map,
            paint=terrain_look_mod.overlay_paint(side, elv, dat, art))
    fit_blocks = (parts.warrior_part_blocks(mission, stand_ins, converted_pilots)
                  + [("Teams", [])] + parts.group_blocks(mission, id_plan)
                  + obj_blocks
                  + [(f"Team{t}Objectives", [("ul", "NumObjectives", 0)]) for t in range(1, 8)]
                  + [(f"Player{t}", [("l", "DefaultTeam", 1 if t == 1 else 0)]) for t in range(8)]
                  + [("TacMap", [("l", "Rotate45", 1)]),
                     ("Script", [("st", "ScenarioScript", stem)])]
                  + ([("ColorMap", [("st", "ColorMapName", stem)])] if look else []))
    brief_key = f"data/missions/{mission.briefing_file.lower()}"
    brief = mfst.read(brief_key) if mission.briefing_file and mfst.has(brief_key) else None
    player = next(p for p in mission.parts if p.player_part)
    fit = _mission_fit(template_fit, mission, fit_blocks,
                       side, wblock, stem, deploy.start_position(mission),
                       settings.settings_fields(mission, overrides, stem, brief) + timers.settings_fields(mission))
    (out_missions / f"{stem}.fit").write_bytes(fit)

    # static checks
    stock = {p.name.lower() for p in (template_root / "missions").iterdir()}
    stock |= {p.name.lower() for p in (template_root / "missions" / "warriors").iterdir()}
    written = [p.name for p in out_missions.iterdir() if p.is_file()] + \
              [p.name for p in (out_missions / "warriors").iterdir()]
    for n in written:
        naming.check_collision(n, stock)
    unresolved = [u for r in [report_abl["mission"], *report_abl["includes"].values(),
                              *report_abl["brains"].values()] for u in r.unresolved]
    if unresolved:
        raise ConvertError(f"unresolved ABL rewrites: {unresolved}")
    pilot = stand_ins["pilots"]["*"]
    if not (template_root / "missions" / "warriors" / f"{pilot}.fit").exists():
        raise ConvertError(f"template lacks pilot {pilot}")
    sx, sy = player.x, player.y
    pr, pc = world_to_cell(sx, sy, side)
    return {"stem": stem, "side": side, "objects": len(obj_records), "warnings": warnings,
            "anchors_rewritten": report_abl["mission"].anchors_rewritten
            + sum(r.anchors_rewritten for r in report_abl["includes"].values()),
            "move": move_summary, "water_body": sum(plan.body),
            "below_plane": hp.below_after, "below_plane_before": hp.below_before, "bridge_water_carved": carved,
            "max_lift_wu": hp.max_lift_wu, "plane_drop_wu": hp.plane_drop_wu, "flood_mode": hp.mode, "player_cell": [pr, pc],
            "walls": len(wall_pieces), "trees": len(trees),
            "player_flags": int(flags[pr, pc]), "reopened": reopened, "fords": ford_list, "named_out_of_reach": len(out_of_reach), "files": sorted(written), "terrain_look": look_report}

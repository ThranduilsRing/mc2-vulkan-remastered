"""Terrain look for a converted MC1 mission (lane 342): per-vertex MC2 terrain type, a Poly Haven colormap
and the optional control map, all from the MC1 tile families (tile_families.json, lane 340).

The engine reads the pak vertex ``type`` (mclib/terrain_material.h terrainTypeToMaterial), the FIT
``[ColorMap]`` files data/textures/<stem>.tga + .burnin.tga, and, behind MC2_TERRAIN_CONTROLMAP (default
OFF, A/B only), data/missions/<stem>.beauty/control_map.png (RGBA = rock/grass/dirt/concrete, one texel per
vertex, row 0 = vertex row 0).  Vertex (row, col) maps to colormap texel (row, col) scaled, no flip, as in
tools/mapgen/suburban_forest.py cook_colormap.
"""

from __future__ import annotations

import json
import re
from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image

from . import polyhaven_fetch, tiles
from .errors import ConvertError

LOOKS = ("template", "tinted", "plain")
FAMILIES_PATH = Path(__file__).with_name("tile_families.json")
CELL_WU = 128.0                 # world units per vertex
WU_PER_M = 5.01
TILE_M = 192.0                  # Poly Haven repeat in world metres (about 128 px at the colormap's 1.5 m texel)
TINT_STRENGTH = 0.8             # exponent of the (MC1 area colour / albedo mean) multiplier
# stock terrain type ids (mclib/dmapdata.h): 2 mud, 4 dirt, 5 ash, 6 mountain, 7 tundra, 8 forest, 9 grass, 10 concrete, 13 road
TYPE_OF_FAMILY = {"grass": 9, "forest": 8, "dirt": 4, "mud": 2, "rock": 6, "sand": 4, "concrete": 10,
                  "road": 13, "snow": 7, "ash": 5, "water": 4, "void": 4}
MATERIAL_OF_TYPE = {3: 1, 8: 1, 9: 1, 12: 1, 2: 2, 4: 2, 10: 3, **{t: 3 for t in range(13, 21)}}  # else rock 0


def type_material(t: int) -> int:
    """terrainTypeToMaterial: 0 rock, 1 grass, 2 dirt, 3 concrete."""
    return MATERIAL_OF_TYPE.get(t, 0)


@lru_cache(maxsize=1)
def _families_doc() -> dict:
    return json.loads(FAMILIES_PATH.read_text(encoding="utf-8"))


PAVING_CLASS = 58
PAVED = ("concrete",)


def vertex_families(elv, dat, body, doc: dict | None = None) -> list[str]:
    """Family per vertex: void where .dat class 0; the tile's own family; the class default for a tile the
    classification lacks. Vertices of the dominant water body are the sand/water-bed family."""
    doc = doc or _families_doc()
    tiles_doc, classes = doc["tiles"], doc["classes"]
    out = []
    for i, (v, dv) in enumerate(zip(elv.vertices, dat.vertices)):
        if body[i]:
            fam = "sand"
        elif dv.cls == 0:
            fam = "void"
        else:
            t = tiles_doc.get(str(v.tile))
            fam = t["family"] if t else classes.get(str(dv.cls), {}).get("family", "dirt")
            if fam in PAVED and dv.cls != PAVING_CLASS:
                # a tile averaging grey is not paving: MC1's own ground class says 58 is paving (235)
                fam = classes.get(str(dv.cls), {}).get("family", "dirt")
                if fam in PAVED:
                    fam = "dirt"
        out.append("sand" if fam == "water" else fam)    # a shallow tile outside the body is bed, not plane
    return out


def vertex_colours(elv, dat, doc: dict | None = None) -> np.ndarray:
    """(n, 3) float MC1 tile mean colour per vertex (the colour MC1 shows there), class mean where a tile is unknown."""
    doc = doc or _families_doc()
    out = np.empty((len(elv.vertices), 3), np.float32)
    for i, (v, dv) in enumerate(zip(elv.vertices, dat.vertices)):
        t = doc["tiles"].get(str(v.tile))
        out[i] = t["rgb"] if t else (doc["classes"].get(str(dv.cls), {}).get("tile_mean_rgb") or (80, 70, 40))
    return out


def vertex_types(families: list[str]) -> np.ndarray:
    return np.array([TYPE_OF_FAMILY[f] for f in families], dtype="<u4")


def control_map(families: list[str], side: int) -> np.ndarray:
    """(side, side, 4) uint8 RGBA one-hot of the engine's material bucket per vertex."""
    types = vertex_types(families).reshape(side, side)
    out = np.zeros((side, side, 4), np.uint8)
    mat = np.vectorize(type_material)(types)
    for ch, m in enumerate((0, 1, 2, 3)):
        out[..., ch] = np.where(mat == m, 255, 0)
    return out


def lighting_from_fit(text: str) -> dict:
    def num(name: str) -> float:
        m = re.search(rf"(?im)^\w+(?:\[\d+\])?\s+{name}\s*=\s*([-\d.]+)", text)
        if not m:
            raise ConvertError(f"template FIT lacks {name}")
        return float(m[1])
    out = {"pitch": num("LightDirPitch"), "yaw": num("LightDirYaw")}
    for k in ("Red", "Green", "Blue"):
        out["light" + k.lower()] = num("Light" + k)
        out["ambient" + k.lower()] = num("Ambient" + k)
    return out


def _axis(n: int, side: int):
    u = np.clip((np.arange(n) + 0.5) * side / n - 0.5, 0, side - 1)
    i0 = np.floor(u).astype(int)
    return i0, np.minimum(i0 + 1, side - 1), (u - i0).astype(np.float32)


def _up(a: np.ndarray, n: int) -> np.ndarray:
    """Bilinear upsample of a (side, side) vertex grid to (n, n) texels (vertex (r, c) -> texel row r)."""
    r0, r1, fr = _axis(n, a.shape[0])
    a = a.astype(np.float32)
    rows = a[r0] * (1 - fr)[:, None] + a[r1] * fr[:, None]
    return rows[:, r0] * (1 - fr)[None, :] + rows[:, r1] * fr[None, :]


def texture_side(side: int) -> int:
    return min(4096, 2 ** int(np.ceil(np.log2(side * 16))))


@lru_cache(maxsize=64)
def _albedo(cache: str, family: str, n: int) -> np.ndarray:
    entry = polyhaven_fetch.load_sets()["families"][family]
    entry = polyhaven_fetch.load_sets()["families"][entry.get("alias_of", family)]
    rec = next(r for r in entry["files"] if r["slug"] == entry["primary"] and r["map"] == "Diffuse")
    img = Image.open(Path(cache) / rec["file"]).convert("RGB").resize((n, n), Image.Resampling.BOX)
    return np.asarray(img, np.float32)


def overlay_paint(side: int, elv, dat, art) -> tuple[np.ndarray, np.ndarray]:
    """(rgb, alpha) on the colormap's texels: MC1's roads, rails, bridge decks, runways and stones, tile by tile."""
    n = texture_side(side)
    at = (np.arange(n) + 0.5) * side / n
    tile, k = at.astype(int), int(np.ceil(n / side))
    frac = ((at - tile) * k).astype(int)
    rgb, alpha = np.zeros((n, n, 3), np.float32), np.zeros((n, n), np.float32)
    span = [np.flatnonzero(tile == t) for t in range(side)]
    done: dict[int, tuple] = {}
    for i, (v, dv) in enumerate(zip(elv.vertices, dat.vertices)):
        o = v.overlay
        if dv.cls == 0 or not any(o in p for p in tiles.PAINTED):
            continue
        if o not in done:
            c, a = art.ground(o, k)
            # MC1 draws asphalt almost black; the game lights this texture again
            done[o] = (np.clip(c * 0.85 + 38, 0, 255), a * (0.6 if o in tiles.STONES else 1.0))
        c, a = done[o]
        rr, cc = span[i // side], span[i % side]
        at_t = np.ix_(rr, cc)
        fr = np.ix_(frac[rr], frac[cc])
        rgb[at_t], alpha[at_t] = c[fr], a[fr]
    return rgb, alpha


# MC2 has the same 15 road pieces as MC1, in the order below (north = towards row 0); textures.fit gives each set its first handle
_PIECE = {a: i for i, a in enumerate("NS EW NW SW ES NE NESW NEW NSW ESW NES S E N W".split())}
_SHAPES = "NS EW NW SW ES NE NESW NEW NSW ESW NES S W N E".split()      # MC1's order, overlay types 1-15 and 16-30
_DIRT, _PAVED, _TWO_TRACKS, _RUNWAY = 255, 270, 299, 329
_ROADS = {**{1 + i: (_DIRT, a) for i, a in enumerate(_SHAPES)}, **{16 + i: (_PAVED, a) for i, a in enumerate(_SHAPES)},
          **{31 + i: (_PAVED, a) for i, a in enumerate(("NES", "ESW", "NSW", "NEW"))}, 37: (_PAVED, "NS"), 39: (_PAVED, "EW"),
          **{41 + i: (_TWO_TRACKS, a) for i, a in enumerate(_SHAPES[:6] + ["NESW"] * 4 + ["NS", "EW"])},
          55: (_TWO_TRACKS, "NS"), 57: (_TWO_TRACKS, "EW"), 70: (_PAVED, "NS")}


def road_handles(elv, dat, body: list[bool], spans=(), drop=frozenset()) -> np.ndarray:
    """MC2 overlay handle of each vertex's tile, 0xFFFF for none: MC1's roads, rails, runways and its bridges (``spans``)."""
    out = np.full(len(dat.vertices), 0xFFFF, np.uint32)
    for i, (v, d) in enumerate(zip(elv.vertices, dat.vertices)):
        t = d.overlay_type & 0x3FFF
        road = _ROADS.get(t) or ((_RUNWAY, "EW" if v.overlay < 3452 else "NS") if t == 66 else None)
        if road and d.cls and not body[i] and (i // dat.width, i % dat.width) not in drop:
            out[i] = road[0] + _PIECE[road[1]]
    for s in spans:
        out[s.row * dat.width + s.col] = s.handle
    return out


def cook_colormap(side, families, body, vheights, look, colours, lighting, cache=None, paint=None):
    """(colormap, burnin) as (n, n, 3) uint8. ``look`` is "tinted" or "plain"."""
    cache = cache or polyhaven_fetch.DEFAULT_CACHE
    sets = polyhaven_fetch.load_sets()
    used = sorted(set(families))
    polyhaven_fetch.require_cached(sets, cache, {sets["families"][f].get("alias_of", f) for f in used})
    n = texture_side(side)
    texel_m = side * CELL_WU / WU_PER_M / n
    period = int(np.clip(round(TILE_M / texel_m), 64, 1024))
    fam = np.array(families).reshape(side, side)
    wet = np.asarray(body, bool).reshape(side, side)
    dry = (~wet).astype(np.float32)
    dry_up, wet_up = _up(dry, n), _up(wet.astype(np.float32), n)
    in_water = wet_up >= 0.5
    # land weights come only from land vertices and water-bed weights only from bed vertices: no blur across the shore
    pool = np.where(in_water, np.maximum(wet_up, 1e-4), np.maximum(dry_up, 1e-4))
    yy, xx = np.mgrid[0:n, 0:n]
    target = None
    if look == "tinted":
        # MC1 tile colour of dry vertices, bilinear, normalised by dry coverage so water never tints land
        c = np.asarray(colours, np.float32).reshape(side, side, 3)
        target = np.dstack([_up(c[..., k] * dry, n) for k in range(3)]) / np.maximum(dry_up, 1e-3)[..., None]
    out = np.zeros((n, n, 3), np.float32)
    for k, f in enumerate(used):
        onehot = (fam == f)
        w = np.where(in_water, _up(onehot & wet, n), _up(onehot & ~wet, n)) / pool
        if not w.any():
            continue
        tile = _albedo(str(cache), f, period)
        col = tile[(yy + 37 * k) % period, (xx + 61 * k) % period]
        if target is not None:
            mult = np.clip((target / np.maximum(tile.mean(axis=(0, 1)), 1.0)) ** TINT_STRENGTH, 0.5, 2.0)
            col = col * np.where(in_water[..., None], 1.0, mult)
        out += col * w[..., None]
    if paint is not None:
        a = np.where(in_water, 0, paint[1])[..., None]
        out = out * (1 - a) + paint[0] * a
    rgb = np.clip(out, 0, 255).astype(np.uint8)
    return rgb, _burnin(rgb, vheights, side, n, lighting)


def _burnin(rgb: np.ndarray, vheights, side: int, n: int, lt: dict) -> np.ndarray:
    pitch, yaw = np.radians([lt["pitch"], lt["yaw"] + 45])
    sun = np.array([np.cos(pitch) * np.cos(yaw), np.cos(pitch) * np.sin(yaw), np.sin(pitch)], np.float32)
    dr, dc = np.gradient(np.asarray(vheights, np.float32).reshape(side, side), CELL_WU)
    nrm = np.stack((-dc, dr, np.ones_like(dr)), axis=-1)
    nrm /= np.linalg.norm(nrm, axis=-1, keepdims=True)
    inten = _up(np.maximum(nrm @ sun, 0), n)
    direct = np.array([lt["light" + c] for c in ("red", "green", "blue")], np.float32)
    ambient = np.array([lt["ambient" + c] for c in ("red", "green", "blue")], np.float32)
    lit = np.clip(ambient + inten[..., None] * direct, 0, 255) / 255
    return (rgb * lit).astype(np.uint8)


def write_look(out_root: Path, stem: str, side, families, body, vheights, look, colours, lighting, with_control_map=False,
               cache=None, paint=None) -> dict:
    """Write data/textures/<stem>.tga + .burnin.tga (and the control map) under ``out_root`` (the install data root)."""
    rgb, burnin = cook_colormap(side, families, body, vheights, look, colours, lighting, cache, paint)
    tex = out_root / "textures"
    tex.mkdir(parents=True, exist_ok=True)
    Image.fromarray(rgb).save(tex / f"{stem}.tga", format="TGA", compression=None)
    Image.fromarray(burnin).save(tex / f"{stem}.burnin.tga", format="TGA", compression=None)
    report = {"look": look, "colormap_side": int(rgb.shape[0]),
              "families": {f: families.count(f) for f in sorted(set(families))}}
    if with_control_map:
        cm = out_root / "missions" / f"{stem}.beauty"
        cm.mkdir(parents=True, exist_ok=True)
        Image.fromarray(control_map(families, side), "RGBA").save(cm / "control_map.png")
        report["control_map"] = True
    return report

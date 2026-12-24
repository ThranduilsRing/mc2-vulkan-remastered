"""MC1's sizes for the 'Mechs and vehicles: each stand-in's model files, larger or smaller by one factor.

The factor is MC1's picture (SHAPES.PAK, LEGS90/TORSOS90/RARMS90/LARMS90.PAK, standing, front and side) against the stand-in's model seen
from the same 30 degrees. MC1 draws 224 pixels for a tile's diagonal (128 units a side), so 1.24 pixels a unit; the tent camp of mission
0104 in an original screen picture fits the same number. A stand-in for several MC1 vehicles gets their mean, by how often they appear.

Shape, node, shadow and damage files scale together, and the hit and selection boxes come from the shape. The speed stays MC1's: with
longer legs a step covers more ground, so the moving clips play slower by the same factor and the feet do not slide.
"""

from __future__ import annotations

import re
import struct
from pathlib import Path

from .errors import ConvertError

MECHS = {"commando": 1.11, "firestarter": 1.20, "raven": 1.46, "hollander": 1.15, "hunchback": 1.05, "centurion": 1.06,
         "catapult": 1.13, "jaegermech": 1.24, "atlas": 0.91, "assassin": 1.12, "bushwacker": 1.35, "uller": 1.50, "cougar": 1.51,
         "hunchbackiic": 1.09, "vulture": 1.37, "loki": 1.18, "thor": 1.23, "madcat": 1.11, "warhawk": 1.16, "shadowcat": 1.35,
         "novacat": 1.29, "turkina": 1.08}   # awesome and mauler are within 5%
VEHICLES = {"bulldog": 1.14, "lrmc": 1.86, "harasser": 1.79, "striker": 1.73, "condor": 0.88, "vonluckner": 0.88, "saracen": 1.20,
            "fueltruck": 1.21, "monsoon": 1.25, "partisan": 1.36, "aerospotter": 1.51, "minelayer": 1.90, "ordnancetruck": 1.32,
            "apc": 1.77, "mobilehq": 1.82, "repairtruck": 1.64, "hunter": 1.49}
# MC1's small trees: a smaller copy of a stock tree. The names are free in stock, and data/tree_maker/mapping.json lists them, so the
# copies get the remastered trees too (scaled to our file's height). name -> (stock tree, factor, MC1 object ids)
TREES = {"oakclump": ("oak1", 0.42, (224, 225, 227, 228, 232, 235, 236)), "birchclump1": ("oak2", 0.42, (216,)), "maple": ("maple3", 0.49, (220, 223))}
STUMP = ("stumproots", "mc1stump", 0.42)
PARTS = re.compile(r"(|x|l\d|dam|prop(|x|l\d|dam)|(left|right)arm|fall(back|for)ward(dam)?|getup(back|front)|hit(back|front|left|right)|idle|jump|"
                   r"limp(left|right)|parktostand|standtopark|walk|run|sttowk|wktost|wktorn|rntowk|_deploy)$")
MOVING = re.compile(r"(walk|run|sttowk|wktost|wktorn|rntowk|limpleft|limpright)$")
SHAPE, ANIMATION = 0xBAFDECAF, 0xBADDECAF


def scale_shape(raw: bytes, factor: float) -> bytes:
    """A compiled shape (.tgl) with every vertex and node centre times `factor`."""
    out = bytearray(raw)
    magic, nodes, textures = struct.unpack_from("<III", raw)
    pos = 12 + textures * 268

    def times(at: int, count: int) -> None:
        struct.pack_into(f"<{count}f", out, at, *(v * factor for v in struct.unpack_from(f"<{count}f", raw, at)))

    for _ in range(nodes):
        kind, pos = struct.unpack_from("<I", raw, pos)[0], pos + 4
        if kind == 1:
            for size in (28, 56, 12):   # vertices, triangles, textures
                count, pos = struct.unpack_from("<I", raw, pos)[0], pos + 4
                for i in range(count if size == 28 else 0):
                    times(pos + i * 28, 3)
                pos += count * size
        times(pos, 6)
        pos += 24 + 50
    if magic != SHAPE or pos != len(raw):
        raise ConvertError("not a compiled shape")
    return bytes(out)


def scale_animation(raw: bytes, factor: float, moving: bool) -> bytes:
    """A compiled animation (.agl) with every position times `factor`; a moving clip also plays slower by it."""
    out, pos = bytearray(raw), 8
    for _ in range(struct.unpack_from("<I", raw, 4)[0]):
        rate, _ticks, rotations, places = struct.unpack_from("<ffII", raw, pos + 33)
        if moving:
            struct.pack_into("<f", out, pos + 33, rate / factor)
        pos += 49 + rotations
        n = places // 4
        struct.pack_into(f"<{n}f", out, pos, *(v * factor for v in struct.unpack_from(f"<{n}f", raw, pos)))
        pos += places
    if struct.unpack_from("<I", raw)[0] != ANIMATION or pos != len(raw):
        raise ConvertError("not a compiled animation")
    return bytes(out)


def model_files(folder: Path, stock_root: Path, models: list[Path]) -> dict:
    """name -> where it is: this mod's own file, then the game's model packs (compat-core has its own Raven, Thor ...), then stock."""
    from tools.mc2x_import.fst import fst_entries

    packed = Path(stock_root) / "tgl.fst"   # a release install has none: its files are given as plain ones
    files = {n.lower().replace("\\", "/").removeprefix("data/tgl/"): (o, c, r, z, d)
             for o, c, r, n, z, d in (fst_entries(packed) if packed.is_file() else ())}
    for place in [Path(stock_root) / "data/tgl", *(Path(m) / "data/tgl" for m in reversed(models)), folder]:
        files |= {p.name.lower(): p for p in place.glob("*") if p.is_file()}
    return files


def read(source) -> bytes:
    from tools.mc2x_import.fst import decompress_entry

    return source.read_bytes() if isinstance(source, Path) else decompress_entry(*source)


def write_trees(folder: Path, files: dict) -> None:
    old, new, factor = STUMP
    for name, source, f in [(new, old, factor)] + [(n, s, f) for n, (s, f, _ids) in TREES.items()]:
        for part in ("", "l1", "x"):
            if f"{source}{part}.tgl" in files:
                (folder / f"{name}{part}.tgl").write_bytes(scale_shape(read(files[f"{source}{part}.tgl"]), f))
        if name != new:
            text = read(files[f"{source}.ini"]).decode("latin-1")
            text = re.sub(rf'(?i)"{source}(|l1|x)"', lambda m, n=name: f'"{n}{m[1]}"', text)
            text = re.sub(rf'(?i)"{old}(|x)"', lambda m: f'"{new}{m[1]}"', text)
            text = re.sub(r"(?m)^(l (?:UpperLeft|LowerRight)[XY]=)(-?\d+)", lambda m, k=f: f"{m[1]}{round(int(m[2]) * k)}", text)
            (folder / f"{name}.ini").write_bytes(text.encode("latin-1"))


def write(data: Path, stock_root: Path, models: list[Path]) -> None:
    folder = Path(data) / "tgl"
    sizes = MECHS | VEHICLES
    files = model_files(folder, stock_root, models)
    write_trees(folder, files)
    for name, source in files.items():
        stem, _, kind = name.rpartition(".")
        owner = max((s for s in sizes if stem.startswith(s) and PARTS.match(stem[len(s):])), key=len, default=None)
        mine = source if isinstance(source, Path) and source.parent == folder else folder / name
        if stem in VEHICLES and kind == "ini" and mine != source:   # our own ini: a graphics pack's model would keep its size
            mine.write_bytes(read(source))
        if owner is None or kind not in ("tgl", "agl") or "/" in name:
            continue
        raw = read(source)
        if len(raw) <= 12:   # an empty file: the packs' "commando.agl"
            continue
        new = scale_shape(raw, sizes[owner]) if kind == "tgl" else scale_animation(raw, sizes[owner], bool(MOVING.search(stem)))
        mine.write_bytes(new)

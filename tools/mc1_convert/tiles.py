"""MC1 tile art: decode TILES90.PAK ground tiles and classify them into families.

Packet layout (verified by rendering, lane 340): a TILES90.PAK packet is
``u32 size`` + an LZW stream (the FST LZW, ``lzw_decomp``).  A ground tile
inflates to ``u16 rows? u16 flags``, a table of ``rows + 1`` u32 row offsets,
then the rows: raw 8-bit palette indices, one run per row, centred on the
tile's vertical axis (a 2:1 iso diamond, widest row about 225 px, 130 rows).
Overlay sprites (packets 3330 and up) use a different "HAND" container that is
NOT decoded here; ``decode_tile`` returns None for them.

The game palette is the colour map of a terrain overview TGA (m0101.tga).
"""

from __future__ import annotations

import struct
import zlib
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path

from tools.mc2x_import.fst import lzw_decomp

from .errors import ConvertError
from .pak import read_packets

__all__ = [
    "FAMILIES",
    "Tile",
    "classify_rgb",
    "OverlayArt",
    "decode_overlay",
    "decode_tile",
    "load_tile_packets",
    "palette_from_tga",
    "render_atlas",
    "write_png",
]

FAMILIES = (
    "grass", "forest", "dirt", "mud", "rock", "sand",
    "concrete", "road", "snow", "ash", "water", "void",
)

_HAND = b"DNAH"  # bytes of the u32 'HAND' magic in a little-endian file
_ROW_TABLE_AT = 4


@dataclass(frozen=True)
class Tile:
    rows: tuple[bytes, ...]

    @property
    def width(self) -> int:
        return max(len(r) for r in self.rows)

    @property
    def height(self) -> int:
        return len(self.rows)


def load_tile_packets(pak_path: Path):
    return read_packets(Path(pak_path).read_bytes())


def decode_tile(packet_data: bytes) -> Tile | None:
    """Decode one ground-tile packet; None for an empty or non-ground packet."""
    if len(packet_data) < 8:
        return None
    (size,) = struct.unpack_from("<I", packet_data, 0)
    inflated = lzw_decomp(packet_data[4:], size + 8)
    if len(inflated) != size or len(inflated) < 12 or inflated[:4] == _HAND:
        return None
    (first,) = struct.unpack_from("<I", inflated, _ROW_TABLE_AT)
    row_count = (first - _ROW_TABLE_AT) // 4 - 1
    if row_count <= 0 or first > len(inflated):
        raise ConvertError(f"tile row table out of range: first offset {first}")
    offs = struct.unpack_from(f"<{row_count + 1}I", inflated, _ROW_TABLE_AT)
    if offs[-1] > len(inflated) or any(b < a for a, b in zip(offs, offs[1:])):
        raise ConvertError("tile row offsets are not monotonic / run past the packet")
    return Tile(tuple(bytes(inflated[offs[i]:offs[i + 1]]) for i in range(row_count)))


def decode_overlay(packet_data: bytes):
    """(x, y, pixels) of one overlay sprite, None for any other packet. (x, -y) is the pixel of the tile diamond's top corner.

    Two nested HAND blocks; the inner one holds i16 x, y, rows, width, then u16 row offsets, then the rows as runs:
    a count below 128 repeats the next byte, 128 + n copies n bytes. Index 255 is transparent."""
    import numpy as np

    if not packet_data or len(packet_data) < 8:
        return None
    (size,) = struct.unpack_from("<I", packet_data, 0)
    b = lzw_decomp(packet_data[4:], size + 8)[:size]
    if b[:4] != _HAND:
        return None
    b = b[16:]
    x, y, rows, width = struct.unpack_from("<4h", b, 4)
    offs = struct.unpack_from(f"<{rows + 1}H", b, 12)
    out = np.full((rows, width), 255, np.uint8)
    for r in range(rows):
        s, k, at = b[offs[r]:offs[r + 1]], 0, 0
        while k < len(s):
            c, k = s[k], k + 1
            run, k = (s[k:k + c - 128], k + c - 128) if c >= 128 else (s[k:k + 1] * c, k + 1)
            run = run[:width - at]
            out[r, at:at + len(run)] = np.frombuffer(run, np.uint8)
            at += len(run)
    return x, y, out


# sprites drawn for sloped ground -> the flat sprite of the same piece; a bridge deck -> its road or rail
FLAT = {3535: 3534, 3536: 3534, 3538: 3537, 3539: 3537, 3554: 3553, 3555: 3553, 3557: 3556, 3558: 3556,
        **{i: 3553 for i in range(3576, 3591)}, **{i: 3556 for i in range(3606, 3621)},
        **{i: 3636 for i in range(3650, 3668)}, **{i: 3637 for i in range(3680, 3698)}}
STONES = range(3330, 3338)
FOREST = frozenset((*range(3338, 3342), *range(3430, 3438)))
BURNT = frozenset((*range(3342, 3346), *range(3438, 3446)))
LOW_WALL, TALL_WALL, FENCE = range(3390, 3409), range(3496, 3515), range(3458, 3477)
PAINTED = (range(3330, 3338), range(3446, 3458), range(3534, 3591), range(3606, 3621), range(3636, 3648),
           range(3650, 3668), range(3680, 3698), range(3356, 3358), range(3710, 3714))


class OverlayArt:
    """MC1's overlay sprites seen from above (elv.overlay -> pixels on the tile's square)."""

    def __init__(self, mc1_root: Path, palette):
        import numpy as np
        self._packets = load_tile_packets(Path(mc1_root) / "DATA" / "TILES" / "TILES90.PAK")
        self._palette = np.array(palette, np.float32)
        self._sprites: dict[int, tuple] = {}

    def _sample(self, i: int, u, v):
        """Palette index at tile fractions (u along the columns, v along the rows); 255 outside the sprite."""
        import numpy as np
        if i not in self._sprites:
            self._sprites[i] = decode_overlay(self._packets[i].data) if 0 <= i < len(self._packets) else None
        s = self._sprites[i]
        if s is None:
            return np.full(np.shape(u), 255, np.uint8)
        x, y, px = s
        col, row = np.floor((u - v) * 112.5 + x).astype(int), np.floor((u + v) * 65.0 + y).astype(int)
        ok = (row >= 0) & (row < px.shape[0]) & (col >= 0) & (col < px.shape[1])
        return np.where(ok, px[np.clip(row, 0, px.shape[0] - 1), np.clip(col, 0, px.shape[1] - 1)], 255)

    def ground(self, i: int, n: int):
        """(rgb, alpha) of a flat sprite on n x n texels of its tile, row = v, column = u."""
        import numpy as np
        m = 4 * n
        v, u = (np.mgrid[0:m, 0:m] + 0.5) / m
        p = self._sample(FLAT.get(i, i), u, v)
        a = (p != 255).astype(np.float32)
        c = self._palette[p] * a[..., None]
        box = lambda q: q.reshape(n, 4, n, 4, -1).sum(axis=(1, 3))
        sa = box(a)
        return box(c) / np.maximum(sa, 1), sa[..., 0] / 16

    def arms(self, i: int) -> dict[tuple[int, int], bool]:
        """Which tile edges a wall or fence sprite reaches, by (row step, column step). The three sets have the same
        order; the low walls hide the least, so they answer for all."""
        import numpy as np
        i -= next((s.start - LOW_WALL.start for s in (TALL_WALL, FENCE) if i in s), 0)
        out = {}
        for d in ((0, 1), (1, 0), (0, -1), (-1, 0)):
            f = np.linspace(0.3, 0.42, 5)
            out[d] = bool((self._sample(i, 0.5 + d[1] * f, 0.5 + d[0] * f) != 255).mean() >= 0.5)
        return out

    def canopy(self, i: int) -> list[bool]:
        """The nine cells of the tile (3 x 3, row-major) a forest sprite stands on. The leaves are about 24 px above the ground."""
        import numpy as np
        lift = 24 / 130
        g = (np.arange(6) + 0.5) / 18
        return [bool((self._sample(i, c / 3 + g[None, :] - lift, r / 3 + g[:, None] - lift) != 255).mean() >= 0.45)
                for r in range(3) for c in range(3)]


def palette_from_tga(tga: bytes) -> list[tuple[int, int, int]]:
    """RGB palette of a colour-mapped (type 1) TGA with a 24-bit colour map."""
    id_len, cmap_type, img_type = tga[0], tga[1], tga[2]
    first, length, bits = struct.unpack_from("<HHB", tga, 3)
    if cmap_type != 1 or img_type != 1 or bits != 24:
        raise ConvertError("TGA has no 24-bit colour map")
    base = 18 + id_len
    pal = [(0, 0, 0)] * 256
    for i in range(length):
        b, g, r = tga[base + i * 3:base + i * 3 + 3]
        pal[first + i] = (r, g, b)
    return pal


def tile_stats(tile: Tile, palette) -> tuple[tuple[float, float, float], float, int]:
    """(mean RGB of non-water pixels, water pixel fraction, pixel count)."""
    land = [0, 0, 0]
    land_n = water_n = 0
    for row in tile.rows:
        for p in row:
            r, g, b = palette[p]
            if b > r + 12 and b >= g - 2:
                water_n += 1
            else:
                land[0] += r
                land[1] += g
                land[2] += b
                land_n += 1
    total = land_n + water_n
    if land_n == 0:
        return (0.0, 0.0, 0.0), 1.0, total
    return (land[0] / land_n, land[1] / land_n, land[2] / land_n), water_n / total, total


def classify_rgb(mean: tuple[float, float, float], water_frac: float) -> str:
    """Family of one tile from its land mean RGB and water pixel fraction."""
    r, g, b = mean
    if water_frac >= 0.6:
        return "water"
    if min(r, g, b) >= 150:
        return "snow"
    spread = max(r, g, b) - min(r, g, b)
    if spread <= 24 and max(r, g, b) <= 70:
        return "ash"
    if r >= 95 and g / r >= 0.83:
        return "sand"
    if spread <= 24 and r >= 60:
        return "concrete"
    if r >= 75 and b / r >= 0.58:
        return "rock"
    if r - g >= 12:
        return "mud" if r <= 62 else "dirt"
    return "forest" if r <= 57 else "grass"


def write_png(path: Path, width: int, height: int, rgb: bytes) -> None:
    """Minimal RGB PNG writer (no Pillow dependency in the converter)."""
    raw = b"".join(b"\x00" + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))

    def chunk(tag: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))

    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_bytes(png)


def render_atlas(path: Path, tiles: list[Tile | None], palette, columns: int = 8,
                 cell: tuple[int, int] = (232, 132)) -> int:
    """Write an atlas PNG of *tiles* on a magenta ground; returns tiles drawn."""
    cw, ch = cell
    rows_n = (len(tiles) + columns - 1) // columns
    W, H = cw * columns, ch * rows_n
    buf = bytearray(b"\xff\x00\xff" * (W * H))
    drawn = 0
    for k, tile in enumerate(tiles):
        if tile is None:
            continue
        drawn += 1
        ox, oy = (k % columns) * cw, (k // columns) * ch
        for y, row in enumerate(tile.rows):
            x0 = ox + (cw - len(row)) // 2
            for x, p in enumerate(row):
                i = ((oy + y) * W + x0 + x) * 3
                buf[i:i + 3] = bytes(palette[p])
    write_png(path, W, H, bytes(buf))
    return drawn


def _family_default(counter: Counter) -> str:
    return counter.most_common(1)[0][0]


# overlay type -> (label, confidence, why).  The overlay SPRITES are not decoded
# (HAND container), so these come from class, passability sub-cells and id spread.
OVERLAY_LABELS = {
    62: ("forest_canopy", "ESTIMATE", "73855 vertices on 43 maps, 57% on class 2 (dark ground), every sub-cell blocked (sub 0); 12 variant sprites 3338-3437"),
    59: ("rough_ground_decal", "ESTIMATE", "15525 vertices, open (sub 3 89%), mostly on class 1 (dirt); 12 variant sprites 3330-3713: crater/scorch/boulder-field candidate"),
    16: ("road", "ESTIMATE", "6750 open vertices, 28% on class 58 (concrete), 3 sprites 3553-3555"),
    17: ("road", "ESTIMATE", "6195 open vertices, 34% on class 58, 3 sprites 3556-3558"),
    60: ("wall_or_structure", "ESTIMATE", "4821 vertices, 69% on class 58, 62% of sub-cells blocked: wall / building footprint"),
    64: ("road_junction", "ESTIMATE", "1719 open vertices, 36% on class 58, 17 sprites 3458-3476"),
    63: ("forest_edge", "ESTIMATE", "905 open vertices mostly on class 2, sprites 3342-3445: canopy fringe"),
    **{t: ("road", "ESTIMATE", "single-sprite open overlay mostly on class 58 (concrete)") for t in (18, 19, 20, 21, 22, 23, 24, 25, 26)},
    1: ("shoreline_or_bridge", "UNKNOWN", "1801 vertices, 8% water sub-cells, sprites 3534-3536"),
    2: ("shoreline_or_bridge", "UNKNOWN", "1766 vertices, 7% water sub-cells, sprites 3537-3539"),
    16384: ("flag_only", "ESTIMATE", "1245 vertices, overlay id 41 (none): the type word carries a flag bit, no sprite"),
}


def build_families(terrain_stems, read_elv_dat, palette, packets, terrain_color_of):
    """Compute the tile_families.json document.

    ``read_elv_dat(stem)`` returns ``(elv_map, dat_map)``; ``terrain_color_of(stem)``
    returns ``{class: palette index}``.
    """
    tile_cache: dict[int, tuple] = {}

    def stat(i: int):
        if i not in tile_cache:
            tile = decode_tile(packets[i].data) if i < len(packets) else None
            tile_cache[i] = None if tile is None else tile_stats(tile, palette)
        return tile_cache[i]

    cls_tiles: dict[int, Counter] = defaultdict(Counter)
    cls_fams: dict[int, Counter] = defaultdict(Counter)
    cls_rgb: dict[int, list] = defaultdict(lambda: [0.0, 0.0, 0.0, 0])
    cls_tc: dict[int, Counter] = defaultdict(Counter)
    tile_n: Counter = Counter()
    overlay_hist: dict[int, Counter] = defaultdict(Counter)
    elv_overlay_hist: dict[int, Counter] = defaultdict(Counter)
    coverage: dict[str, Counter] = {}
    class0 = Counter()

    for stem in terrain_stems:
        elv, dat = read_elv_dat(stem)
        tc = terrain_color_of(stem)
        cov: Counter = Counter()
        side = elv.side
        half = side / 2
        for i, v in enumerate(elv.vertices):
            dv = dat.vertices[i]
            cls = dv.cls
            st = stat(v.tile)
            fam = "void" if cls == 0 else (classify_rgb(st[0], st[1]) if st else "void")
            cov[fam] += 1
            cls_tiles[cls][v.tile] += 1
            tile_n[v.tile] += 1
            if st:
                cls_fams[cls][fam if cls else classify_rgb(st[0], st[1])] += 1
                acc = cls_rgb[cls]
                acc[0] += st[0][0]; acc[1] += st[0][1]; acc[2] += st[0][2]; acc[3] += 1
            if cls in tc:
                cls_tc[cls][tc[cls]] += 1
            if dv.overlay_type:
                overlay_hist[dv.overlay_type][stem] += 1
            if v.has_overlay:
                elv_overlay_hist[v.overlay][stem] += 1
            if cls == 0:
                r, c = divmod(i, side)
                inside = abs(r + 0.5 - half) + abs(c + 0.5 - half) <= half
                class0["inside_diamond" if inside else "outside_diamond"] += 1
        coverage[stem] = cov

    classes = {}
    for cls in sorted(cls_tiles):
        n = sum(cls_tiles[cls].values())
        acc = cls_rgb[cls]
        mean = [round(acc[k] / acc[3], 1) for k in range(3)] if acc[3] else None
        tcol = cls_tc[cls].most_common(1)[0][0] if cls_tc[cls] else None
        default = "void" if cls == 0 else _family_default(cls_fams[cls])
        classes[str(cls)] = {
            "family": default,
            "vertices": n,
            "tile_mean_rgb": mean,
            "terrain_color_index": tcol,
            "terrain_color_rgb": list(palette[tcol]) if tcol is not None else None,
            "family_share": {k: round(v / sum(cls_fams[cls].values()), 3) for k, v in cls_fams[cls].most_common()} if cls_fams[cls] else {},
        }
    # class 2 is the dark-green forest-floor class: its dominant tile family is
    # forest by the rule; the overlay evidence (62 = blocked canopy) agrees.

    tile_dom_class = {}
    for cls, ctr in cls_tiles.items():
        for tile, k in ctr.items():
            best = tile_dom_class.get(tile)
            if best is None or k > best[1]:
                tile_dom_class[tile] = (cls, k)
    tiles = {}
    overrides = {}
    for tile in sorted(tile_n):
        st = stat(tile)
        if st is None:
            continue
        fam = classify_rgb(st[0], st[1])
        tiles[str(tile)] = {"family": fam, "rgb": [round(x) for x in st[0]], "water": round(st[1], 3), "vertices": tile_n[tile]}
        cls = tile_dom_class[tile][0]
        if cls != 0 and classes[str(cls)]["family"] != fam:
            overrides[str(tile)] = fam

    overlays = {}
    for t in sorted(overlay_hist, key=lambda t: -sum(overlay_hist[t].values())):
        label, conf, why = OVERLAY_LABELS.get(t, ("unlabeled", "UNKNOWN", "not examined"))
        overlays[str(t)] = {
            "label": label,
            "confidence": conf,
            "why": why,
            "vertices": sum(overlay_hist[t].values()),
            "maps": len(overlay_hist[t]),
        }
    elv_overlay_ids = {str(k): sum(v.values()) for k, v in sorted(elv_overlay_hist.items())}

    cov_pct = {}
    for stem, cov in coverage.items():
        total = sum(cov.values())
        cov_pct[stem] = {f: round(100.0 * cov[f] / total, 1) for f in FAMILIES if cov[f]}

    return {
        "schema": 1,
        "families": list(FAMILIES),
        "tile_pak": "DATA/TILES/TILES90.PAK (packets 0..4013 are the ground tiles; elv.tile indexes it)",
        "class0": {
            "verdict": "void_outside_playable_diamond",
            "inside_diamond_vertices": class0["inside_diamond"],
            "outside_diamond_vertices": class0["outside_diamond"],
            "why": "class 0 lies outside the playable iso diamond (|r-h|+|c-h|<=h) except the 2*side rim vertices; its tile art is generic filler ground that is never played on",
        },
        "classes": classes,
        "tile_overrides": overrides,
        "tiles": tiles,
        "overlays": overlays,
        "elv_overlay_ids": elv_overlay_ids,
        "coverage_percent": cov_pct,
    }


def campaign_terrain_stems(mc1_root: Path) -> list[str]:
    """Terrain stems used by the MC1 mis*/mcx* scenarios (43 on the retail install)."""
    import re

    from .fst import Mc1Fst

    mission = Mc1Fst.open(Path(mc1_root) / "MISSION.FST")
    terrain = Mc1Fst.open(Path(mc1_root) / "TERRAIN.FST")
    stems = set()
    for e in mission.entries:
        if re.fullmatch(r"data/missions/(mis|mcx)\d+\.fit", e.name):
            m = re.search(r'TerrainFileName\s*=\s*"?([^"\r\n]+)', mission.read(e.name).decode("latin-1"))
            if m and terrain.has(f"data/terrain/{m.group(1).strip().lower()}.dat"):
                stems.add(m.group(1).strip().lower())
    return sorted(stems)


def main() -> None:
    import argparse
    import json
    import re

    from .dat import read_dat
    from .elv import read_elv
    from .fst import Mc1Fst

    ap = argparse.ArgumentParser(description="Decode MC1 tiles, write tile_families.json and an atlas")
    ap.add_argument("--mc1", type=Path, required=True)
    ap.add_argument("--json-out", type=Path, required=True)
    ap.add_argument("--atlas-map", default="m0101")
    ap.add_argument("--atlas-out", type=Path)
    args = ap.parse_args()

    terrain = Mc1Fst.open(args.mc1 / "TERRAIN.FST")
    palette = palette_from_tga(terrain.read("data/terrain/m0101.tga"))
    packets = load_tile_packets(args.mc1 / "DATA" / "TILES" / "TILES90.PAK")
    stems = campaign_terrain_stems(args.mc1)

    def elv_dat(stem):
        return read_elv(terrain.read(f"data/terrain/{stem}.elv")), read_dat(terrain.read(f"data/terrain/{stem}.dat"))

    def colors(stem):
        text = terrain.read(f"data/terrain/{stem}.fit").decode("latin-1")
        return {int(a): int(b) for a, b in re.findall(r"terrainColor(\d+)=(\d+)", text)}

    doc = build_families(stems, elv_dat, palette, packets, colors)
    args.json_out.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")
    if args.atlas_out:
        elv, _ = elv_dat(args.atlas_map)
        use = Counter(v.tile for v in elv.vertices)
        ids = [t for t, _ in use.most_common(40)]
        n = render_atlas(args.atlas_out, [decode_tile(packets[i].data) for i in ids], palette)
        print(f"atlas {args.atlas_out}: {n} tiles {ids[:8]}")
    print(f"{args.json_out}: {len(stems)} maps, {len(doc['classes'])} classes, {len(doc['tiles'])} tiles")


if __name__ == "__main__":
    main()


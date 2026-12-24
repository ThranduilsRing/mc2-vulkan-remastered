"""MC1's weapon ranges for the campaign: the player's own gamesys.fit with MC1's bands in [WeaponRanges].

Both games count in the same meters (5.01 world units each, a tile is 25.6 m) and every converted weapon is in the same class in
both, but MC1 shoots farther (75/150/225 m against 60/120/180) and its Short/Medium/Long orders stand much farther out
(gamesys.fit [General] WeaponRange 60/140/200 against half the width of the band: 30/45/60). The file counts only while the
campaign is mounted; there it hides a gamesys.fit of a rule pack such as Magic Gamesys Tweaks.

The sensors too: MC2's standard sensor reaches 1 m (its 'Mechs only see), MC1's 350 m. They go as single cells into compbas_changes.csv.

And the sight: MC1 has a table by the ground's level (100 m in the lowlands, 1000 m on the highest hills), MC2 225 m everywhere.
"""

from __future__ import annotations

import csv
import io
import re
from collections import Counter
from math import ceil
from pathlib import Path

from .errors import ConvertError
from .fst import Mc1Fst
from .heights import LEVEL_WU, PLANE_BELOW_LEVEL_WU

NAME = "data/missions/gamesys.fit"
BANDS = ("Short", "Medium", "Long")
INSIDE = 10.0   # preferred distance: about one cell (8.5 m) inside the reach, or one step of the target ends the fire


def bands(compbas: str) -> list[tuple[float, float]]:
    """(minimum, reach) of MC1's three weapon classes, told apart by their minimum; the class's usual reach (machine guns: 48 m)."""
    reach: dict[float, Counter] = {}
    for row in csv.reader(io.StringIO(compbas)):
        if len(row) > 31 and row[0].isdigit() and row[3].endswith("Weapon"):
            reach.setdefault(float(row[28]), Counter())[float(row[31])] += 1
    out = [(lo, reach[lo].most_common(1)[0][0]) for lo in sorted(reach)]
    if len(out) != 3 or out[0][0] != 0:
        raise ConvertError(f"MC1 weapon table: expected three range classes, found {out}")
    return out


def order_distances(gamesys: str) -> list[float]:
    m = re.search(r"(?m)^f\[3\]\s*WeaponRange\s*=\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)", gamesys)
    if not m:
        raise ConvertError("MC1 gamesys.fit: no WeaponRange")
    return [float(x) for x in m.groups()]


def sensor_cells(compbas: str, gamesys: str) -> dict[int, float]:
    """MC2 part id -> reach in meters (column 7 of MC2's parts table). MC1: BaseSensorRange times the sensor's factor (column 23)."""
    base = float(re.search(r"(?m)^f\s*BaseSensorRange\s*=\s*([\d.]+)", gamesys)[1])
    factor = {int(r[0]): float(r[23]) for r in csv.reader(io.StringIO(compbas)) if len(r) > 23 and r[0].isdigit() and r[3] == "Sensors"}
    mc1_id = {13: 13, 14: 14, 15: 15, 17: 16}   # MC2's Clan sensor is 17 (its 16 is a camera), MC1's basic Clan sensor 16
    return {ours: round(base * factor[theirs], 1) for ours, theirs in mc1_id.items()}


def clan_sensor(sheet: str) -> str:
    """A 'Mech's file with MC2's Clan sensor. The Clan 'Mechs come from packs whose parts table has a Clan sensor at 16; in MC2's
    table that is a camera, so such a 'Mech had no sensor at all."""
    return re.sub(r"(?m)^(Item\d+MasterId,[^,\r\n]*,[^,\r\n]*,[^,\r\n]*,)16(?=,C Standard Sensors,)", r"\g<1>17", sheet)


def sight_table(gamesys: str, steps: int | None = 256) -> list[int]:
    """MC1's VisualRangeTable (tiles by ground level) in our steps: GameObject::lineOfSightRange counts 256 steps from the water to
    UserMax 500 (steps=None: MC1's own table by level). The water is taken at level 1, as in all missions but 0303 and one more, whose hills then see less than in MC1."""
    block = re.search(r"(?ms)^l\[256\] VisualRangeTable\s*=(.*?)^\s*$", gamesys)
    tiles = [int(x) for x in re.findall(r"\d+", re.sub(r"//.*", "", block[1]))] if block else []
    if len(tiles) != 256:
        raise ConvertError(f"MC1 gamesys.fit: VisualRangeTable has {len(tiles)} values")
    if steps is None:
        return tiles
    water = LEVEL_WU - PLANE_BELOW_LEVEL_WU
    # a step belongs to the higher of its two levels, as MC1 takes a tile's highest corner; 0.01 = rounding
    return [tiles[ceil((i * (500 - water) / 256 + water) / LEVEL_WU - 0.01)] for i in range(steps)]


def with_sight(text: str, table: list[int]) -> str:
    eol = "\r\n" if "\r\n" in text else "\n"
    rows = ("," + eol).join("\t" + ",".join(map(str, table[i:i + 16])) for i in range(0, 256, 16))
    out, n = re.subn(r"(l\[256\] VisualRangeTable\s*=)[\s\d,]*\d", lambda m: m[1] + eol + rows, text)
    if n != 1:
        raise ConvertError(f"stock gamesys.fit: {n} times VisualRangeTable")
    return out


def gamesys_text(stock: str, spans: list[tuple[float, float]], orders: list[float]) -> str:
    """The stock file; only the values of [WeaponRanges] change, and OrderRanges is added (an exe that does not know it skips it)."""
    (_, short), (medium_min, medium), (_, long) = spans
    points = (medium_min, short - INSIDE, 100.0, medium - INSIDE, min(orders[2], long - INSIDE))
    lines = {f"f[2] {n}": f"{lo:.1f}, {hi:.1f}" for n, (lo, hi) in zip(BANDS, spans)}
    lines["f[5] OptimalRangePoints"] = ", ".join(f"{p:.1f}" for p in points)
    head, mark, rest = stock.partition("[WeaponRanges]")
    block, nxt, tail = rest.partition("\n[")
    for key, value in lines.items():
        block, n = re.subn(rf"(?m)^{re.escape(key)}\s*=[^\r\n]*", f"{key} = {value}", block)
        if n != 1:
            raise ConvertError(f"stock gamesys.fit [WeaponRanges]: {n} times {key}")
    eol = "\r\n" if "\r\n" in stock else "\n"
    extra = eol + "f[3] OrderRanges = " + ", ".join(f"{o:.1f}" for o in orders)
    block = re.sub(r"(?m)^(f\[5\] OptimalRangePoints[^\r\n]*)", lambda m: m[1] + extra, block)
    return head + mark + block + nxt + tail


def write(mc1_root: Path, data: Path, stock_root: Path) -> list[tuple[float, float]]:
    from tools.mc2x_import.fst import decompress_entry, fst_entries

    stock = next(decompress_entry(o, c, r, z, d) for o, c, r, n, z, d in fst_entries(Path(stock_root) / "mission.fst")
                 if n.lower().replace("\\", "/") == NAME)
    compbas = Mc1Fst.open(Path(mc1_root) / "MISC.FST").read("data/objects/compbas.csv").decode("latin-1")
    gamesys = Mc1Fst.open(Path(mc1_root) / "MISSION.FST").read(NAME).decode("latin-1")
    spans, orders = bands(compbas), order_distances(gamesys)
    cells = Path(data) / "objects/compbas_changes.csv"
    sensors = {f"{part},7": reach for part, reach in sensor_cells(compbas, gamesys).items()}
    old = cells.read_text("latin-1").splitlines() if cells.is_file() else ["id,column,value"]
    lines = [x for x in old if x.rpartition(",")[0] not in sensors] + [f"{k},{v:.2f}" for k, v in sensors.items()]
    cells.parent.mkdir(parents=True, exist_ok=True)
    for sheet in cells.parent.glob("*.csv"):
        text = sheet.read_bytes().decode("latin-1")
        if clan_sensor(text) != text:
            sheet.write_bytes(clan_sensor(text).encode("latin-1"))
    cells.write_bytes(("\r\n".join(lines) + "\r\n").encode("latin-1"))
    path = Path(data) / "missions/gamesys.fit"
    path.parent.mkdir(parents=True, exist_ok=True)
    text = with_sight(gamesys_text(stock.decode("latin-1"), spans, orders), sight_table(gamesys))
    # MC2's AeroSpotter calls a large strike every 10 s by itself. MC1's spotter runs in and calls a small one (abl_rewrite.spotter).
    text, n = re.subn(r"(?m)^(f StrikeWaitTime\s*=\s*)[\d.]+", r"\g<1>1000000.0", text)
    if n != 1:
        raise ConvertError(f"stock gamesys.fit: {n} times StrikeWaitTime")
    path.write_bytes(text.encode("latin-1"))
    return spans
